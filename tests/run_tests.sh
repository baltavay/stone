#!/usr/bin/env bash
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TASHC="$ROOT/build/tashc"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

pass=0
fail=0

fail_test() {
    echo "FAIL: $1"
    fail=$((fail + 1))
}

pass_test() {
    echo "ok: $1"
    pass=$((pass + 1))
}

compile_and_check() {
    local name="$1" src="$2" expected="$3" mode="$4"
    local bin="$TMP/$name"
    local args=()
    if [ "$mode" = "release" ]; then args+=(--release); fi
    local err
    if ! err=$("$TASHC" "${args[@]}" "$src" -o "$bin" 2>&1); then
        fail_test "$name: compile failed: $err"
        return
    fi
    local out
    if ! out=$("$bin" 2>&1); then
        fail_test "$name: run failed"
        return
    fi
    if [ "$out" != "$expected" ]; then
        fail_test "$name: output mismatch"
        echo "  expected: $(printf '%q' "$expected")"
        echo "  got:      $(printf '%q' "$out")"
        return
    fi
    pass_test "$name"
}

compile_and_expect_error() {
    local name="$1" src="$2" pattern="$3"
    local out
    if out=$("$TASHC" "$src" -o "$TMP/$name" 2>&1); then
        fail_test "$name: expected compile failure"
        return
    fi
    if [[ "$out" != *"$pattern"* ]]; then
        fail_test "$name: error did not contain '$pattern' (got: $out)"
        return
    fi
    pass_test "$name"
}

HELLO_OUT="Hello, world!"
POLY_OUT=$'name=disk\nname=disk\n42\n0\n12.56636\n12'
FLOW_OUT=$'55\nnegative\nzero\npositive\n12\nab\ntrue\nsum=10, ok=true'
REQ_OUT="Hello from required module!"

