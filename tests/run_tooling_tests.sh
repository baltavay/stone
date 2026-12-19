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

mkdir -p "$TMP/proj/src"
cat > "$TMP/proj/src/lib.tash" <<'EOF'
def helper_def : Int
  7
end
EOF
cat > "$TMP/proj/src/mod.tash" <<'EOF'
def call_helper : Int
  helper_def()
end
EOF
cat > "$TMP/proj/src/app.tash" <<'EOF'
require "./lib"
require "./mod"
puts call_helper()
EOF
cat > "$TMP/libonly.tash" <<'EOF'
module LibOnly
  def self.value : Int
    3
  end
end
EOF
if "$ROOT/build/tashc" --check --library "$TMP/libonly.tash" >/dev/null 2>&1 && \
   ! "$ROOT/build/tashc" --check "$TMP/libonly.tash" >/dev/null 2>&1; then
    pass_test "library-check-mode"
else
    fail_test "library-check-mode"
fi

{
    send '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}'
    send '{"jsonrpc":"2.0","method":"initialized","params":{}}'
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"file://$TMP/proj/src/mod.tash\",\"languageId\":\"tash\",\"version\":1,\"text\":\"def call_helper : Int\\n  helper_def()\\nend\\n\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"file://$TMP/proj/src/mod.tash\"},\"position\":{\"line\":1,\"character\":3}}}"
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"file://$TMP/proj/src/app.tash\",\"languageId\":\"tash\",\"version\":1,\"text\":\"require \\\"./lib\\\"\\nrequire \\\"./mod\\\"\\nputs call_helper()\\n\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"file://$TMP/proj/src/app.tash\"},\"position\":{\"line\":1,\"character\":12}}}"
    send '{"jsonrpc":"2.0","id":4,"method":"shutdown","params":{}}'
    send '{"jsonrpc":"2.0","method":"exit","params":{}}'
} | timeout 10 "$ROOT/build/tash-lsp" >"$TMP/lsp_proj.out" 2>"$TMP/lsp_proj.err" || true
PROJ_OUT=$(cat "$TMP/lsp_proj.out")
if [[ "$PROJ_OUT" != *"no top-level statements"* ]] && \
   [[ "$PROJ_OUT" == *'"uri":"file:///'"${TMP#/}"'/proj/src/lib.tash"'* ]] && \
   [[ "$PROJ_OUT" == *'"uri":"file:///'"${TMP#/}"'/proj/src/mod.tash"'* ]]; then
    pass_test "lsp-project-module-and-required-definition"
else
    fail_test "lsp-project-module-and-required-definition: $(head -c 1200 "$TMP/lsp_proj.out")"
fi

printf 'def  main : Int\n    x=1+2  \n  if x>2\n    puts   "hi"   \n  end\n  x\nend\n' > "$TMP/fmt.tash"
FMT_OUT=$("$ROOT/build/tashfmt" "$TMP/fmt.tash")
FMT_EXPECTED=$'def main : Int\n  x = 1 + 2\n  if x > 2\n    puts "hi"\n  end\n  x\nend'
if [[ "$FMT_OUT" == "$FMT_EXPECTED" ]] && \
   ! "$ROOT/build/tashfmt" --check "$TMP/fmt.tash" >/dev/null 2>&1; then
    pass_test "tashfmt-format"
else
    fail_test "tashfmt-format: $(printf '%q' "$FMT_OUT")"
fi
printf '%s\n' "$FMT_OUT" > "$TMP/fmt_clean.tash"
if "$ROOT/build/tashfmt" --check "$TMP/fmt_clean.tash" >/dev/null 2>&1; then
    pass_test "tashfmt-idempotent-check"
else
    fail_test "tashfmt-idempotent-check"
fi
LINT_OUT=$("$ROOT/build/tashfmt" --lint "$TMP/fmt.tash" 2>&1 || true)
if [[ "$LINT_OUT" == *"Layout/TrailingWhitespace"* ]] && \
   [[ "$LINT_OUT" == *"Layout/SpaceAroundOperators"* ]]; then
    pass_test "tashfmt-lint"
else
    fail_test "tashfmt-lint: $LINT_OUT"
fi
cat > "$TMP/lint_rules.tash" <<'EOF'
module foo
  def Bad() : Void
    X=1
    x  = 1
    x = x
    if !x
      while true
        break
      end
      while(x)
        break
      end
      puts x == x
      foo( x , y:Int)
      foo do|x|
        puts x
      end
      puts 100000
      foo()
      self.bad
    end
    #comment
    #
  end
