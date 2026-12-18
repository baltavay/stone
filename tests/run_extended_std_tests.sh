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

run_expected() {
    local name="$1" file="$2" expected="$3" mode="${4:-native}"
    local bin="$TMP/$name"
    local err
    if [[ "$mode" == "release" ]]; then
        err=$("$TASHC" --release "$file" -o "$bin" 2>&1)
    else
        err=$("$TASHC" "$file" -o "$bin" 2>&1)
    fi
    if [[ $? -ne 0 ]]; then
        echo "$err" >&2
        fail_test "$name: compile failed"
        return
    fi
    local out
    out=$(cd "$TMP" && "$bin" 2>&1)
    local rc=$?
    if [[ $rc -eq 0 && "$out" == "$expected" ]]; then
        pass_test "$name"
    else
        echo "expected:" >&2
        printf '%s\n' "$expected" >&2
        echo "got (exit $rc):" >&2
        printf '%s\n' "$out" >&2
        fail_test "$name"
    fi
}

cat > "$TMP/strings.tash" <<'EOF'
puts "hello".length
puts "hello".size
puts "hello".byte_at(1)
puts "hello".substring(1, 3)
puts "hello".contains("ell")
puts "hello".contains("zzz")
puts "hello".starts_with("he")
puts "hello".ends_with("lo")
puts "hello".index_of("ll")
puts "hello".index_of("zzz")
EOF
run_expected "string-methods" "$TMP/strings.tash" $'5\n5\n101\nell\ntrue\nfalse\ntrue\ntrue\n2\n-1'

cat > "$TMP/json.tash" <<'EOF'
require "std/json"

r = Std::Json.parse("{\"name\":\"tash\",\"nums\":[1,2,3],\"ok\":true,\"nil\":null}")
if r.err?
  panic(r.error)
end
v = r.value
puts Std::Json.is_object(v)
puts Std::Json.object_len(v)
puts Std::Json.as_string(Std::Json.get(v, "name").value)
nums = Std::Json.get(v, "nums").value
puts Std::Json.array_len(nums)
puts Std::Json.as_int(Std::Json.array_get(nums, 1))
puts Std::Json.is_null(Std::Json.get(v, "nil").value)
puts Std::Json.is_bool(Std::Json.get(v, "ok").value)
puts Std::Json.is_float(Std::Json.parse("1.5").value)
puts Std::Json.as_float(Std::Json.parse("1.5").value)
puts Std::Json.stringify(v)

bad = Std::Json.parse("{bad}")
puts bad.err?
puts bad.error.starts_with("JSON error at byte")

arr = Std::Json.array_new()
Std::Json.array_push(arr, Std::Json.from_int(7))
Std::Json.array_push(arr, Std::Json.from_string("x"))
obj = Std::Json.object_new()
Std::Json.object_set(obj, "arr", arr)
Std::Json.object_set(obj, "flag", Std::Json.from_bool(true))
Std::Json.object_set(obj, "nil", Std::Json.null())
puts Std::Json.stringify(obj)
puts Std::Json.escape("a\"b\n")
EOF
run_expected "json" "$TMP/json.tash" $'true\n4\ntash\n3\n2\ntrue\ntrue\ntrue\n1.5\n{"name":"tash","nums":[1,2,3],"ok":true,"nil":null}\ntrue\ntrue\n{"arr":[7,"x"],"flag":true,"nil":null}\na\\"b\\n' release

cat > "$TMP/sqlite.tash" <<EOF
require "std/sqlite"

def unwrap_int(r : Result(Int, String)) : Int
  if r.err?
    panic(r.error)
  end
  r.value
end

db = unwrap_int(Std::Sqlite.open("$TMP/test.sqlite"))
e = Std::Sqlite.exec(db, "CREATE TABLE items(id INTEGER PRIMARY KEY, name TEXT, qty INTEGER)")
if e.err?
  panic(e.error)
end
e = Std::Sqlite.exec(db, "INSERT INTO items(name, qty) VALUES ('apple', 3), ('pear', NULL)")
if e.err?
  panic(e.error)
