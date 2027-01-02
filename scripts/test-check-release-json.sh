#!/usr/bin/env bash
# Test scripts/check-release.sh --json: the release check must also be
# readable by a script, not only by people.
# It asserts
#   - --json --dry-run prints one JSON object with the named keys,
#   - counts.pass matches the number of PASS check lines,
#   - the exit code is 0 when nothing failed, 1 when a check failed,
#   - the old human report is unchanged (PASS lines and the summary line),
#   - an unknown option still exits 2.
# It needs README.md and CHANGELOG.md. It prints SKIP and exits 0 without
# them, because the build check runs the self tests inside the beta tarball.
# Usage: bash scripts/test-check-release-json.sh [repo-root]
set -uo pipefail

ROOT="$(cd "${1:-$(dirname "$0")/..}" && pwd)"
CHECK="$ROOT/scripts/check-release.sh"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

fails=0
pass() { printf 'PASS: %s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*"; fails=$((fails + 1)); }

if [ ! -f "$CHECK" ]; then
  echo "SKIP: no scripts/check-release.sh here"
  exit 0
fi
if [ ! -f "$ROOT/README.md" ] || [ ! -f "$ROOT/CHANGELOG.md" ]; then
  echo "SKIP: no README.md or CHANGELOG.md here"
  exit 0
fi

# ------------------------------------------------------------ JSON, all pass
bash "$CHECK" --json --dry-run >"$TMP/report.json" 2>"$TMP/report.err"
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
for key in ("dry_run", "tag", "checks", "counts", "verdict"):
    if key not in doc:
        problems.append(f"missing key {key!r}")
if problems:
    for p in problems:
        print("FAIL:", p)
    raise SystemExit(1)

if doc["dry_run"] is not True:
    problems.append("dry_run is not true in a dry run")
checks = doc["checks"]
if not checks:
    problems.append("checks is empty")
for c in checks:
    if c.get("status") not in ("PASS", "FAIL"):
        problems.append(f"bad status {c.get('status')!r}")
    if not isinstance(c.get("text"), str) or not c["text"]:
        problems.append("a check has no text")
npass = sum(1 for c in checks if c["status"] == "PASS")
nfail = sum(1 for c in checks if c["status"] == "FAIL")
counts = doc["counts"]
if counts.get("pass") != npass or counts.get("fail") != nfail:
    problems.append(f"counts {counts} do not match the lines: {npass} pass, {nfail} fail")
if code != (0 if nfail == 0 else 1):
    problems.append(f"exit code is {code}, expected {0 if nfail == 0 else 1}")
if not doc["verdict"]:
    problems.append("verdict is empty")

for p in problems:
    print("FAIL:", p)
if problems:
    raise SystemExit(1)
print(f"json report: {npass} pass, {nfail} fail, tag {doc['tag']}")
PY
then
  pass "check-release --json report"
else
  bad "check-release --json report"
fi

# ------------------------------------------------------------ human report
bash "$CHECK" --dry-run >"$TMP/human.txt" 2>&1
if grep -q '^PASS: ' "$TMP/human.txt" && grep -q '^check-release dry run: ' "$TMP/human.txt"; then
  pass "check-release human report is unchanged"
else
  bad "check-release human report changed"
fi

# ------------------------------------------------------------ one failure
# A copy with no CHANGELOG.md must fail one check, say so in the JSON, and
# exit 1.
mkdir -p "$TMP/broken/scripts"
cp "$CHECK" "$TMP/broken/scripts/check-release.sh"
cp "$ROOT/README.md" "$TMP/broken/README.md"
bash "$TMP/broken/scripts/check-release.sh" --json --dry-run >"$TMP/broken.json" 2>/dev/null
code=$?
if [ "$code" = 1 ] && python3 - "$TMP/broken.json" <<'PY'
import json, sys

try:
    doc = json.load(open(sys.argv[1], encoding="utf-8"))
except Exception as exc:
    print(f"FAIL: broken copy did not print JSON: {exc}")
    raise SystemExit(1)
if doc["counts"]["fail"] < 1:
    print("FAIL: broken copy reports no failed check")
    raise SystemExit(1)
if "fail" not in doc["verdict"]:
    print(f"FAIL: verdict does not name the failure: {doc['verdict']!r}")
    raise SystemExit(1)
print(f"broken copy: {doc['counts']}, verdict {doc['verdict']!r}")
PY
then
  pass "check-release --json reports a failure and exits 1"
else
  bad "check-release --json did not report the missing CHANGELOG"
fi

# ------------------------------------------------------------ bad option
bash "$CHECK" --no-such-option >/dev/null 2>&1
code=$?
if [ "$code" = 2 ]; then
  pass "check-release refuses an unknown option (exit 2)"
else
  bad "check-release unknown option exited $code, expected 2"
fi

if [ "$fails" -gt 0 ]; then
  echo "test-check-release-json: $fails case(s) failed"
  exit 1
fi
echo "test-check-release-json: all cases pass"