end
EOF
RULES_OUT=$("$ROOT/build/tashfmt" --lint "$TMP/lint_rules.tash" 2>&1 || true)
RULES_OK=1
for code in \
    Naming/ClassAndModuleCamelCase Naming/MethodName Naming/VariableName \
    Style/DefWithParentheses Style/NegatedIf Style/NumericLiterals Style/RedundantSelf \
    Style/MethodCallWithoutArgsParentheses \
    Layout/ExtraSpacing Layout/SpaceInsideParens Layout/SpaceBeforeComma \
    Layout/SpaceAfterColon Layout/SpaceAfterKeyword \
    Layout/SpaceAroundBlockParameters Layout/LeadingCommentSpace Layout/EmptyComment \
    Lint/LiteralAsCondition Lint/BinaryOperatorWithIdenticalOperands Lint/SelfAssignment
do
    if [[ "$RULES_OUT" != *"$code"* ]]; then
        RULES_OK=0
        echo "missing rule $code"
    fi
done
if [ "$RULES_OK" -eq 1 ]; then
    pass_test "linter-rubocop-rules"
else
    fail_test "linter-rubocop-rules: $(head -c 2000 <<< "$RULES_OUT")"
fi
cat > "$TMP/lint_regressions.tash" <<'EOF'
module LintRegression
  def self.build : Int
    1
  end

  def defaulted(x : Int = 1) : Int
    x
  end

  def named(a : Int, *, b : Int = 2, c : Int) : Int
    a + b + c
  end

  def apply(context : Ctx, value : String) : Int
    context.response.body = value
    if context.limit > value.length || value.length - context.limit > 10
      return 2
    end
    if !context.enabled
      return 3
    else
      return 4
    end
  end

  def trailing(a : Int,
               b : Int) : Int
    a + b
  end
end

alias Shape = LintRegression | String
EOF
REG_OUT=$("$ROOT/build/tashfmt" --lint "$TMP/lint_regressions.tash" 2>&1 || true)
REG_OK=1
for code in Style/RedundantSelf Lint/SelfAssignment Naming/VariableName \
            Lint/BinaryOperatorWithIdenticalOperands Layout/SpaceAfterComma \
            Layout/SpaceBeforeColon Layout/SpaceAroundOperators Layout/IndentationWidth \
            Style/NegatedIf Style/UnlessElse
do
    if [[ "$REG_OUT" == *"$code"* ]]; then
        REG_OK=0
        echo "false positive $code"
    fi
done
if [ "$REG_OK" -eq 1 ]; then
    pass_test "linter-false-positive-regressions"
else
    fail_test "linter-false-positive-regressions: $(head -c 2000 <<< "$REG_OUT")"
fi
cat > "$TMP/lint_metrics.tash" <<'EOF'
def many(a : Int, b : Int, c : Int, d : Int, e : Int, f : Int) : Int
  i = i + 1
  if a == 1
    return 1
  elsif a == 2
    return 2
  elsif a == 3
    return 3
  elsif a == 4
    return 4
  elsif a == 5
    return 5
  elsif a == 6
    return 6
  elsif a == 7
    return 7
  elsif a == 8
    return 8
  elsif a == 9 && b == 9 && c == 9 && d == 9 && e == 9 && f == 9
    return 9
  end
  unless a == 0
    1
  else
    2
  end
  if b == 0
    i = 1
  end
  a
  a
  a
  i
end
EOF
METRICS_OUT=$(TASH_LINT_METRICS=1 "$ROOT/build/tashfmt" --lint "$TMP/lint_metrics.tash" 2>&1 || true)
METRICS_OK=1
for code in \
    Metrics/MethodLength Metrics/CyclomaticComplexity Metrics/AbcSize \
    Metrics/ParameterLists Style/CaseLikeIf Style/IfUnlessModifier \
    Style/UnlessElse Lint/Void
do
    if [[ "$METRICS_OUT" != *"$code"* ]]; then
        METRICS_OK=0
        echo "missing metrics/style/lint rule $code"
    fi
done
if [ "$METRICS_OK" -eq 1 ] && [[ "$METRICS_OUT" != *"Lint/SelfAssignment"* ]]; then
    pass_test "linter-metrics-and-selfassignment-regression"
