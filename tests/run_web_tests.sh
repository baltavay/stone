#!/usr/bin/env bash
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TASHC="$ROOT/build/tashc"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

pass=0
fail=0
pass_test() { echo "ok: $1"; pass=$((pass + 1)); }
fail_test() { echo "FAIL: $1"; fail=$((fail + 1)); }

PORT=$((19000 + ($$ % 1000)))
mkdir -p "$TMP/public/css"
printf 'body { color: red; }\n' > "$TMP/public/css/probe.css"
printf 'hello' > "$TMP/multi.txt"
sqlite3 "$TMP/mvc.db" "create table widgets (id integer primary key, name text); insert into widgets (name) values ('a'), ('b');"

cat > "$TMP/app.tash" <<TASH
require "std/web"

module AddHeader
  include Std::Web::Middleware
  def call(ctx : Std::Web::Context, nxt : Proc(Void))
    ctx.header("X-MW", "outer")
    nxt.call()
    ctx.header("X-After", "done")
  end
end

module ApiAuth
  include Std::Web::Middleware
  def call(ctx : Std::Web::Context, nxt : Proc(Void))
    if ctx.query_param("token") != "ok"
      ctx.halt(401, "unauthorized")
      return
    end
    nxt.call()
  end
end

module MvcView
  include Std::Web::View
  ctx : Std::Web::Context
  def initialize(@ctx : Std::Web::Context)
  end
  def render : String
    "<p>" + h(@ctx.query_param("name")) + "</p>"
  end
end

module MvcController
  include Std::Web::Controller
  ctx : Std::Web::Context
  def initialize(@ctx : Std::Web::Context)
  end
  def show
    render_html(MvcView.new(@ctx).render)
  end
end

module MvcModel
  include Std::Web::Model
  db : Int
  table : String
  def initialize(@db : Int)
    @table = "widgets"
  end
end

app = Std::Web::Application.new
app.use(AddHeader.new())
app.static("$TMP/public")

app.get("/mvc") do |ctx|
  MvcController.new(ctx).show
end

app.get("/mvc/model") do |ctx|
  res = Std::Sqlite.open("$TMP/mvc.db")
  if res.ok?
    model = MvcModel.new(res.value)
    ctx.text("widgets=" + model.scalar("select count(*) from widgets"))
  else
    ctx.text("db-error")
  end
end

app.before_routing do |ctx|
  if ctx.query_param("halt") == "1"
    ctx.halt(403, "stopped")
  end
  if ctx.query_param("override") == "patch"
    ctx.set_effective_method("PATCH")
  end
end

app.get("/") do |ctx|
  ctx.html("home")
end

app.get("/users/:id") do |ctx|
  ctx.text("user " + ctx.path_param("id") + " q=" + ctx.query_param("q") + " cookie=" + ctx.cookie("a"))
end

app.patch("/users/:id") do |ctx|
  ctx.text("patched " + ctx.path_param("id"))
end

app.get("/users/new") do |ctx|
  ctx.text("new user")
end

app.get("/files/*path") do |ctx|
  ctx.text("file=" + ctx.path_param("path"))
end

app.post("/form") do |ctx|
  ctx.text("name=" + ctx.form_param("name"))
end

app.post("/form/multi") do |ctx|
  f = Std::Http::Multipart.file(ctx.body, ctx.content_type, "file")
  tags = Std::Http::Multipart.values(ctx.body, ctx.content_type, "tag")
  ctx.text("name=" + ctx.form_param("name") + "|tags=#{tags.length}:#{tags[0]}|file=" + f.filename + "|data=" + f.data)
end

app.delete("/method-form") do |ctx|
  ctx.text("override " + ctx.effective_method + " " + ctx.method)
end

app.put("/method-multi") do |ctx|
  ctx.text("override " + ctx.effective_method + " " + ctx.method)
end

app.get("/pathnorm/:id") do |ctx|
  ctx.text("path=" + ctx.path)
end

app.any("/any") do |ctx|
  ctx.text("any " + ctx.effective_method + " " + ctx.method)
end

app.get("/redir") do |ctx|
  ctx.set_cookie("sid", "abc")
  ctx.redirect("/")
end

app.get("/json") do |ctx|
  v = Std::Json.object_new()
  Std::Json.object_set(v, "ok", Std::Json.from_bool(true))
  ctx.json_value(v)
end

app.get("/headers") do |ctx|
  h = ctx.request_headers
  ctx.set_header("X-Replaced", "one")
  ctx.set_header("x-replaced", "two")
  ctx.add_header("X-Multi-Out", "a")
  ctx.add_header("X-Multi-Out", "b")
  ctx.header("X-Append", "c")
  ctx.remove_header("X-Gone")
  has = "no"
  has = "yes" if ctx.has_request_header?("x-test")
  n = h.all("x-multi").length
  ctx.text("x=" + ctx.request_header("X-TEST") + "|m=" + h.get("x-multi") + "|n=#{n}|has=" + has)
