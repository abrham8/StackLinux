#!/usr/bin/env bash
# Test scripts/verify-beta.sh without QEMU: only the argument handling and the
# dry-run plan, which is the part that can break without a machine to run on.
# It asserts
#   - --dry-run prints the plan and exits 0, and starts nothing,
#   - its plan uses the options you give it,
#   - a bad value for port, wait, backend, cpus, mem or bench exits 2,
#   - an unknown option exits 2 and --help exits 0.
# Usage: bash scripts/test-verify-beta.sh [repo-root]
set -uo pipefail

ROOT="$(cd "${1:-$(dirname "$0")/..}" && pwd)"
VERIFY="$ROOT/scripts/verify-beta.sh"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

fails=0
pass() { printf 'PASS: %s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*"; fails=$((fails + 1)); }

if [ ! -f "$VERIFY" ]; then
  echo "SKIP: no scripts/verify-beta.sh here"
  exit 0
fi

# ------------------------------------------------------------- default plan
bash "$VERIFY" --dry-run >"$TMP/plan.txt" 2>&1
code=$?
if [ "$code" = 0 ] && grep -q '^info: root: ' "$TMP/plan.txt" \
   && grep -q 'instance: beta (create it with backend qemu, 4 vCPU, 4096 MB' "$TMP/plan.txt" \
   && grep -q 'own window: com.android.settings (Settings - StackLinux)' "$TMP/plan.txt"; then
  pass "verify-beta --dry-run prints the default plan"
else
  bad "verify-beta --dry-run default plan is wrong (exit $code)"
fi

# A dry run must print the plan only, never start the checks.
if grep -q 'PASS: ' "$TMP/plan.txt"; then
  bad "verify-beta --dry-run ran checks instead of printing the plan"
else
  pass "verify-beta --dry-run does not run the checks"
fi

# ------------------------------------------------------------- given options
bash "$VERIFY" --dry-run --apk /tmp/game.apk --package com.roblox.client \
  --label Roblox --instance alpha --port 19500 --backend waydroid \
  --cpus 8 --mem 8192 --bench 20 --wait 30 >"$TMP/plan2.txt" 2>&1
code=$?
if [ "$code" = 0 ] && grep -q 'daemon: http://127.0.0.1:19500' "$TMP/plan2.txt" \
   && grep -q 'instance: alpha (create it with backend waydroid, 8 vCPU, 8192 MB' "$TMP/plan2.txt" \
   && grep -q 'benchmark: 3 s warm-up, then 20 s' "$TMP/plan2.txt" \
   && grep -q 'install: /tmp/game.apk' "$TMP/plan2.txt" \
   && grep -q 'own window: com.roblox.client (Roblox - StackLinux)' "$TMP/plan2.txt" \
   && grep -q 'wait up to 30 min' "$TMP/plan2.txt"; then
  pass "verify-beta --dry-run follows the options"
else
  bad "verify-beta --dry-run ignored an option (exit $code)"
fi

# ------------------------------------------------------------- bad values
expect_exit_2() {
  local label="$1"; shift
  bash "$VERIFY" "$@" >/dev/null 2>&1
  local code=$?
  if [ "$code" = 2 ]; then
    pass "verify-beta refuses $label (exit 2)"
  else
    bad "verify-beta accepted $label (exit $code)"
  fi
}
expect_exit_2 "port 0" --dry-run --port 0
expect_exit_2 "port 70000" --dry-run --port 70000
expect_exit_2 "port text" --dry-run --port abc
expect_exit_2 "wait 0" --dry-run --wait 0
expect_exit_2 "backend docker" --dry-run --backend docker
expect_exit_2 "cpus 0" --dry-run --cpus 0
expect_exit_2 "mem 256" --dry-run --mem 256
expect_exit_2 "bench 1" --dry-run --bench 1
expect_exit_2 "a missing option value" --dry-run --apk
expect_exit_2 "an unknown option" --dry-run --no-such-option

# ------------------------------------------------------------- help
bash "$VERIFY" --help >"$TMP/help.txt" 2>&1
code=$?
if [ "$code" = 0 ] && grep -q '^Usage: bash scripts/verify-beta.sh' "$TMP/help.txt"; then
  pass "verify-beta --help prints the usage and exits 0"
else
  bad "verify-beta --help failed (exit $code)"
fi

if [ "$fails" -gt 0 ]; then
  echo "test-verify-beta: $fails case(s) failed"
  exit 1
fi
echo "test-verify-beta: all cases pass"