else
    fail_test "linter-metrics-and-selfassignment-regression: $(head -c 2000 <<< "$METRICS_OUT")"
fi

FMT_URI="file://$TMP/fmt_lsp.tash"
FMT_JSON='def main : Int\n  x=1  \n  x\nend\n'
{
    send '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}'
    send '{"jsonrpc":"2.0","method":"initialized","params":{}}'
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"$FMT_URI\",\"languageId\":\"tash\",\"version\":1,\"text\":\"$FMT_JSON\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/formatting\",\"params\":{\"textDocument\":{\"uri\":\"$FMT_URI\"},\"options\":{\"tabSize\":2,\"insertSpaces\":true}}}"
    send '{"jsonrpc":"2.0","id":3,"method":"shutdown","params":{}}'
    send '{"jsonrpc":"2.0","method":"exit","params":{}}'
} | timeout 10 "$ROOT/build/tash-lsp" >"$TMP/lsp_fmt.out" 2>"$TMP/lsp_fmt.err" || true
LFMT_OUT=$(cat "$TMP/lsp_fmt.out")
if [[ "$LFMT_OUT" == *'"documentFormattingProvider":true'* ]] && \
   [[ "$LFMT_OUT" == *'"source":"tash-lint"'* ]] && \
   [[ "$LFMT_OUT" == *'Layout/TrailingWhitespace'* ]] && \
   [[ "$LFMT_OUT" == *'Layout/SpaceAroundOperators'* ]] && \
   [[ "$LFMT_OUT" == *'"newText":"def main : Int\n  x = 1\n  x\nend\n"'* ]]; then
    pass_test "lsp-formatting-and-lint"
else
    fail_test "lsp-formatting-and-lint: $(head -c 1400 "$TMP/lsp_fmt.out")"
fi

QUEUED_URI="file://$TMP/queued_lsp.tash"
{
    send '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}'
    send '{"jsonrpc":"2.0","method":"initialized","params":{}}'
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"$QUEUED_URI\",\"languageId\":\"tash\",\"version\":1,\"text\":\"def main : Int\\n  x=1\\n  x\\nend\\n\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didChange\",\"params\":{\"textDocument\":{\"uri\":\"$QUEUED_URI\",\"version\":2},\"contentChanges\":[{\"text\":\"def main : Int\\n  x=1  \\n  x\\nend\\n\"}]}}"
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didChange\",\"params\":{\"textDocument\":{\"uri\":\"$QUEUED_URI\",\"version\":3},\"contentChanges\":[{\"text\":\"def main : Int\\n  x=1  \\n  x\\nend\\n\"}]}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/formatting\",\"params\":{\"textDocument\":{\"uri\":\"$QUEUED_URI\"},\"options\":{\"tabSize\":2,\"insertSpaces\":true}}}"
    send '{"jsonrpc":"2.0","id":3,"method":"shutdown","params":{}}'
    send '{"jsonrpc":"2.0","method":"exit","params":{}}'
} | timeout 10 "$ROOT/build/tash-lsp" >"$TMP/lsp_queued.out" 2>"$TMP/lsp_queued.err" || true
LQUEUED=$(cat "$TMP/lsp_queued.out")
if [[ "$LQUEUED" == *'"id":2,"result":[{"range"'* ]] && \
   [[ "$LQUEUED" == *'"newText":"def main : Int\n  x = 1\n  x\nend\n"'* ]]; then
    pass_test "lsp-queued-didchange-formatting"
else
    fail_test "lsp-queued-didchange-formatting: $(head -c 1400 "$TMP/lsp_queued.out")"
fi

cat > "$TMP/lint_type_method_self.tash" <<'EOF'
module M

  def self.first : Int
    self.second
  end

  def self.second : Int
    1
  end
end
EOF
LINT_TYPE_SELF=$("$ROOT/build/tashfmt" --lint "$TMP/lint_type_method_self.tash" 2>&1 || true)
if [ -z "$LINT_TYPE_SELF" ]; then
    pass_test "linter-type-method-self"
else
    fail_test "linter-type-method-self: $LINT_TYPE_SELF"
fi

cat > "$TMP/blank_lines.tash" <<'EOF'
module A
  def one : Int
    1
  end
  def two : Int
    2
  end
