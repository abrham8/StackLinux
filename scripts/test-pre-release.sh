#!/usr/bin/env bash
# Test scripts/pre-release.sh with small stub steps.
#
# Each stub writes one line to a log and exits with a code the test picks, so
# the test shows the order of the steps, that it stops at the first failure,
# the skip options and the dry run. It needs no repo files, so it runs the same
# inside the unpacked beta tarball.
#
# Exit code 0 when every case passes, 1 when one fails.

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SCRIPT="$ROOT/scripts/pre-release.sh"
PASS=0
FAIL=0

if [ ! -f "$SCRIPT" ]; then
  echo "SKIP: scripts/pre-release.sh is not here"
  exit 0
fi

pass() { PASS=$((PASS + 1)); echo "PASS $1"; }
fail() { FAIL=$((FAIL + 1)); echo "FAIL $1"; }

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

# A stub step: logs its name, exits with the code in its env variable.
write_stub() {
  local path="$1"
  local name="$2"
  cat > "$path" <<EOF
#!/bin/bash
echo "$name" >> "\$STEP_LOG"
exit "\${${name}_CODE:-0}"
EOF
  chmod +x "$path"
}
write_stub "$TMP/make-stub" "MAKE"
write_stub "$TMP/smoke-stub" "SMOKE"
write_stub "$TMP/release-stub" "RELEASE"

run() {
  STEP_LOG="$TMP/log" \
  SL_MAKE="$TMP/make-stub" \
  SL_SMOKE_TEST="$TMP/smoke-stub" \
  SL_CHECK_RELEASE="$TMP/release-stub" \
  MAKE_CODE="${MAKE_CODE:-0}" SMOKE_CODE="${SMOKE_CODE:-0}" RELEASE_CODE="${RELEASE_CODE:-0}" \
  bash "$SCRIPT" "$@" >"$TMP/out" 2>&1
  return $?
}

# 1. Every step passes, in order.
: > "$TMP/log"
run
code=$?
if [ "$code" -eq 0 ] && [ "$(cat "$TMP/log")" = "$(printf 'MAKE\nSMOKE\nRELEASE')" ]; then
  pass "runs build, smoke test and release check in order"
else
  fail "runs build, smoke test and release check in order (exit $code, log: $(tr '\n' ' ' < "$TMP/log"))"
fi
grep -q "all 3 steps passed" "$TMP/out" && pass "says every step passed" || fail "says every step passed"

# 2. A failed build stops before the smoke test.
: > "$TMP/log"
MAKE_CODE=3 run
code=$?
if [ "$code" -eq 3 ] && [ "$(cat "$TMP/log")" = "MAKE" ]; then
  pass "a failed build stops the run and keeps its exit code"
else
  fail "a failed build stops the run and keeps its exit code (exit $code, log: $(tr '\n' ' ' < "$TMP/log"))"
fi
grep -q "daemon build step failed" "$TMP/out" && pass "names the failed step" || fail "names the failed step"

# 3. A failed smoke test stops before the release check.
: > "$TMP/log"
SMOKE_CODE=4 run
code=$?
if [ "$code" -eq 4 ] && [ "$(cat "$TMP/log")" = "$(printf 'MAKE\nSMOKE')" ]; then
  pass "a failed smoke test stops before the release check"
else
  fail "a failed smoke test stops before the release check (exit $code, log: $(tr '\n' ' ' < "$TMP/log"))"
fi

# 4. A failed release check is reported.
: > "$TMP/log"
RELEASE_CODE=5 run
code=$?
if [ "$code" -eq 5 ] && [ "$(cat "$TMP/log")" = "$(printf 'MAKE\nSMOKE\nRELEASE')" ]; then
  pass "a failed release check is reported"
else
  fail "a failed release check is reported (exit $code)"
fi

# 5. --skip-build runs only smoke test and release check.
: > "$TMP/log"
run --skip-build
code=$?
if [ "$code" -eq 0 ] && [ "$(cat "$TMP/log")" = "$(printf 'SMOKE\nRELEASE')" ]; then
  pass "--skip-build skips the build"