end
res = unwrap_int(Std::Sqlite.query(db, "SELECT id, name, qty FROM items ORDER BY id"))
puts Std::Sqlite.rows(res)
puts Std::Sqlite.cols(res)
puts Std::Sqlite.get(res, 0, 1)
puts Std::Sqlite.get_int(res, 0, 2)
puts Std::Sqlite.is_null(res, 1, 2)
puts Std::Sqlite.get(res, 1, 1)
Std::Sqlite.free_result(res)

bad = Std::Sqlite.query(db, "SELECT * FROM missing_table")
puts bad.err?
puts bad.error.length > 0
Std::Sqlite.close(db)
EOF
run_expected "sqlite" "$TMP/sqlite.tash" $'2\n3\napple\n3\ntrue\npear\ntrue\ntrue'

if nc -z -w1 127.0.0.1 6379 >/dev/null 2>&1; then
    cat > "$TMP/redis.tash" <<EOF
require "std/redis"

c = Std::Redis.connect("127.0.0.1", 6379)
if c.err?
  panic(c.error)
end
conn = c.value
key = "tash:std:test:$$"
s = Std::Redis.set(conn, key, "hello-tash")
if s.err?
  panic(s.error)
end
puts s.value
g = Std::Redis.get(conn, key)
if g.err?
  panic(g.error)
end
puts g.value
p = Std::Redis.cmd(conn, "PING")
if p.err?
  panic(p.error)
end
puts p.value
d = Std::Redis.del(conn, key)
if d.err?
  panic(d.error)
end
puts d.value
puts Std::Redis.get(conn, key).value
Std::Redis.close(conn)
EOF
    run_expected "redis" "$TMP/redis.tash" $'OK\nhello-tash\nPONG\n1'
else
    echo "skip: redis not listening on 127.0.0.1:6379"
fi

PORT=$((18000 + ($$ % 1000)))
cat > "$TMP/http.tash" <<EOF
require "std/http"

server = Std::Http::Server.new do |context|
  path = context.request.path
  if path == "/json"
    context.response.content_type = "application/json"
    context.response.body = "{\\"ok\\":true}"
  elsif path == "/echo"
    context.response.status = 201
    context.response.content_type = "text/plain"
    context.response.print(context.request.path)
    context.response.print("?" + context.request.query)
  else
    context.response.content_type = "text/plain"
    context.response.print "Hello world, got #{context.request.path}!"
  end
end

address = server.bind_tcp($PORT)
puts "Listening on http://#{address}"
server.run(4)
EOF
if "$TASHC" --release "$TMP/http.tash" -o "$TMP/http" >/tmp/tash_http_compile.err 2>&1; then
    (cd "$TMP" && timeout 10 "$TMP/http" >"$TMP/http.out" 2>"$TMP/http.err") &
    HTTP_PID=$!
    ready=0
    for _ in $(seq 1 100); do
        if nc -z -w1 127.0.0.1 "$PORT" >/dev/null 2>&1; then
            ready=1
            break
        fi
        sleep 0.05
    done
    if [[ $ready -eq 1 ]]; then
        body1=$(curl -sS --max-time 3 "http://127.0.0.1:$PORT/")
        body2=$(curl -sS --max-time 3 "http://127.0.0.1:$PORT/json")
        code3=$(curl -sS -o "$TMP/echo.body" -w '%{http_code}' --max-time 3 "http://127.0.0.1:$PORT/echo?x=1")
        body3="$(cat "$TMP/echo.body")"
        body4=$(curl -sS --max-time 3 "http://127.0.0.1:$PORT/other")
        wait $HTTP_PID 2>/dev/null
        srv_rc=$?
        if [[ "$body1" == "Hello world, got /!" && "$body2" == '{"ok":true}' && "$code3" == "201" && "$body3" == "/echo?x=1" && "$body4" == "Hello world, got /other!" && $srv_rc -eq 0 ]] && grep -q "Listening on http://127.0.0.1:$PORT" "$TMP/http.out"; then
            pass_test "http"
        else
            echo "http results: [$body1] [$body2] [$code3] [$body3] [$body4] rc=$srv_rc" >&2
            cat "$TMP/http.out" "$TMP/http.err" >&2
            fail_test "http"
        fi
    else
        kill "$HTTP_PID" 2>/dev/null || true
        cat "$TMP/http.out" "$TMP/http.err" >&2
        fail_test "http: server did not listen"
    fi
else
    cat /tmp/tash_http_compile.err >&2
    fail_test "http: compile failed"
fi

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