end
EOF
BLANK_LINT=$("$ROOT/build/tashfmt" --lint "$TMP/blank_lines.tash" 2>&1 || true)
if [[ "$BLANK_LINT" == *"Layout/EmptyLineBetweenDefs"* ]] && \
   [[ "$BLANK_LINT" == *"blank_lines.tash:2:"* ]] && \
   [[ "$BLANK_LINT" == *"blank_lines.tash:5:"* ]]; then
    pass_test "linter-empty-line-between-defs"
else
    fail_test "linter-empty-line-between-defs: $BLANK_LINT"
fi
BLANK_FMT=$("$ROOT/build/tashfmt" "$TMP/blank_lines.tash")
if [[ "$BLANK_FMT" == *$'module A\n\n  def one'* ]] && \
   [[ "$BLANK_FMT" == *$'  end\n\n  def two'* ]] && \
   [ -z "$("$ROOT/build/tashfmt" --lint <(printf '%s\n' "$BLANK_FMT") 2>&1 || true)" ]; then
    pass_test "formatter-empty-line-between-defs"
else
    fail_test "formatter-empty-line-between-defs: $BLANK_FMT"
fi
cat > "$TMP/one_module.tash" <<'EOF'
module First
end

module Second
end

module Third
  module NestedOne
  end

  module NestedTwo
  end
end
EOF
ONE_MOD_LINT=$("$ROOT/build/tashfmt" --lint "$TMP/one_module.tash" 2>&1 || true)
ONE_MOD_COUNT=$(grep -c 'Style/OneModulePerFile' <<< "$ONE_MOD_LINT" || true)
if [[ "$ONE_MOD_LINT" == *"one_module.tash:4:1:"* ]] && \
   [[ "$ONE_MOD_LINT" == *"one_module.tash:7:1:"* ]] && \
   [[ "$ONE_MOD_LINT" == *"one_module.tash:11:3:"* ]] && \
   [ "$ONE_MOD_COUNT" -eq 3 ]; then
    pass_test "linter-one-module-per-file"
else
    fail_test "linter-one-module-per-file: $ONE_MOD_LINT"
fi
cat > "$TMP/one_module_nested.tash" <<'EOF'
module Outer

  module Inner

    module Deep
    end
  end
end
EOF
if [ -z "$("$ROOT/build/tashfmt" --lint "$TMP/one_module_nested.tash" 2>&1 || true)" ]; then
    pass_test "linter-one-module-nested-chain"
else
    fail_test "linter-one-module-nested-chain"
fi
cat > "$TMP/one_module_disabled.tash" <<'EOF'
# tashfmt: disable Style/OneModulePerFile
module A
end

module B
end
EOF
if [ -z "$("$ROOT/build/tashfmt" --lint "$TMP/one_module_disabled.tash" 2>&1 || true)" ]; then
    pass_test "linter-one-module-disable-directive"
else
    fail_test "linter-one-module-disable-directive"
fi
NAMED_FMT=$(printf 'puts add(1, c: 20)\n' | "$ROOT/build/tashfmt")
if [ "$NAMED_FMT" = "puts add(1, c: 20)" ]; then
    pass_test "formatter-named-argument-colon"
else
    fail_test "formatter-named-argument-colon: $NAMED_FMT"
fi

cat > "$TMP/lint_guard_duplicate.tash" <<'EOF'
def value(x : Int) : Int
  return 1 if x > 0
  x + 1
end

def copy(x : Int) : Int
  helper(x)
  helper(x)
  helper(x)
  H.raw(x, "<div>")
  H.raw(x, "<div>")
  yield
  yield
  x
end
EOF
GUARD_OUT=$("$ROOT/build/tashfmt" --lint "$TMP/lint_guard_duplicate.tash" 2>&1 || true)
GUARD_COUNT=$(grep -c 'Lint/ConsecutiveDuplicateLines' <<< "$GUARD_OUT" || true)
if [[ "$GUARD_OUT" == *"Layout/EmptyLineAfterGuardClause"* ]] && \
   [[ "$GUARD_OUT" == *"lint_guard_duplicate.tash:2:"* ]] && \
   [[ "$GUARD_OUT" == *"lint_guard_duplicate.tash:8:"* ]] && \
   [ "$GUARD_COUNT" -eq 1 ] && \
   [[ "$GUARD_OUT" != *":10:"* ]] && \
   [[ "$GUARD_OUT" != *":12:"* ]]; then
    pass_test "linter-guard-and-duplicate-lines"
else
    fail_test "linter-guard-and-duplicate-lines: $GUARD_OUT"