compile_and_check hello-native "$ROOT/examples/hello.tash" "$HELLO_OUT" native
compile_and_check hello-release "$ROOT/examples/hello.tash" "$HELLO_OUT" release
compile_and_check polymorphism-native "$ROOT/examples/polymorphism.tash" "$POLY_OUT" native
compile_and_check polymorphism-release "$ROOT/examples/polymorphism.tash" "$POLY_OUT" release
compile_and_check control-flow-native "$ROOT/examples/control_flow.tash" "$FLOW_OUT" native
compile_and_check control-flow-release "$ROOT/examples/control_flow.tash" "$FLOW_OUT" release
compile_and_check require-native "$ROOT/examples/require_demo.tash" "$REQ_OUT" native
FEATURES_OUT=$'12\n6\n5\n11\n22\n41\nfloat=3.75, bool=false, eq=true, neq=true'
compile_and_check features-native "$ROOT/tests/cases/features.tash" "$FEATURES_OUT" native
LOOPS_OUT=$'0\n1\n2\n1\n3\nafter loop\n12\n0\n1\n3\n3\n3\n1\nlast-continue\nempty\ndo0\ndo1'
compile_and_check loops-native "$ROOT/examples/loops.tash" "$LOOPS_OUT" native
compile_and_check loops-release "$ROOT/examples/loops.tash" "$LOOPS_OUT" release
TIMES_OUT=$'2\nt0\nt1\n6\nb0\nb1\n0\n1\n2\ndone'
compile_and_check times-native "$ROOT/tests/cases/times.tash" "$TIMES_OUT" native
compile_and_check times-release "$ROOT/tests/cases/times.tash" "$TIMES_OUT" release
COND_OUT=$'unless-true\nunless-else\npost-if\npost-unless\n4\nt\nf\nbig\n7\n9\nnegative\nzero\npositive\nlow\nlow\nthree\nother\nletters\n100\ntwo-three'
compile_and_check conditionals-native "$ROOT/tests/cases/conditionals_full.tash" "$COND_OUT" native
compile_and_check conditionals-release "$ROOT/tests/cases/conditionals_full.tash" "$COND_OUT" release
LOOPS_FULL_OUT=$'dw1\ndw2\nafter2\ndw3\nafter3\ndu1\ndu2\nk1\nk3\n8\nd3\nd2\nd1\ns1\ns3\ns5\ns7\ns9\nneg10\nneg7\nneg4\ndone\nt0\nt2\ni1\ni2\nredo\nn1\nn2\nloop-break\nfalse'
compile_and_check loops-full-native "$ROOT/tests/cases/loops_full.tash" "$LOOPS_FULL_OUT" native
compile_and_check loops-full-release "$ROOT/tests/cases/loops_full.tash" "$LOOPS_FULL_OUT" release
CASE_UNION_OUT=$'a=10\nbc\nbc\nA\nyes'
compile_and_check case-union-native "$ROOT/tests/cases/case_union_full.tash" "$CASE_UNION_OUT" native
compile_and_check case-union-release "$ROOT/tests/cases/case_union_full.tash" "$CASE_UNION_OUT" release
ERROR_OUT=$'true\n42\ntrue\nempty\nempty\nerror branch\ntrue:2.5\ntrue:false\n7\nbad-int\n17\ntrue:empty\ntrue:failed:5\ntrue\nfalse\n7\nfalse\ntrue\nnone branch\n8\ntrue'
compile_and_check error-native "$ROOT/tests/cases/error_handling_full.tash" "$ERROR_OUT" native
compile_and_check error-release "$ROOT/tests/cases/error_handling_full.tash" "$ERROR_OUT" release
NS_OUT=$'outer-x\nThing\nouter-from-factory\nother\nnested\nnested\nouter-typed'
compile_and_check namespaces-native "$ROOT/tests/cases/namespaces.tash" "$NS_OUT" native
compile_and_check namespaces-release "$ROOT/tests/cases/namespaces.tash" "$NS_OUT" release
EXTEND_OUT=$'hi Bob\nhi Bob\n42\nhi Ann\nshout hey'
compile_and_check extend-dsl-native "$ROOT/tests/cases/extend_dsl.tash" "$EXTEND_OUT" native
compile_and_check extend-dsl-release "$ROOT/tests/cases/extend_dsl.tash" "$EXTEND_OUT" release
BLOCKS_OUT=$'6\n7\n12\nbegin Hello\ninside\nend Hello\n4\n15\n6\n12'
compile_and_check blocks-native "$ROOT/tests/cases/blocks.tash" "$BLOCKS_OUT" native
compile_and_check blocks-release "$ROOT/tests/cases/blocks.tash" "$BLOCKS_OUT" release
COLL_OUT=$'5\n33\n5\n4\n2\n20\n99\neven=4\n0\n3\n11\ntrue\nfalse\ntrue\nfalse\na=11\nc=3\nfalse'
compile_and_check collections-native "$ROOT/tests/cases/collections.tash" "$COLL_OUT" native
compile_and_check collections-release "$ROOT/tests/cases/collections.tash" "$COLL_OUT" release
ARRAY_NEW_OUT=$'5\n0\n7\n0\n3\n0\nx\n0\n4\n5'
compile_and_check array-new-native "$ROOT/tests/cases/array_new.tash" "$ARRAY_NEW_OUT" native
compile_and_check array-new-release "$ROOT/tests/cases/array_new.tash" "$ARRAY_NEW_OUT" release
LOOP_BOUNDS_OUT=$'23\n12\n0\n0\n0\n45\n3'
compile_and_check loop-bounds-native "$ROOT/tests/cases/loop_bounds.tash" "$LOOP_BOUNDS_OUT" native
compile_and_check loop-bounds-release "$ROOT/tests/cases/loop_bounds.tash" "$LOOP_BOUNDS_OUT" release
PROC_OUT=$'42\n14\n6\n5\n1\n3\n6\nHi Bob\n115\n15'
compile_and_check procs-native "$ROOT/tests/cases/procs.tash" "$PROC_OUT" native
compile_and_check procs-release "$ROOT/tests/cases/procs.tash" "$PROC_OUT" release
MODGEN_OUT=$'5\nbox\n10\nhi\nbox\n7\nok\ntrue\nlocalhost:8080\n30\nguest\n8\n1\n2'
compile_and_check modules-generics-native "$ROOT/tests/cases/modules_generics.tash" "$MODGEN_OUT" native
compile_and_check modules-generics-release "$ROOT/tests/cases/modules_generics.tash" "$MODGEN_OUT" release
compile_and_expect_error bad-private "$ROOT/tests/cases/bad_private.tash" \
    "private method 'Safe.internal' is not accessible"
ARGS_OUT=$'16\n13\n26\n12\n8\n10\n9\n7\n14\n13\n1\n4\n5'
compile_and_check args-native "$ROOT/tests/cases/args.tash" "$ARGS_OUT" native
compile_and_check args-release "$ROOT/tests/cases/args.tash" "$ARGS_OUT" release
compile_and_expect_error bad-keyword "$ROOT/tests/cases/bad_keyword.tash" \
    "missing keyword argument 'b' for 'k'"
