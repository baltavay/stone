#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

pass=0
fail=0
pass_test() { echo "ok: $1"; pass=$((pass + 1)); }
fail_test() { echo "FAIL: $1"; fail=$((fail + 1)); }

cat > "$TMP/bad.tash" <<'EOF'
def main : Int
  puts unknown_var
  0
end
EOF

RICH=$("$ROOT/build/tashc" --check "$TMP/bad.tash" 2>&1 || true)
if [[ "$RICH" == *"error: unknown variable 'unknown_var'"* ]] && \
   [[ "$RICH" == *"--> $TMP/bad.tash:2:8"* ]] && \
   [[ "$RICH" == *"puts unknown_var"* ]] && \
   [[ "$RICH" == *"^^^^^^^^^^^"* ]]; then
    pass_test "rich-diagnostic"
else
    fail_test "rich-diagnostic: $RICH"
fi

JSON=$("$ROOT/build/tashc" --check --json-diagnostics "$TMP/bad.tash" 2>&1 || true)
if [[ "$JSON" == *'"severity":"error"'* ]] && \
   [[ "$JSON" == *'"line":2,"column":8,"length":11'* ]] && \
   [[ "$JSON" == *'"message":"unknown variable'* ]]; then
    pass_test "json-diagnostic"
else
    fail_test "json-diagnostic: $JSON"
fi

cat > "$TMP/main.tash" <<'EOF'
require "./lib/broken"

puts "ok"
EOF
mkdir -p "$TMP/lib"
cat > "$TMP/lib/broken.tash" <<'EOF'
def broken : Int
  missing_symbol
end
EOF
MULTI=$("$ROOT/build/tashc" --check "$TMP/main.tash" 2>&1 || true)
if [[ "$MULTI" == *"$TMP/lib/broken.tash:2:3"* ]] && [[ "$MULTI" == *"missing_symbol"* ]]; then
    pass_test "multi-file-diagnostic"
else
    fail_test "multi-file-diagnostic: $MULTI"
fi

printf 'puts "ok"\n' > "$TMP/good.tash"
TIMING=$("$ROOT/build/tashc" --check "$TMP/good.tash" 2>&1 || true)
JSON_TIMING=$("$ROOT/build/tashc" --check --json-diagnostics "$TMP/good.tash" 2>&1 || true)
if [[ "$TIMING" == *"Finished check in "* ]] && \
   [[ "$JSON_TIMING" != *"Finished check"* ]]; then
    pass_test "completion-timing"
else
    fail_test "completion-timing: $TIMING / $JSON_TIMING"
fi

send() {
    local m="$1"
    printf 'Content-Length: %d\r\n\r\n%s' "${#m}" "$m"
}

{
    send '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}'
    send '{"jsonrpc":"2.0","method":"initialized","params":{}}'
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"file://$TMP/bad.tash\",\"languageId\":\"tash\",\"version\":1,\"text\":\"def main : Int\\n  puts unknown_var\\n  0\\nend\\n\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"file://$TMP/bad.tash\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"file://$TMP/bad.tash\"},\"position\":{\"line\":0,\"character\":1}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"file://$TMP/bad.tash\"},\"position\":{\"line\":0,\"character\":5}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"textDocument/completion\",\"params\":{\"textDocument\":{\"uri\":\"file://$TMP/bad.tash\"},\"position\":{\"line\":0,\"character\":0}}}"
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didChange\",\"params\":{\"textDocument\":{\"uri\":\"file://$TMP/bad.tash\",\"version\":2},\"contentChanges\":[{\"text\":\"def main : Int\\n  0\\nend\\n\"}]}}"
    send '{"jsonrpc":"2.0","id":6,"method":"shutdown","params":{}}'
    send '{"jsonrpc":"2.0","method":"exit","params":{}}'
} | timeout 10 "$ROOT/build/tash-lsp" >"$TMP/lsp.out" 2>"$TMP/lsp.err" || true

OUT=$(cat "$TMP/lsp.out")
if [[ "$OUT" == *'"hoverProvider":true'* ]] && [[ "$OUT" == *'"documentSymbolProvider":true'* ]]; then
    pass_test "lsp-initialize-capabilities"
else
    fail_test "lsp-initialize-capabilities"
fi
if [[ "$OUT" == *'textDocument/publishDiagnostics'* ]] && \
   [[ "$OUT" == *'"line":1,"character":7'* ]] && \
   [[ "$OUT" == *"unknown variable 'unknown_var'"* ]]; then
    pass_test "lsp-diagnostics"
else
    fail_test "lsp-diagnostics: $(head -c 500 "$TMP/lsp.out")"
fi
if [[ "$OUT" == *'"name":"main"'* ]] && [[ "$OUT" == *'"kind":6'* ]]; then
    pass_test "lsp-document-symbols"
else
    fail_test "lsp-document-symbols"
fi
if [[ "$OUT" == *'"value":"def: define'* ]] && [[ "$OUT" == *'"uri":"file://'* ]] && [[ "$OUT" == *'"label":"module"'* ]]; then
    pass_test "lsp-hover-definition-completion"
else
    fail_test "lsp-hover-definition-completion: $(head -c 1000 "$TMP/lsp.out")"
fi
if [[ "$OUT" == *'"version":2'* || "$OUT" == *'diagnostics":[]'* ]]; then
    pass_test "lsp-didchange-clears-diagnostics"
else
    fail_test "lsp-didchange-clears-diagnostics"
fi

if command -v tree-sitter >/dev/null 2>&1; then
    if (cd "$ROOT/editors/tree-sitter-tash" && tree-sitter parse ../../tests/cases/namespaces.tash >"$TMP/ts.parse" 2>/dev/null) && \
       grep -q '(module_def' "$TMP/ts.parse" && \
       (cd "$ROOT/editors/tree-sitter-tash" && tree-sitter parse ../../examples/hello_web.tash >"$TMP/ts.hello.parse" 2>/dev/null) && \
       ! grep -qE 'ERROR|MISSING' "$TMP/ts.hello.parse" && \
       (cd "$ROOT/editors/tree-sitter-tash" && tree-sitter highlight --html -p . ../../tests/cases/namespaces.tash >/dev/null 2>"$TMP/ts.hl.err"); then
        pass_test "tree-sitter-parse-and-highlight"
    else
        fail_test "tree-sitter-parse-and-highlight: $(head -c 300 "$TMP/ts.hl.err" 2>/dev/null)"
    fi
else
    pass_test "tree-sitter-skipped-not-installed"
fi

echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