fi
GUARD_FMT=$("$ROOT/build/tashfmt" "$TMP/lint_guard_duplicate.tash")
if [[ "$GUARD_FMT" == *$'  return 1 if x > 0\n\n  x + 1'* ]] && \
   [[ "$GUARD_FMT" != *"Layout/"* ]]; then
    pass_test "formatter-empty-line-after-guard"
else
    fail_test "formatter-empty-line-after-guard: $GUARD_FMT"
fi
cat > "$TMP/lint_guard_clean.tash" <<'EOF'
def value(x : Int) : Int
  return 1 if x > 0

  x + 1
end
EOF
if [ -z "$("$ROOT/build/tashfmt" --lint "$TMP/lint_guard_clean.tash" 2>&1 || true)" ]; then
    pass_test "linter-guard-clean"
else
    fail_test "linter-guard-clean"
fi

cat > "$TMP/lint_nested_module.tash" <<'EOF'
module Outer::bad_name
  def self.value : Int
    1
  end
end
EOF
LINT_NESTED=$("$ROOT/build/tashfmt" --lint "$TMP/lint_nested_module.tash" 2>&1 || true)
if [[ "$LINT_NESTED" == *"Naming/ClassAndModuleCamelCase"* ]]; then
    pass_test "linter-nested-module-name"
else
    fail_test "linter-nested-module-name: $LINT_NESTED"
fi

mkdir -p "$TMP/nested/src/libs"
cat > "$TMP/nested/src/libs/deep.tash" <<'EOF'
module Outer
  module Inner
    def self.value : Int
      42
    end
    private def helper : Int
      1
    end
  end
end
EOF
cat > "$TMP/nested/src/app.tash" <<'EOF'
require "./libs"
puts Outer::Inner.value()
EOF
DEEP_URI="file://$TMP/nested/src/libs/deep.tash"
APP_URI="file://$TMP/nested/src/app.tash"
{
    send '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}'
    send '{"jsonrpc":"2.0","method":"initialized","params":{}}'
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"$DEEP_URI\",\"languageId\":\"tash\",\"version\":1,\"text\":\"module Outer\\n  module Inner\\n    def self.value : Int\\n      42\\n    end\\n    private def helper : Int\\n      1\\n    end\\n  end\\nend\\n\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"$DEEP_URI\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"$APP_URI\",\"languageId\":\"tash\",\"version\":1,\"text\":\"require \\\"./libs\\\"\\nputs Outer::Inner.value()\\n\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"$APP_URI\"},\"position\":{\"line\":1,\"character\":14}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"$APP_URI\"},\"position\":{\"line\":1,\"character\":19}}}"
    send '{"jsonrpc":"2.0","id":5,"method":"shutdown","params":{}}'
    send '{"jsonrpc":"2.0","method":"exit","params":{}}'
} | timeout 10 "$ROOT/build/tash-lsp" >"$TMP/lsp_nested.out" 2>"$TMP/lsp_nested.err" || true
LNESTED=$(cat "$TMP/lsp_nested.out")
if [[ "$LNESTED" == *'"name":"Outer::Inner"'* ]] && \
   [[ "$LNESTED" == *'"name":"helper"'* ]] && \
   [[ "$LNESTED" != *"no top-level statements"* ]] && \
   [[ "$LNESTED" == *'"uri":"'"$DEEP_URI"'"'* ]]; then
    pass_test "lsp-nested-modules-and-directory-require"
else
    fail_test "lsp-nested-modules-and-directory-require: $(head -c 1600 "$TMP/lsp_nested.out")"
fi

mkdir -p "$TMP/qual/src/core"
cat > "$TMP/qual/src/core/widget.tash" <<'EOF'
module App::Widget
  def self.name : String
    "widget"
  end
end
EOF
cat > "$TMP/qual/src/core/factory.tash" <<'EOF'
module App::Factory
  def build : App::Widget
    App::Widget.name
  end