EXC_OUT=$'6\ncaught: negative\nafter\nrescued negative\nensure\nensure inner\nouter caught inner\nin rescue first\nensure runs\nouter: second\ninner again\nouter again\nensure return\n10\ndone'
compile_and_check exceptions-native "$ROOT/tests/cases/exceptions.tash" "$EXC_OUT" native
compile_and_check exceptions-release "$ROOT/tests/cases/exceptions.tash" "$EXC_OUT" release
TRAITS_OUT=$'circle\nhi circle\nrect\ncircle\nhi circle\ntrue\nfalse\ntrue\ncase circle circle\nhi Ann\n30\ntrue\ntrue\ntrue\nAnn\ntrue\nmixin\nhi mixin\nheld rect\n3\ncircle\nrect\ncircle\ncircle\nrect\nrect\nrect\nT:circle\nT:circle\n10\n0\nrect\n42\n1\n2\n3\ntouch one'
compile_and_check traits-native "$ROOT/tests/cases/traits.tash" "$TRAITS_OUT" native
compile_and_check traits-release "$ROOT/tests/cases/traits.tash" "$TRAITS_OUT" release
compile_and_expect_error bad-trait-missing "$ROOT/tests/cases/bad_trait_missing.tash" \
    "trait method 'Named#label' must be implemented by 'Bad'"
compile_and_expect_error bad-trait-signature "$ROOT/tests/cases/bad_trait_signature.tash" \
    "method 'Bad#label' does not match trait method 'Named#label' signature"
compile_and_expect_error bad-trait-fields "$ROOT/tests/cases/bad_trait_fields.tash" \
    "trait module 'Named' cannot declare fields"
compile_and_expect_error bad-trait-new "$ROOT/tests/cases/bad_trait_new.tash" \
    "trait module 'Named' cannot be instantiated"

compile_and_expect_error bad-constraint "$ROOT/tests/cases/bad_constraint.tash" \
    "constraint violation: Int64 does not include Named"
compile_and_expect_error bad-mixin-field "$ROOT/tests/cases/bad_mixin.tash" \
    "module 'Bad' has no field '@name'"
compile_and_expect_error bad-union-member "$ROOT/tests/cases/bad_union.tash" \
    "type 'C' is not a member of union 'U'"
compile_and_expect_error bad-mixin-conflict "$ROOT/tests/cases/bad_mixin_conflict.tash" \
    "conflicting mixin method 'same' in module 'C'"
compile_and_expect_error bad-break-outside "$ROOT/tests/cases/bad_break.tash" \
    "'break' outside a loop"
compile_and_expect_error bad-for-range "$ROOT/tests/cases/bad_for_range.tash" \
    "for range start must be integer, got Float64"
compile_and_expect_error bad-times-receiver "$ROOT/tests/cases/bad_times.tash" \
    "times requires an integer receiver, got String"
compile_and_expect_error bad-if-expr-no-else "$ROOT/tests/cases/bad_if_expr_no_else.tash" \
    "if/unless expression requires an else branch"
compile_and_expect_error bad-case-expr-no-else "$ROOT/tests/cases/bad_case_expr_no_else.tash" \
    "case expression requires an else branch"
compile_and_expect_error bad-step-zero "$ROOT/tests/cases/bad_step_zero.tash" \
    "step cannot be 0"
compile_and_expect_error bad-unless-elsif "$ROOT/tests/cases/bad_unless_elsif.tash" \
    "'unless' does not support 'elsif'"
compile_and_expect_error bad-redo "$ROOT/tests/cases/bad_redo.tash" \
    "'redo' outside a loop"
compile_and_expect_error bad-case-value-subject "$ROOT/tests/cases/bad_case_value_subject.tash" \
    "case subject type M is not supported for value patterns"
compile_and_expect_error bad-do-block "$ROOT/tests/cases/bad_do_block.tash" \
    "each requires Array, Slice, or Hash, got Int64"
compile_and_expect_error bad-yield-outside "$ROOT/tests/cases/bad_yield_outside.tash" \
    "'yield' outside a block call"
compile_and_expect_error bad-block-missing "$ROOT/tests/cases/bad_block_missing.tash" \
    "uses 'yield' but was called without a block"
compile_and_expect_error bad-block-params "$ROOT/tests/cases/bad_block_params.tash" \
    "block expects 3 parameter(s), but yield passes 2"
compile_and_expect_error bad-ok-context "$ROOT/tests/cases/bad_ok_context.tash" \
    "Ok requires an expected Result(T, E) type context"
compile_and_expect_error bad-some-context "$ROOT/tests/cases/bad_some_context.tash" \
    "Some requires an expected Option(T) type context"
