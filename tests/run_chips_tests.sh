#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

export GIT_AUTHOR_NAME="chips-test"
export GIT_AUTHOR_EMAIL="chips@example.com"
export GIT_COMMITTER_NAME="chips-test"
export GIT_COMMITTER_EMAIL="chips@example.com"

pass=0
fail=0
pass_test() { echo "ok: $1"; pass=$((pass + 1)); }
fail_test() { echo "FAIL: $1"; fail=$((fail + 1)); }

mkdir -p "$TMP/helper/src" "$TMP/greeter/src" "$TMP/app"

cat > "$TMP/helper/chips.yml" <<'EOF'
name: helper
version: 0.1.0
dependencies:
EOF
cat > "$TMP/helper/src/helper.tash" <<'EOF'
module Helper
  def self.message : String
    "helper"
  end
end
EOF
(cd "$TMP/helper" && git init -q -b main && git add -A && git commit -qm "init helper")

cat > "$TMP/greeter/chips.yml" <<EOF
name: greeter
version: 0.1.0
dependencies:
  helper:
    git: $TMP/helper
EOF
cat > "$TMP/greeter/src/greeter.tash" <<'EOF'
require "helper"

module Greeter
  def self.message : String
    "hello from chip + " + Helper.message
  end
end
EOF
(cd "$TMP/greeter" && git init -q -b main && git add -A && git commit -qm "init greeter" && git tag v0.1.0)

cat > "$TMP/app/chips.yml" <<EOF
name: app
version: 0.1.0
dependencies:
  greeter:
    git: $TMP/greeter
    version: 0.1.0
EOF
cat > "$TMP/app/main.tash" <<'EOF'
require "greeter"
puts Greeter.message
EOF

if (cd "$TMP/app" && "$ROOT/build/chips" install >"$TMP/install.log" 2>&1); then
    pass_test "chips-install"
else
    fail_test "chips-install: $(cat "$TMP/install.log")"
fi

if [ -f "$TMP/app/chips/greeter/src/greeter.tash" ] && \
   [ -f "$TMP/app/chips/helper/src/helper.tash" ] && \
   grep -q "commit:" "$TMP/app/chips.lock" && \
   grep -q "git:$TMP/helper" "$TMP/app/chips.lock"; then
    pass_test "chips-transitive-and-lock"
else
    fail_test "chips-transitive-and-lock"
fi

if (cd "$TMP/app" && "$ROOT/build/tashc" main.tash -o app >/dev/null 2>&1) && \
   [ "$(cd "$TMP/app" && ./app)" = "hello from chip + helper" ]; then
    pass_test "tashc-require-chip"
else
    fail_test "tashc-require-chip"
fi

OLD_COMMIT=$(awk '/^  greeter:/{f=1;next} f&&/commit:/{print $2;exit}' "$TMP/app/chips.lock")

# Advance the greeter repo and tag v0.2.0; plain install must keep the lock.
cat > "$TMP/greeter/src/greeter.tash" <<'EOF'
require "helper"

module Greeter
  def self.message : String
    "hello v2 + " + Helper.message
  end
end
EOF
(cd "$TMP/greeter" && git add -A && git commit -qm "v2" && git tag v0.2.0)

(cd "$TMP/app" && "$ROOT/build/chips" install >/dev/null 2>&1)
if [ "$(cd "$TMP/app" && "$ROOT/build/tashc" main.tash -o app >/dev/null 2>&1 && ./app)" = "hello from chip + helper" ] && \
   [ "$(awk '/^  greeter:/{f=1;next} f&&/commit:/{print $2;exit}' "$TMP/app/chips.lock")" = "$OLD_COMMIT" ]; then
    pass_test "chips-lock-reproducible"
else
    fail_test "chips-lock-reproducible"
fi

# Changing the requested version and updating should move the lock/commit.
sed -i 's/version: 0.1.0/version: 0.2.0/' "$TMP/app/chips.yml"
if (cd "$TMP/app" && "$ROOT/build/chips" update >"$TMP/update.log" 2>&1) && \
   [ "$(cd "$TMP/app" && "$ROOT/build/tashc" main.tash -o app >/dev/null 2>&1 && ./app)" = "hello v2 + helper" ]; then
    NEW_COMMIT=$(awk '/^  greeter:/{f=1;next} f&&/commit:/{print $2;exit}' "$TMP/app/chips.lock")
    if [ "$NEW_COMMIT" != "$OLD_COMMIT" ]; then
        pass_test "chips-update"
    else
        fail_test "chips-update: commit did not change"
    fi
else
    fail_test "chips-update: $(cat "$TMP/update.log")"
fi

if (cd "$TMP/app" && "$ROOT/build/chips" list | grep -q '^helper '); then
    pass_test "chips-list"
else
    fail_test "chips-list"
fi

mkdir -p "$TMP/initapp"
if (cd "$TMP/initapp" && "$ROOT/build/chips" init >/dev/null 2>&1) && [ -f "$TMP/initapp/chips.yml" ]; then
    pass_test "chips-init"
else
    fail_test "chips-init"
fi

echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