end
EOF
QUAL_URI="file://$TMP/qual/src/core/factory.tash"
WIDGET_URI="file://$TMP/qual/src/core/widget.tash"
{
    send '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}'
    send '{"jsonrpc":"2.0","method":"initialized","params":{}}'
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"$QUAL_URI\",\"languageId\":\"tash\",\"version\":1,\"text\":\"module App::Factory\\n  def build : App::Widget\\n    App::Widget.name\\n  end\\nend\\n\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"$QUAL_URI\"},\"position\":{\"line\":2,\"character\":9}}}"
    send '{"jsonrpc":"2.0","id":3,"method":"shutdown","params":{}}'
    send '{"jsonrpc":"2.0","method":"exit","params":{}}'
} | timeout 10 "$ROOT/build/tash-lsp" >"$TMP/lsp_qual.out" 2>"$TMP/lsp_qual.err" || true
LQUAL=$(cat "$TMP/lsp_qual.out")
if [[ "$LQUAL" == *'"id":2,"result":{"uri":"'"$WIDGET_URI"'"'* ]] && \
   [[ "$LQUAL" != *'"id":2,"result":{"uri":"'"$QUAL_URI"'"'* ]]; then
    pass_test "lsp-qualified-type-definition"
else
    fail_test "lsp-qualified-type-definition: $(head -c 1600 "$TMP/lsp_qual.out")"
fi

mkdir -p "$TMP/fix/src"
cat > "$TMP/fix/src/lib.tash" <<'EOF'
module Demo::Widget
  name : String

  def initialize(@name : String)
    @name
  end

  def title : String
    @name
  end

  def self.build : Demo::Widget
    new("x")
  end
end

module Demo::Runner
  def self.run(w : Demo::Widget) : String
    w.title
  end
end
EOF
cat > "$TMP/fix/src/app.tash" <<'EOF'
require "./lib"

module Demo::App
  def self.main
    w = Demo::Widget.new("hi")
    w.title
    Demo::Widget.build.title
  end
