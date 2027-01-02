#!/usr/bin/env bash
# Test scripts/promote-changelog.sh on a temporary changelog.
#
# Every case works on a file the test writes, so it needs no repo files and
# runs the same inside the unpacked beta tarball.
#
# Exit code 0 when every case passes, 1 when one fails.

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SCRIPT="$ROOT/scripts/promote-changelog.sh"
PASS=0
FAIL=0

if [ ! -f "$SCRIPT" ]; then
  echo "SKIP: scripts/promote-changelog.sh is not here"
  exit 0
fi

pass() { PASS=$((PASS + 1)); echo "PASS $1"; }
fail() { FAIL=$((FAIL + 1)); echo "FAIL $1"; }

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

seed() {
  cat > "$TMP/CHANGELOG.md" <<'EOF'
# Changelog

## Unreleased

- Added: a thing.
EOF
}

run() { SL_CHANGELOG="$TMP/CHANGELOG.md" bash "$SCRIPT" "$@" >"$TMP/out" 2>&1; }

# 1. Promote a tag.
seed
if run v0.1.25-beta; then pass "promote exits 0"; else fail "promote exits 0"; fi
if grep -qx '## v0.1.25-beta' "$TMP/CHANGELOG.md"; then
  pass "the section now carries the tag"
else
  fail "the section now carries the tag"
fi
if grep -qx '## Unreleased' "$TMP/CHANGELOG.md"; then
  pass "a new Unreleased heading is there"
else
  fail "a new Unreleased heading is there"
fi
if [ "$(grep -c '^## ' "$TMP/CHANGELOG.md")" -eq 2 ]; then
  pass "there are still two sections"
else
  fail "there are still two sections"
fi

# 2. The old "Fixed" work stays under the tag.
seed
printf -- '- Fixed: an old thing.\n' >> "$TMP/CHANGELOG.md"
run v0.1.26-beta
if awk '/^## v0.1.26-beta$/{f=1} f && /an old thing/{print "yes"}' "$TMP/CHANGELOG.md" | grep -q yes; then
  pass "old entries stay under the tag"
else
  fail "old entries stay under the tag"
fi

# 3. Unreleased is empty after the promote.
if awk '/^## Unreleased$/{f=1; next} /^## /{f=0} f && /^- /{print "entry"}' "$TMP/CHANGELOG.md" | grep -q entry; then
  fail "the new Unreleased carries no entries"
else
  pass "the new Unreleased carries no entries"
fi

# 4. A repeat tag is refused.
seed
run v0.1.27-beta
if run v0.1.27-beta; then
  fail "a repeat tag exits 1"
else
  [ $? -eq 1 ] && pass "a repeat tag exits 1" || fail "a repeat tag exits 1"
fi

# 5. A second promote makes a second tag, and no duplicate Unreleased.
seed
run v0.1.28-beta
run v0.1.29-beta
if [ "$(grep -c '^## Unreleased$' "$TMP/CHANGELOG.md")" -eq 1 ]; then
  pass "only one Unreleased heading after two promotes"
else
  fail "only one Unreleased heading after two promotes"
fi
if grep -qx '## v0.1.28-beta' "$TMP/CHANGELOG.md" && grep -qx '## v0.1.29-beta' "$TMP/CHANGELOG.md"; then
  pass "both tags are there"
else
  fail "both tags are there"
fi

# 6. A bad tag shape is refused with exit 2 and no edit.
seed
before="$(cat "$TMP/CHANGELOG.md")"
run 0.1.25
rc=$?
if [ "$rc" -eq 2 ]; then pass "a bad tag exits 2"; else fail "a bad tag exits 2 (got $rc)"; fi
if [ "$(cat "$TMP/CHANGELOG.md")" = "$before" ]; then
  pass "a bad tag edits nothing"
else
  fail "a bad tag edits nothing"
fi

# 7. A tag with a space is refused.
seed
run "v0.1.25 beta" >/dev/null 2>&1
if [ "$(cat "$TMP/CHANGELOG.md")" = "$before" ]; then
  pass "a tag with a space edits nothing"
else
  fail "a tag with a space edits nothing"
fi

# 8. No tag is refused with exit 2.
seed
run
rc=$?
if [ "$rc" -eq 2 ]; then pass "no tag exits 2"; else fail "no tag exits 2 (got $rc)"; fi

# 9. An unknown option is refused with exit 2.
seed
run --bogus
rc=$?
if [ "$rc" -eq 2 ]; then pass "an unknown option exits 2"; else fail "an unknown option exits 2 (got $rc)"; fi

# 10. --help exits 0 and names the usage.
seed
if run --help; then pass "--help exits 0"; else fail "--help exits 0"; fi
if grep -q 'promote-changelog.sh' "$TMP/out"; then
  pass "--help prints the usage"
else
  fail "--help prints the usage"
fi

# 11. A changelog with no Unreleased heading exits 1 and is unchanged.
printf '# Changelog\n\n## v0.1.0-beta\n\n- Old.\n' > "$TMP/CHANGELOG.md"
before="$(cat "$TMP/CHANGELOG.md")"
run v0.1.30-beta
rc=$?
if [ "$rc" -eq 1 ]; then pass "no Unreleased exits 1"; else fail "no Unreleased exits 1 (got $rc)"; fi
if [ "$(cat "$TMP/CHANGELOG.md")" = "$before" ]; then
  pass "no Unreleased edits nothing"
else
  fail "no Unreleased edits nothing"
fi

# 12. A missing changelog exits 1.
if SL_CHANGELOG="$TMP/nope.md" bash "$SCRIPT" v0.1.31-beta >/dev/null 2>&1; then
  fail "a missing changelog exits 1"
else
  pass "a missing changelog exits 1"
fi

# 13. --dry-run reports and edits nothing.
seed
before="$(cat "$TMP/CHANGELOG.md")"
if run v0.1.32-beta --dry-run; then pass "--dry-run exits 0"; else fail "--dry-run exits 0"; fi
if [ "$(cat "$TMP/CHANGELOG.md")" = "$before" ]; then
  pass "--dry-run edits nothing"
else
  fail "--dry-run edits nothing"
fi
if grep -q 'dry run' "$TMP/out"; then pass "--dry-run says so"; else fail "--dry-run says so"; fi

echo
if [ "$FAIL" -eq 0 ]; then
  echo "promote-changelog: $PASS passed, 0 failed"
  exit 0
fi
echo "promote-changelog: $PASS passed, $FAIL failed"
exit 1