compile_and_expect_error bad-none-context "$ROOT/tests/cases/bad_none_context.tash" \
    "None requires an expected Option(T) type context"
compile_and_expect_error bad-try-nonresult "$ROOT/tests/cases/bad_try_nonresult.tash" \
    "try requires a Result(T, E) expression"
compile_and_expect_error bad-try-return-type "$ROOT/tests/cases/bad_try_return_type.tash" \
    "try requires the enclosing function to return Result(T, E)"
compile_and_expect_error bad-try-error-type "$ROOT/tests/cases/bad_try_error_type.tash" \
    "try error type mismatch: expected Int64, got String"
compile_and_expect_error bad-top-extend "$ROOT/tests/cases/bad_extend.tash" \
    "top-level extend refers to unknown module 'MissingModule'"

check_runtime_panic() {
    local name="$1" src="$2" expected_msg="$3" mode="${4:-native}"
    local bin="$TMP/$name"
    local args=()
    if [ "$mode" = "release" ]; then args+=(--release); fi
    if ! "$TASHC" "${args[@]}" "$src" -o "$bin" >/dev/null 2>&1; then
        fail_test "$name: compile failed"
        return
    fi
    local out status
    out=$("$bin" 2>&1)
    status=$?
    if [ "$status" -ne 0 ] && [[ "$out" == *"$expected_msg"* ]]; then
        pass_test "$name"
    else
        fail_test "$name: expected failure with '$expected_msg', got status $status output '$out'"
    fi
}

check_runtime_panic panic-unwrap "$ROOT/tests/cases/panic_unwrap.tash" "panic: unwrap on Err"
check_runtime_panic panic-builtin "$ROOT/tests/cases/panic_builtin.tash" "panic: fatal error"
check_runtime_panic panic-array-new "$ROOT/tests/cases/panic_array_new.tash" "panic: Array.new length must be non-negative"
check_runtime_panic panic-array-new-release "$ROOT/tests/cases/panic_array_new.tash" "panic: Array.new length must be non-negative" release
check_runtime_panic panic-loop-bounds-native "$ROOT/tests/cases/panic_loop_bounds.tash" "panic: Array index out of bounds" native
check_runtime_panic panic-loop-bounds-release "$ROOT/tests/cases/panic_loop_bounds.tash" "panic: Array index out of bounds" release
check_runtime_panic panic-loop-mutated-native "$ROOT/tests/cases/panic_loop_mutated.tash" "panic: Array index out of bounds" native
check_runtime_panic panic-loop-mutated-release "$ROOT/tests/cases/panic_loop_mutated.tash" "panic: Array index out of bounds" release
check_runtime_panic panic-loop-negative-native "$ROOT/tests/cases/panic_loop_negative.tash" "panic: Array index out of bounds" native
check_runtime_panic panic-loop-negative-release "$ROOT/tests/cases/panic_loop_negative.tash" "panic: Array index out of bounds" release

mkdir -p "$TMP/reqapp/models/deep" "$TMP/reqapp/controllers"
printf 'not source\n' > "$TMP/reqapp/models/README.md"
cat > "$TMP/reqapp/models/user.tash" <<'EOF'
module ReqApp::Models::User
  def self.name : String
    "user"
  end
end
EOF
cat > "$TMP/reqapp/models/deep/role.tash" <<'EOF'
module ReqApp::Models::Deep::Role
  def self.label : String
    "admin"
  end
end
EOF
cat > "$TMP/reqapp/controllers/users.tash" <<'EOF'
module ReqApp::Controllers::Users
  def self.show : String
    ReqApp::Models::User.name() + " " + ReqApp::Models::Deep::Role.label()
  end
end
EOF
cat > "$TMP/reqapp/app.tash" <<'EOF'
require "./models"
require "./controllers"
puts ReqApp::Controllers::Users.show()
EOF
compile_and_check require-directory "$TMP/reqapp/app.tash" "user admin" native

if "$TASHC" --emit-c "$ROOT/examples/hello.tash" -o "$TMP/hello.c" >/dev/null 2>&1 && [ -s "$TMP/hello.c" ]; then
    pass_test emit-c
else
    fail_test emit-c
fi

if "$TASHC" "$ROOT/tests/cases/main_exit.tash" -o "$TMP/main_exit" >/dev/null 2>&1; then
    "$TMP/main_exit"
    status=$?
    if [ "$status" -eq 7 ]; then
        pass_test explicit-main-exit
    else
        fail_test "explicit-main-exit: expected 7, got $status"
    fi
else
    fail_test explicit-main-exit-compile
fi

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