end
EOF
FIX_APP="file://$TMP/fix/src/app.tash"
FIX_LIB="file://$TMP/fix/src/lib.tash"
FIX_APP_TEXT='require \"./lib\"\n\nmodule Demo::App\n  def self.main\n    w = Demo::Widget.new(\"hi\")\n    w.title\n    Demo::Widget.build.title\n  end\nend\n'
FIX_LIB_TEXT='module Demo::Widget\n  name : String\n\n  def initialize(@name : String)\n    @name\n  end\n\n  def title : String\n    @name\n  end\n\n  def self.build : Demo::Widget\n    new(\"x\")\n  end\nend\n\nmodule Demo::Runner\n  def self.run(w : Demo::Widget) : String\n    w.title\n  end\nend\n'
send_split() {
    local m="$1"
    local len=${#m}
    local cut=$((len / 2))
    printf 'Content-Length: %d\r\n\r\n%s' "$len" "${m:0:cut}"
    sleep 0.02
    printf '%s' "${m:cut}"
}
{
    send '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}'
    send '{"jsonrpc":"2.0","method":"initialized","params":{}}'
    send "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_APP\",\"languageId\":\"tash\",\"version\":1,\"text\":\"$FIX_APP_TEXT\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_APP\"},\"position\":{\"line\":4,\"character\":22}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_APP\"},\"position\":{\"line\":5,\"character\":8}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_APP\"},\"position\":{\"line\":6,\"character\":19}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_APP\"},\"position\":{\"line\":6,\"character\":25}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"textDocument/references\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_APP\"},\"position\":{\"line\":5,\"character\":8},\"context\":{\"includeDeclaration\":true}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"textDocument/references\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_APP\"},\"position\":{\"line\":5,\"character\":8},\"context\":{\"includeDeclaration\":false}}}"
    send_split "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_LIB\",\"languageId\":\"tash\",\"version\":1,\"text\":\"$FIX_LIB_TEXT\"}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_LIB\"},\"position\":{\"line\":4,\"character\":6}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"textDocument/references\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_LIB\"},\"position\":{\"line\":4,\"character\":6},\"context\":{\"includeDeclaration\":true}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":10,\"method\":\"textDocument/references\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_LIB\"},\"position\":{\"line\":4,\"character\":6},\"context\":{\"includeDeclaration\":false}}}"
    send "{\"jsonrpc\":\"2.0\",\"id\":11,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_LIB\"},\"position\":{\"line\":18,\"character\":6}}}"
    send_split "{\"jsonrpc\":\"2.0\",\"id\":12,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"$FIX_APP\"},\"position\":{\"line\":5,\"character\":8}}}"
    send '{"jsonrpc":"2.0","id":13,"method":"shutdown","params":{}}'
    send '{"jsonrpc":"2.0","method":"exit","params":{}}'
} | timeout 10 "$ROOT/build/tash-lsp" >"$TMP/lsp_fix.out" 2>"$TMP/lsp_fix.err" || true
LFIX=$(cat "$TMP/lsp_fix.out")
R2=$(printf '%s\n' "$LFIX" | grep '"id":2' || true)
R3=$(printf '%s\n' "$LFIX" | grep '"id":3' || true)
R4=$(printf '%s\n' "$LFIX" | grep '"id":4' || true)
R5=$(printf '%s\n' "$LFIX" | grep '"id":5' || true)
R6=$(printf '%s\n' "$LFIX" | grep '"id":6' || true)
R7=$(printf '%s\n' "$LFIX" | grep '"id":7' || true)
R8=$(printf '%s\n' "$LFIX" | grep '"id":8' || true)
R9=$(printf '%s\n' "$LFIX" | grep '"id":9' || true)
R10=$(printf '%s\n' "$LFIX" | grep '"id":10' || true)
R11=$(printf '%s\n' "$LFIX" | grep '"id":11' || true)
R12=$(printf '%s\n' "$LFIX" | grep '"id":12' || true)
if [[ "$LFIX" == *'"referencesProvider":true'* ]] && \
   [[ "$R2" == *"\"uri\":\"$FIX_LIB\""* && "$R2" == *'"line":3,"character":6'* ]] && \
   [[ "$R3" == *"\"uri\":\"$FIX_LIB\""* && "$R3" == *'"line":7,"character":6'* ]] && \
   [[ "$R4" == *"\"uri\":\"$FIX_LIB\""* && "$R4" == *'"line":11,"character":11'* ]] && \
   [[ "$R5" == *"\"uri\":\"$FIX_LIB\""* && "$R5" == *'"line":7,"character":6'* ]] && \
   [[ "$R8" == *"\"uri\":\"$FIX_LIB\""* && "$R8" == *'"line":1,"character":2'* ]] && \
   [[ "$R11" == *"\"uri\":\"$FIX_LIB\""* && "$R11" == *'"line":7,"character":6'* ]] && \
   [[ "$R12" == *"\"uri\":\"$FIX_LIB\""* && "$R12" == *'"line":7,"character":6'* ]]; then
    pass_test "lsp-definition-blank-lines-fields-constructors"
else
    fail_test "lsp-definition-blank-lines-fields-constructors: $(head -c 2200 "$TMP/lsp_fix.out")"
fi
if [[ "$R6" == *'"line":7,"character":6'* && "$R6" == *'"line":5,"character":6'* ]] && \
   [[ "$R7" != *'"line":7,"character":6'* && "$R7" == *'"line":5,"character":6'* ]] && \
   [[ "$R9" == *'"line":1,"character":2'* && "$R9" != *"std/http/upload.tash"* ]] && \
   [[ "$R10" != *'"line":1,"character":2'* && "$R10" == *'"line":4,"character":4'* ]]; then
    pass_test "lsp-references-include-declaration-and-field"
else
    fail_test "lsp-references-include-declaration-and-field: $(head -c 2200 "$TMP/lsp_fix.out")"
fi

if command -v tree-sitter >/dev/null 2>&1; then
    ts_ok=1
    for f in \
        ../../tests/cases/namespaces.tash \
        ../../tests/cases/collections.tash \
        ../../tests/cases/traits.tash \
        ../../tests/cases/exceptions.tash \
        ../../tests/cases/conditionals_full.tash \
        ../../examples/hello_web.tash \
        ../../examples/control_flow.tash \
        ../../std/web/application.tash; do
        if ! (cd "$ROOT/editors/tree-sitter-tash" && tree-sitter parse "$f" >"$TMP/ts.one.parse" 2>/dev/null); then
            ts_ok=0
            echo "tree-sitter parse failed: $f"
            break
        fi
        if grep -qE 'ERROR|MISSING' "$TMP/ts.one.parse"; then
            ts_ok=0
            echo "tree-sitter parse errors: $f"
            break
        fi
    done
    if [ "$ts_ok" -eq 1 ] && \
       (cd "$ROOT/editors/tree-sitter-tash" && tree-sitter highlight --check -p . ../../tests/cases/namespaces.tash >/dev/null 2>"$TMP/ts.hl.err"); then
        pass_test "tree-sitter-parse-and-highlight"
    else
        fail_test "tree-sitter-parse-and-highlight: $(head -c 500 "$TMP/ts.hl.err" 2>/dev/null)"
    fi
else
    pass_test "tree-sitter-skipped-not-installed"
fi

echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
