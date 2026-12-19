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

STD_OUT=$'5\n4\n9\n10\n0\n-1\n0\n1\ntrue\nfalse\n6\n6\n12\n0\n1024\n2.5\n1.5\n2.5\nababab\n\nxy\ntrue\nfalse\nstd-ok'

cp "$ROOT/tests/cases/std_full.tash" "$TMP/std_full.tash"
cd "$TMP"
for mode in native release; do
    args=()
    if [ "$mode" = "release" ]; then args+=(--release); fi
    bin="$TMP/std_full_$mode"
    if ! err=$("$TASHC" "${args[@]}" "$TMP/std_full.tash" -o "$bin" 2>&1); then
        fail_test "std-$mode: compile failed: $err"
        continue
    fi
    if ! out=$("$bin" 2>&1); then
        fail_test "std-$mode: run failed"
        continue
    fi
    if [ "$out" = "$STD_OUT" ]; then
        pass_test "std-$mode"
    else
        fail_test "std-$mode: output mismatch"
    fi
done

cat > "$TMP/one_module.tash" <<'EOF'
require "std/math"

puts Std::Math.abs(-3)
EOF
if "$TASHC" "$TMP/one_module.tash" -o "$TMP/one_module" >/dev/null 2>&1 && \
   [ "$("$TMP/one_module" 2>&1)" = "3" ]; then
    pass_test "std-submodule-require"
else
    fail_test "std-submodule-require"
fi

cat > "$TMP/nested_std.tash" <<'EOF'
require "std/core"
require "std/data"
require "std/math"
require "std/string"

puts Std::Core::Math.abs(-7)
puts Std::Core::String.repeat("ab", 2)
Std::Core::Assert.eq_int(2, 2, "nested")
puts Std::Math.abs(-8)
puts Std::String.repeat("xy", 2)
puts Std::Json.is_int(Std::Json.from_int(3))
EOF
if "$TASHC" "$TMP/nested_std.tash" -o "$TMP/nested_std" >/dev/null 2>&1 && \
   [ "$("$TMP/nested_std" 2>&1)" = $'7\nabab\n8\nxyxy\ntrue' ]; then
    pass_test "std-nested-modules-and-directory-require"
else
    fail_test "std-nested-modules-and-directory-require"
fi

cat > "$TMP/assert_fail.tash" <<'EOF'
require "std/assert"

Std::Assert.eq_int(1, 2, "mismatch")
EOF
if "$TASHC" "$TMP/assert_fail.tash" -o "$TMP/assert_fail" >/dev/null 2>&1; then
    out=$("$TMP/assert_fail" 2>&1)
    status=$?
    if [ "$status" -ne 0 ] && [[ "$out" == *"panic: mismatch: expected 2, got 1"* ]]; then
        pass_test "std-assert-panic"
    else
        fail_test "std-assert-panic: status=$status out=$out"
    fi
else
    fail_test "std-assert-panic: compile failed"
fi

cat > "$TMP/pow_negative.tash" <<'EOF'
require "std/math"

puts Std::Math.pow(2, -1)
EOF
if "$TASHC" "$TMP/pow_negative.tash" -o "$TMP/pow_negative" >/dev/null 2>&1; then
    out=$("$TMP/pow_negative" 2>&1)
    status=$?
    if [ "$status" -ne 0 ] && [[ "$out" == *"panic: Std::Math.pow requires a non-negative exponent"* ]]; then
        pass_test "std-pow-negative-panic"
    else
        fail_test "std-pow-negative-panic: status=$status out=$out"
    fi
else
    fail_test "std-pow-negative-panic: compile failed"
fi

cat > "$TMP/buf_strings.tash" <<'EOF'
require "std/buf"

b = Std::Buf.new
Std::Buf.append(b, "hello")
s = Std::Buf.to_string(b)
Std::Buf.append(b, " world")
puts s
puts Std::Buf.to_string(b)
Std::Buf.reserve(b, 4096)
Std::Buf.append(b, "!")
puts s
puts Std::Buf.to_string(b)
EOF
if "$TASHC" "$TMP/buf_strings.tash" -o "$TMP/buf_strings" >/dev/null 2>&1 && \
   [ "$("$TMP/buf_strings" 2>&1)" = $'hello\nhello world\nhello\nhello world!' ]; then
    pass_test "std-buf-zero-copy-to-string"
else
    fail_test "std-buf-zero-copy-to-string"
fi

cat > "$TMP/http_headers_cookies.tash" <<'EOF'
require "std/http"

h = Std::Http::Headers.parse("Content-Type: text/html\r\nX-Test: one\r\nx-test: two\r\n")
puts h.get("content-type")
puts h.get("X-TEST")
puts h.all("x-test").length
h.set("x-test", "three")
puts h.get("X-Test")
h.add("Set-Cookie", "a=1")
h.add("Set-Cookie", "b=2")
puts h.all("set-cookie").length
h.remove("Content-Type")
puts h.has?("content-type")
puts h.to_s.contains("X-Test: three\r\n")
puts Std::Http::Cookie.build("pref", "dark mode", "/app", "example.test", 3600, true, true, "Strict")
opts = Std::Http::CookieOptions.new("/app", "", 60, false, true, "None")
puts opts.render("token", "a b")
m = Std::Http::Cookie.parse("a=1; b=hello%20world")
puts m["b"]
jar = Std::Http::CookieJar.new("sid=abc; prefs=dark")
puts jar.get("sid")
puts jar.has?("prefs")
jar.set("theme", "blue")
jar.delete("prefs")
puts jar.get("theme")
puts jar.has?("prefs")
puts Std::Http::Status.reason(404)
puts Std::Http::Status.success?(200)
puts Std::Http::Status.client_error?(404)
puts Std::Http::Mime.for_path("styles/app.CSS")
puts Std::Http::Mime.for_path("file.unknown")
EOF
http_expected=$'text/html\none\n2\nthree\n2\nfalse\ntrue\npref=dark%20mode; Path=/app; Domain=example.test; Max-Age=3600; HttpOnly; Secure; SameSite=Strict\ntoken=a%20b; Path=/app; Max-Age=60; Secure; SameSite=None\nhello world\nabc\ntrue\nblue\nfalse\nNot Found\ntrue\ntrue\ntext/css; charset=utf-8\napplication/octet-stream'
if "$TASHC" "$TMP/http_headers_cookies.tash" -o "$TMP/http_headers_cookies" >/dev/null 2>&1 && \
   [ "$("$TMP/http_headers_cookies" 2>&1)" = "$http_expected" ]; then
    pass_test "std-http-headers-cookies"
else
    fail_test "std-http-headers-cookies"
fi

cat > "$TMP/missing.tash" <<'EOF'
require "std/does_not_exist"
EOF
if out=$("$TASHC" --check "$TMP/missing.tash" 2>&1); then
    fail_test "std-missing-module: expected failure"
elif [[ "$out" == *"cannot find required file, chip, or std module 'std/does_not_exist'"* ]]; then
    pass_test "std-missing-module"
else
    fail_test "std-missing-module: $out"
fi

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
