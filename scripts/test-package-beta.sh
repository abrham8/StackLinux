#!/bin/bash
# test-package-beta.sh - check the beta tarball really works after you unpack it.
#
# This catches the class of bug where the package builds but a script inside it
# fails on a clean machine (missing sources, missing file, wrong path).
#
# Usage:
#   bash scripts/test-package-beta.sh            # pack, unpack, run the self test
#   bash scripts/test-package-beta.sh --dry-run  # only print the plan, change nothing
#
# It packs with scripts/package-beta.sh --no-build, so build the three binaries
# first: make -C daemon, the viewer g++ line, and make -C launcher.
# Needs g++ and the X11 headers, because the self test compiles test programs.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DRY=0

for arg in "$@"; do
  case "$arg" in
    --dry-run) DRY=1 ;;
    -h|--help) sed -n '2,14p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $arg" >&2; exit 2 ;;
  esac
done

say() { printf '[package-test] %s\n' "$*"; }
fail() { printf '[package-test] FAIL: %s\n' "$*" >&2; exit 1; }

[ -f "$ROOT/scripts/package-beta.sh" ] || fail "scripts/package-beta.sh is missing"
[ -f "$ROOT/scripts/smoke-test.sh" ] || fail "scripts/smoke-test.sh is missing"

if [ "$DRY" -eq 1 ]; then
  say "dry run: no file is built or changed"
  say "would pack: bash scripts/package-beta.sh --no-build"
  say "would unpack the tarball into a temp folder"
  say "would check: bin/stacklinuxd, scripts/smoke-test.sh, scripts/qmp-screendump.py, daemon source, RUN-ME.md, CHANGELOG.md"
  say "would run: bash scripts/smoke-test.sh inside the unpacked package"
  say "PASS: plan is complete"
  exit 0
fi

command -v g++ >/dev/null 2>&1 || fail "g++ not found. The self test needs a C++ compiler."
[ -f /usr/include/X11/Xlib.h ] || fail "X11 headers not found. Install libx11-dev first."
for b in stacklinuxd stacklinux-viewer stacklinux-launcher; do
  [ -x "$ROOT/build/$b" ] || fail "build/$b is missing. Build the binaries first."
done

TMP="$(mktemp -d)"
cleanup() { rm -rf "$TMP"; }
trap cleanup EXIT

say "pack the beta"
bash "$ROOT/scripts/package-beta.sh" --no-build > "$TMP/package.log" 2>&1 \
  || { cat "$TMP/package.log"; fail "package-beta.sh failed"; }
tail -1 "$TMP/package.log"

TARBALL="$(ls -t "$ROOT"/dist/stacklinux-beta-*.tar.gz 2>/dev/null | head -1 || true)"
[ -n "$TARBALL" ] && [ -f "$TARBALL" ] || fail "no tarball in dist/"
say "tarball: $(basename "$TARBALL") ($(du -h "$TARBALL" | cut -f1))"

say "unpack it"
tar -xzf "$TARBALL" -C "$TMP" || fail "could not unpack the tarball"
PKG="$TMP/stacklinux-beta"
[ -d "$PKG" ] || fail "the tarball has no stacklinux-beta folder"

for path in bin/stacklinuxd scripts/smoke-test.sh scripts/qmp-screendump.py daemon/Makefile viewer/stacklinux-viewer.cpp RUN-ME.md CHANGELOG.md; do
  [ -e "$PKG/$path" ] || fail "the package is missing $path"
done
say "package holds the binaries, the scripts, the sources, RUN-ME.md and CHANGELOG.md"

say "run the self test inside the package"
( cd "$PKG" && bash scripts/smoke-test.sh ) > "$TMP/smoke.log" 2>&1 \
  || { tail -40 "$TMP/smoke.log"; fail "the self test failed inside the unpacked package"; }
tail -3 "$TMP/smoke.log"
grep -q "FAIL" "$TMP/smoke.log" && { grep "FAIL" "$TMP/smoke.log" | head -5; fail "the self test printed FAIL lines"; }

say "PASS: the tarball works after unpacking"
exit 0
