#!/usr/bin/env bash
# Test scripts/check-host.sh without a fixed machine: the point is that its
# report can be read by a script. It runs the real check three ways and asserts
#   - --json prints one JSON object with the named keys,
#   - the counts match the check lines it printed,
#   - the exit code is 1 exactly when a FAIL line is present,
#   - --quiet hides the OK lines but keeps the verdict,
#   - an unknown option exits 2.
# It passes on any Linux host, fast or slow, ready or not.
# Usage: bash scripts/test-check-host.sh [repo-root]
set -uo pipefail

ROOT="$(cd "${1:-$(dirname "$0")/..}" && pwd)"
CHECK="$ROOT/scripts/check-host.sh"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

fails=0
pass() { printf 'PASS: %s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*"; fails=$((fails + 1)); }

if [ ! -f "$CHECK" ]; then
  echo "SKIP: no scripts/check-host.sh here"
  exit 0
fi

# ---------------------------------------------------------------- JSON mode
bash "$CHECK" --json >"$TMP/report.json" 2>"$TMP/report.err"
code=$?
if python3 - "$TMP/report.json" "$code" <<'PY'
import json, sys

path, code = sys.argv[1], int(sys.argv[2])
try:
    doc = json.load(open(path, encoding="utf-8"))
except Exception as exc:
    print(f"FAIL: --json did not print one JSON object: {exc}")
    raise SystemExit(1)

problems = []
for key in ("machine", "checks", "counts", "verdict"):
    if key not in doc:
        problems.append(f"missing key {key!r}")
if problems:
    for p in problems:
        print("FAIL:", p)
    raise SystemExit(1)

machine = doc["machine"]
for key in ("kernel", "distro", "memory_mb", "cpu"):
    if key not in machine:
        problems.append(f"machine is missing {key!r}")
counts = doc["counts"]
for key in ("ok", "warn", "fail", "fast", "fast_need"):
    if not isinstance(counts.get(key), int):
        problems.append(f"counts.{key} is not a number")

checks = doc["checks"]
if not checks:
    problems.append("checks is empty")
levels = [c.get("level") for c in checks]
for level in levels:
    if level not in ("OK", "WARN", "FAIL"):
        problems.append(f"bad level {level!r}")
for c in checks:
    if not isinstance(c.get("text"), str) or not c["text"]:
        problems.append("a check has no text")
    if not isinstance(c.get("detail"), list):
        problems.append(f"check {c.get('text')!r} has no detail list")

seen = {name: levels.count(name.upper()) for name in ("ok", "warn", "fail")}
for name, got in seen.items():
    if counts.get(name) != got:
        problems.append(f"counts.{name} is {counts.get(name)}, lines say {got}")

want_code = 1 if seen["fail"] else 0
if code != want_code:
    problems.append(f"exit code is {code}, expected {want_code}")

if not doc["verdict"]:
    problems.append("verdict is empty")

for p in problems:
    print("FAIL:", p)
if problems:
    raise SystemExit(1)
print(f"json report: {len(checks)} checks, {seen['ok']} OK, {seen['warn']} WARN, {seen['fail']} FAIL")
PY
then
  pass "check-host --json report"
else
  bad "check-host --json report"
fi

# ---------------------------------------------------------------- quiet mode
bash "$CHECK" --quiet >"$TMP/quiet.txt" 2>&1
if grep -q '^\[  OK\]' "$TMP/quiet.txt"; then
  bad "check-host --quiet printed an OK line"
else
  pass "check-host --quiet hides OK lines"
fi
if grep -q 'Fix the \|cannot start yet\|QEMU mode is ready' "$TMP/quiet.txt"; then
  pass "check-host --quiet keeps the verdict"
else
  bad "check-host --quiet lost the verdict"
fi

# ---------------------------------------------------------------- human mode
bash "$CHECK" >"$TMP/human.txt" 2>&1
if grep -q '^StackLinux host check$' "$TMP/human.txt" && grep -q '^Verdict$' "$TMP/human.txt"; then
  pass "check-host human report"
else
  bad "check-host human report"
fi

# ---------------------------------------------------------------- bad option
bash "$CHECK" --no-such-option >/dev/null 2>&1
code=$?
if [ "$code" = 2 ]; then
  pass "check-host refuses an unknown option (exit 2)"
else
  bad "check-host unknown option exited $code, expected 2"
fi

if [ "$fails" -gt 0 ]; then
  echo "test-check-host: $fails case(s) failed"
  exit 1
fi
echo "test-check-host: all cases pass"