end

app.get("/cookies") do |ctx|
  ctx.set_cookie("pref", "dark mode", "/", 3600, true, true, "Strict", "example.test")
  opts = Std::Http::CookieOptions.new("/app", "", -1, false, true, "Lax")
  ctx.set_cookie_options("opt", "a b", opts)
  ctx.clear_cookie("old")
  jar = ctx.cookie_jar
  has = "no"
  has = "yes" if ctx.has_cookie?("lang")
  ctx.text("lang=" + ctx.cookie("lang") + "|jar=" + jar.get("lang") + "|has=" + has)
end

app.get("/boom") do |ctx|
  raise "bad"
end

api = app.scope("/api")
api.use(ApiAuth.new())
api.before do |ctx|
  ctx.header("X-API", "1")
end
api.get("/items/:id") do |ctx|
  ctx.json_string("{\"id\":\"" + ctx.path_param("id") + "\"}")
end

app.not_found do |ctx|
  ctx.response.status = 404
  ctx.html("custom-404")
end

app.run($PORT)
TASH

if "$TASHC" --release "$TMP/app.tash" -o "$TMP/app" >"$TMP/compile.log" 2>&1; then
    pass_test "compile"
else
    cat "$TMP/compile.log" >&2
    fail_test "compile"
fi

if [ -x "$TMP/app" ]; then
    "$TMP/app" >"$TMP/server.log" 2>&1 &
    PID=$!
    trap 'kill $PID 2>/dev/null || true; rm -rf "$TMP"' EXIT
    ready=0
    for _ in $(seq 1 100); do
        if curl -s -o /dev/null "http://127.0.0.1:$PORT/" 2>/dev/null; then
            ready=1
            break
        fi
        sleep 0.05
    done
    if [ "$ready" -ne 1 ]; then
        cat "$TMP/server.log" >&2
        fail_test "server-ready"
    else
        pass_test "server-ready"
    fi

    B="http://127.0.0.1:$PORT"
    get() { curl -s --max-time 3 "$B$1"; }

    if [ "$(get /)" = "home" ]; then pass_test "route-root"; else fail_test "route-root"; fi
    if [ "$(curl -s --max-time 3 "$B/mvc?name=Bob")" = "<p>Bob</p>" ]; then pass_test "mvc-controller-view"; else fail_test "mvc-controller-view"; fi
    if [ "$(get /mvc/model)" = "widgets=2" ]; then pass_test "mvc-model"; else fail_test "mvc-model"; fi
    body=$(curl -s --max-time 3 -H 'Cookie: a=hello' "$B/users/42?q=hello+world")
    if [ "$body" = "user 42 q=hello world cookie=hello" ]; then pass_test "params-query-cookie"; else fail_test "params-query-cookie ($body)"; fi
    if [ "$(get /users/new)" = "new user" ]; then pass_test "route-specificity"; else fail_test "route-specificity"; fi
    if [ "$(get /files/a/b/c)" = "file=a/b/c" ]; then pass_test "wildcard"; else fail_test "wildcard"; fi
    if [ "$(curl -s --max-time 3 -X POST -d 'name=Alice+B' "$B/form")" = "name=Alice B" ]; then pass_test "form-param"; else fail_test "form-param"; fi
    if [ "$(curl -s --max-time 3 -X POST -F 'name=Multi' -F 'tag=a' -F 'tag=b' -F "file=@$TMP/multi.txt;filename=note.txt" "$B/form/multi")" = "name=Multi|tags=2:a|file=note.txt|data=hello" ]; then pass_test "multipart-form"; else fail_test "multipart-form"; fi
    if [ "$(curl -s --max-time 3 "$B/pathnorm/9/")" = "path=/pathnorm/9" ]; then pass_test "path-normalization"; else fail_test "path-normalization"; fi
    code=$(curl -s --max-time 3 -o "$TMP/405.body" -D "$TMP/405.hdr" -w '%{http_code}' "$B/form")
    if [ "$code" = "405" ] && [ "$(cat "$TMP/405.body")" = "Method Not Allowed" ] && grep -qi '^Allow: POST' "$TMP/405.hdr"; then pass_test "405-allow"; else fail_test "405-allow ($code)"; fi
    if [ "$(curl -s --max-time 3 -X POST "$B/any")" = "any POST POST" ]; then pass_test "any-method"; else fail_test "any-method"; fi
    if [ "$(curl -s --max-time 3 "$B/users/42?override=patch")" = "patched 42" ]; then pass_test "method-override"; else fail_test "method-override"; fi
    if [ "$(curl -s --max-time 3 -X POST "$B/users/42?override=patch")" = "patched 42" ]; then pass_test "method-override-post"; else fail_test "method-override-post"; fi
    if [ "$(curl -s --max-time 3 -X POST -d '_method=delete' "$B/method-form")" = "override DELETE POST" ]; then pass_test "method-override-form"; else fail_test "method-override-form"; fi
    if [ "$(curl -s --max-time 3 -X POST -F '_method=put' "$B/method-multi")" = "override PUT POST" ]; then pass_test "method-override-multipart"; else fail_test "method-override-multipart"; fi
    curl -s --max-time 3 -D "$TMP/redir.hdr" -o /dev/null "$B/redir"
    if grep -q '^HTTP/1.1 303' "$TMP/redir.hdr" && grep -qi '^Location: /' "$TMP/redir.hdr" && grep -qi '^Set-Cookie: sid=abc' "$TMP/redir.hdr"; then pass_test "redirect-cookie"; else fail_test "redirect-cookie"; fi
    if [ "$(get /json)" = '{"ok":true}' ]; then pass_test "json-response"; else fail_test "json-response"; fi
    curl -s --max-time 3 -H 'X-Test: abc' -H 'X-Multi: one' -H 'X-Multi: two' -H 'X-Gone: bye' -D "$TMP/headers.hdr" -o "$TMP/headers.body" "$B/headers"
    if [ "$(cat "$TMP/headers.body")" = 'x=abc|m=one|n=2|has=yes' ] && \
       grep -qi '^X-Replaced: two' "$TMP/headers.hdr" && \
       [ "$(grep -ci '^X-Replaced:' "$TMP/headers.hdr")" = "1" ] && \
       [ "$(grep -ci '^X-Multi-Out: ' "$TMP/headers.hdr")" = "2" ] && \
       grep -qi '^X-Append: c' "$TMP/headers.hdr" && \
       ! grep -qi '^X-Gone:' "$TMP/headers.hdr"; then
        pass_test "request-response-headers"
    else
        fail_test "request-response-headers"
    fi
    curl -s --max-time 3 -H 'Cookie: lang=en' -D "$TMP/cookies.hdr" -o "$TMP/cookies.body" "$B/cookies"
    if [ "$(cat "$TMP/cookies.body")" = 'lang=en|jar=en|has=yes' ] && \
       grep -qi '^Set-Cookie: pref=dark%20mode; Path=/; Domain=example.test; Max-Age=3600; HttpOnly; Secure; SameSite=Strict' "$TMP/cookies.hdr" && \
       grep -qi '^Set-Cookie: opt=a%20b; Path=/app; Secure; SameSite=Lax' "$TMP/cookies.hdr" && \
       grep -qi '^Set-Cookie: old=; Path=/; Max-Age=0; HttpOnly; SameSite=Lax' "$TMP/cookies.hdr"; then
        pass_test "cookies-options"
    else
        cat "$TMP/cookies.hdr" >&2
        fail_test "cookies-options"
    fi
    code=$(curl -s --max-time 3 -o "$TMP/500.body" -w '%{http_code}' "$B/boom")
    if [ "$code" = "500" ] && [ "$(cat "$TMP/500.body")" = "Internal Server Error" ]; then pass_test "error-handler"; else fail_test "error-handler"; fi
    code=$(curl -s --max-time 3 -o "$TMP/403.body" -w '%{http_code}' "$B/?halt=1")
    if [ "$code" = "403" ] && [ "$(cat "$TMP/403.body")" = "stopped" ]; then pass_test "before-routing-halt"; else fail_test "before-routing-halt"; fi
    code=$(curl -s --max-time 3 -o "$TMP/404.body" -w '%{http_code}' "$B/missing")
    if [ "$code" = "404" ] && [ "$(cat "$TMP/404.body")" = "custom-404" ]; then pass_test "not-found"; else fail_test "not-found"; fi
    code=$(curl -s --max-time 3 -o "$TMP/api401.body" -w '%{http_code}' "$B/api/items/1")
    if [ "$code" = "401" ] && [ "$(cat "$TMP/api401.body")" = "unauthorized" ]; then pass_test "scoped-middleware-halt"; else fail_test "scoped-middleware-halt"; fi
    curl -s --max-time 3 -H 'X-MW: x' -D "$TMP/api.hdr" -o "$TMP/api.body" "$B/api/items/7?token=ok"
    if [ "$(cat "$TMP/api.body")" = '{"id":"7"}' ] && grep -qi '^X-MW: outer' "$TMP/api.hdr" && grep -qi '^X-After: done' "$TMP/api.hdr" && grep -qi '^X-API: 1' "$TMP/api.hdr"; then pass_test "middleware-chain"; else fail_test "middleware-chain"; fi
    body=$(curl -s --max-time 3 "$B/css/probe.css")
    if [ "$body" = "body { color: red; }" ]; then pass_test "static-file"; else fail_test "static-file ($body)"; fi
    code=$(curl -s --max-time 3 -I "$B/users/1" | head -1 | awk '{print $2}')
    if [ "$code" = "200" ]; then pass_test "head-route"; else fail_test "head-route"; fi
    kill "$PID" 2>/dev/null || true
    wait "$PID" 2>/dev/null || true
    PID=""
fi

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