else
  fail "--skip-build skips the build (exit $code, log: $(tr '\n' ' ' < "$TMP/log"))"
fi

# 6. --skip-smoke runs only build and release check.
: > "$TMP/log"
run --skip-smoke
code=$?
if [ "$code" -eq 0 ] && [ "$(cat "$TMP/log")" = "$(printf 'MAKE\nRELEASE')" ]; then
  pass "--skip-smoke skips the smoke test"
else
  fail "--skip-smoke skips the smoke test (exit $code, log: $(tr '\n' ' ' < "$TMP/log"))"
fi

# 7. --skip-release runs only build and smoke test.
: > "$TMP/log"
run --skip-release
code=$?
if [ "$code" -eq 0 ] && [ "$(cat "$TMP/log")" = "$(printf 'MAKE\nSMOKE')" ]; then
  pass "--skip-release skips the release check"
else
  fail "--skip-release skips the release check (exit $code, log: $(tr '\n' ' ' < "$TMP/log"))"
fi

# 8. Skipping every step is bad input.
: > "$TMP/log"
run --skip-build --skip-smoke --skip-release
code=$?
if [ "$code" -eq 2 ] && [ ! -s "$TMP/log" ]; then
  pass "skipping every step is refused with exit 2"
else
  fail "skipping every step is refused with exit 2 (exit $code)"
fi

# 9. --dry-run lists the steps and runs none.
: > "$TMP/log"
run --dry-run
code=$?
if [ "$code" -eq 0 ] && [ ! -s "$TMP/log" ] && grep -q "make-stub -C" "$TMP/out" &&
   grep -q "smoke-stub" "$TMP/out" && grep -q "release-stub" "$TMP/out"; then
  pass "--dry-run lists the three steps and runs none"
else
  fail "--dry-run lists the three steps and runs none (exit $code)"
fi

# 10. --dry-run with a skip lists the two steps that stay.
: > "$TMP/log"
run --dry-run --skip-build
code=$?
if [ "$code" -eq 0 ] && ! grep -q "make-stub" "$TMP/out" && grep -q "smoke-stub" "$TMP/out"; then
  pass "--dry-run --skip-build leaves out the build"
else
  fail "--dry-run --skip-build leaves out the build (exit $code)"
fi

# 11. An unknown option is bad input.
run --bogus
code=$?
if [ "$code" -eq 2 ]; then
  pass "an unknown option exits 2"
else
  fail "an unknown option exits 2 (exit $code)"
fi

# 12. --help exits 0 and shows the usage.
run --help
code=$?
if [ "$code" -eq 0 ] && grep -q "pre-release.sh --dry-run" "$TMP/out"; then
  pass "--help exits 0 and shows the usage"
else
  fail "--help exits 0 and shows the usage (exit $code)"
fi

# 13. A missing step file is reported before anything runs.
: > "$TMP/log"
STEP_LOG="$TMP/log" SL_MAKE="$TMP/make-stub" SL_SMOKE_TEST="$TMP/nosuch.sh" \
  SL_CHECK_RELEASE="$TMP/release-stub" bash "$SCRIPT" >"$TMP/out" 2>&1
code=$?
if [ "$code" -eq 1 ] && grep -q "nosuch.sh is not here" "$TMP/out" && [ ! -s "$TMP/log" ]; then
  pass "a missing smoke test file is reported before anything runs"
else
  fail "a missing smoke test file is reported before anything runs (exit $code)"
fi

# 14. A missing make program is reported before anything runs.
: > "$TMP/log"
STEP_LOG="$TMP/log" SL_MAKE="$TMP/no-such-make" SL_SMOKE_TEST="$TMP/smoke-stub" \
  SL_CHECK_RELEASE="$TMP/release-stub" bash "$SCRIPT" >"$TMP/out" 2>&1
code=$?
if [ "$code" -eq 1 ] && grep -q "no-such-make is not installed" "$TMP/out" && [ ! -s "$TMP/log" ]; then
  pass "a missing make program is reported before anything runs"
else
  fail "a missing make program is reported before anything runs (exit $code)"
fi

echo "$PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
