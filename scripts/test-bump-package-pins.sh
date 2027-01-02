#!/bin/bash
# test-bump-package-pins.sh - check scripts/bump-package-pins.sh on a copy.
#
# The real script reads a release and then runs the Flatpak and Snap checks.
# This test works on a temporary copy of the two recipes, with stub checks, so
# it needs no network and no build tools. It checks the edits themselves.
#
# Usage: bash scripts/test-bump-package-pins.sh [--dry-run]
#   --dry-run  list the cases and stop
#
# Exits 1 when a case fails.

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUMP="$ROOT/scripts/bump-package-pins.sh"
MANIFEST="$ROOT/packaging/flatpak/io.github.abrham8.StackLinux.yml"
SNAP="$ROOT/snap/snapcraft.yaml"
FAILED=0

pass() { printf 'PASS: %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; FAILED=1; }
skip() { printf 'SKIP: %s\n' "$*"; }

if [ "${1:-}" = "--dry-run" ]; then
  echo "cases:"
  echo "  manifest and snap get the new url, sha256, version and comment"
  echo "  a second run says 'already up to date'"
  echo "  --dry-run changes no file"
  echo "  a tag without '-beta' exits 2"
  echo "  a missing --asset file exits 1"
  echo "  a recipe with no url line exits 1"
  exit 0
fi

# The beta tarball carries the scripts but not the packaging recipes, so this
# test skips there (its self test runs the same scripts inside the package).
for f in "$BUMP" "$MANIFEST" "$SNAP"; do
  if [ ! -f "$f" ]; then
    skip "no ${f#$ROOT/} here, the pin script test needs the repo"
    exit 0
  fi
done

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

cp -R "$ROOT/scripts" "$TMP/scripts"
cp -R "$ROOT/packaging" "$TMP/packaging"
cp -R "$ROOT/snap" "$TMP/snap"

# Stub the two recipe checks: this test is about the edit, not about them.
for t in test-flatpak.sh test-snap.sh; do
  printf '#!/bin/bash\necho "STUB: %s"\nexit 0\n' "$t" > "$TMP/scripts/$t"
done

FAKE_DEB="$TMP/StackLinux-v9.9.9-beta-amd64.deb"
printf 'not a real package\n' > "$FAKE_DEB"
FAKE_SHA="$(sha256sum "$FAKE_DEB" | awk '{print $1}')"
URL="https://github.com/abrham8/StackLinux/releases/download/v9.9.9-beta/StackLinux-v9.9.9-beta-amd64.deb"

want_in() { # file, pattern, label
  if grep -Eq -- "$2" "$1"; then pass "$3"; else fail "$3"; fi
}

# Case 1: dry run leaves both files as they are.
cp "$TMP/packaging/flatpak/io.github.abrham8.StackLinux.yml" "$TMP/manifest.before"
cp "$TMP/snap/snapcraft.yaml" "$TMP/snap.before"
if out="$(bash "$TMP/scripts/bump-package-pins.sh" v9.9.9-beta --asset "$FAKE_DEB" --dry-run 2>&1)"; then
  pass "dry run exits 0"
else
  fail "dry run exited non-zero: $out"
fi
if printf '%s' "$out" | grep -q "bump-package-pins dry run: no file changed"; then
  pass "dry run says no file changed"
else
  fail "dry run message missing"
fi
if cmp -s "$TMP/packaging/flatpak/io.github.abrham8.StackLinux.yml" "$TMP/manifest.before" &&
   cmp -s "$TMP/snap/snapcraft.yaml" "$TMP/snap.before"; then
  pass "dry run wrote nothing"
else
  fail "dry run changed a file"
fi

# Case 2: the real edit.
CONF="$TMP/packaging/flatpak/io.github.abrham8.StackLinux.yml"
RECIPE="$TMP/snap/snapcraft.yaml"
if out="$(bash "$TMP/scripts/bump-package-pins.sh" v9.9.9-beta --asset "$FAKE_DEB" 2>&1)"; then
  pass "edit run exits 0 with passing stub checks"
else
  fail "edit run exited non-zero: $out"
fi
want_in "$CONF" "^        url: ${URL//./\\.}\$" "manifest url is the new .deb"
want_in "$CONF" "^        sha256: $FAKE_SHA\$" "manifest sha256 is the file's hash"
want_in "$CONF" "released v9\.9\.9-beta \.deb" "manifest header comment names the tag"
want_in "$RECIPE" "^version: '9\.9\.9-beta'\$" "snap version is 9.9.9-beta"
want_in "$RECIPE" "^    source: ${URL//./\\.}\$" "snap source is the new .deb"
want_in "$RECIPE" "^    source-checksum: sha256/$FAKE_SHA\$" "snap checksum is sha256/<hash>"
want_in "$RECIPE" "released v9\.9\.9-beta \.deb" "snap comment names the tag"
if printf '%s' "$out" | grep -q "PASS: test-flatpak.sh" &&
   printf '%s' "$out" | grep -q "PASS: test-snap.sh"; then
  pass "both recipe checks ran"
else
  fail "the recipe checks did not run"
fi

# Case 3: the same tag again changes nothing.
if out="$(bash "$TMP/scripts/bump-package-pins.sh" v9.9.9-beta --asset "$FAKE_DEB" 2>&1)"; then
  if printf '%s' "$out" | grep -q "already up to date, nothing to change"; then
    pass "second run is a no-op"
  else
    fail "second run was not a no-op"
  fi
else
  fail "second run exited non-zero"
fi

# Case 4: a bad tag is refused before anything is written.
if bash "$TMP/scripts/bump-package-pins.sh" 9.9.9 --asset "$FAKE_DEB" >/dev/null 2>&1; then
  fail "a tag without -beta was accepted"
else
  rc=$?
  if [ "$rc" -eq 2 ]; then pass "a tag without -beta exits 2"; else fail "wrong exit code for a bad tag: $rc"; fi
fi

# Case 5: a missing asset file is refused.
if bash "$TMP/scripts/bump-package-pins.sh" v9.9.9-beta --asset "$TMP/nope.deb" >/dev/null 2>&1; then
  fail "a missing asset file was accepted"
else
  rc=$?
  if [ "$rc" -eq 1 ]; then pass "a missing asset file exits 1"; else fail "wrong exit code for a missing asset: $rc"; fi
fi

# Case 6: a recipe that lost its url line is reported, not half-written.
BROKEN="$TMP/broken"
mkdir -p "$BROKEN/scripts" "$BROKEN/packaging/flatpak" "$BROKEN/snap"
cp "$TMP/scripts/bump-package-pins.sh" "$BROKEN/scripts/"
cp "$TMP/packaging/flatpak/io.github.abrham8.StackLinux.yml" "$BROKEN/packaging/flatpak/"
cp "$TMP/scripts/test-flatpak.sh" "$TMP/scripts/test-snap.sh" "$BROKEN/scripts/"
sed -i 's/\.deb$//' "$BROKEN/packaging/flatpak/io.github.abrham8.StackLinux.yml"
if bash "$BROKEN/scripts/bump-package-pins.sh" v9.9.9-beta --asset "$FAKE_DEB" >/dev/null 2>&1; then
  fail "a manifest without a .deb url was accepted"
else
  pass "a manifest without a .deb url is refused"
fi

echo
if [ "$FAILED" -eq 0 ]; then
  echo "test-bump-package-pins: all cases pass"
else
  echo "test-bump-package-pins: a case failed" >&2
  exit 1
fi
