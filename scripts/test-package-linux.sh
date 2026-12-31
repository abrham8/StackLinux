#!/bin/bash
# test-package-linux.sh - check the Linux package scripts.
#
# With --dry-run it only calls each script with --dry-run and checks the plan.
# That is the test CI runs: it needs no build and no extra tools.
#
# Usage:
#   bash scripts/test-package-linux.sh            # build a .deb from a staged tree and check it
#   bash scripts/test-package-linux.sh --dry-run  # only print the plan, change nothing
#
# The full run needs the three binaries in build/ and dpkg-deb. It stages the
# tree with package-appimage.sh --keep --no-build, so the AppImage tool must
# be in .cache/.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DRY=0

for arg in "$@"; do
  case "$arg" in
    --dry-run) DRY=1 ;;
    -h|--help) sed -n '2,13p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $arg" >&2; exit 2 ;;
  esac
done

say() { printf '[linux-package-test] %s\n' "$*"; }
fail() { printf '[linux-package-test] FAIL: %s\n' "$*" >&2; exit 1; }

for f in package-linux-common.sh package-deb.sh package-rpm.sh package-arch.sh; do
  [ -f "$ROOT/scripts/$f" ] || fail "scripts/$f is missing"
done

if [ "$DRY" -eq 1 ]; then
  say "dry run: no file is built or changed"
  for s in package-deb.sh package-rpm.sh package-arch.sh; do
    out="$(bash "$ROOT/scripts/$s" --dry-run 2>&1)" || { printf '%s\n' "$out"; fail "$s --dry-run failed"; }
    [[ "$out" == *"PASS: plan is complete"* ]] || fail "$s --dry-run did not print the PASS line"
    say "$s --dry-run: OK"
  done
  say "would build a .deb and check its layout when run without --dry-run"
  say "PASS: plan is complete"
  exit 0
fi

command -v dpkg-deb >/dev/null 2>&1 || fail "dpkg-deb not found"
for b in stacklinuxd stacklinux-viewer stacklinux-launcher; do
  [ -x "$ROOT/build/$b" ] || fail "build/$b is missing. Build the binaries first."
done

TMP="$(mktemp -d)"
cleanup() { rm -rf "$TMP"; }
trap cleanup EXIT

VERSION="$(sed -n 's/^## v\([^ ]*\).*/v\1/p' "$ROOT/CHANGELOG.md" | head -1)"
[ -n "$VERSION" ] || fail "could not read the version from CHANGELOG.md"

say "build the .deb from a staged tree"
bash "$ROOT/scripts/package-deb.sh" --no-build --version "$VERSION" > "$TMP/deb.log" 2>&1 \
  || { cat "$TMP/deb.log"; fail "package-deb.sh failed"; }
tail -2 "$TMP/deb.log"

DEB="$ROOT/dist/StackLinux-$VERSION-amd64.deb"
[ -f "$DEB" ] || fail "no .deb in dist/"
say "deb: $(basename "$DEB") ($(du -h "$DEB" | cut -f1))"

say "unpack and check the layout"
dpkg-deb -x "$DEB" "$TMP/root" || fail "could not unpack the .deb"
for path in opt/stacklinux/bin/stacklinuxd usr/bin/stacklinux usr/share/applications/stacklinux.desktop usr/share/icons/hicolor/256x256/apps/stacklinux.png; do
  [ -e "$TMP/root/$path" ] || fail "the .deb is missing $path"
done
[ -x "$TMP/root/usr/bin/stacklinux" ] || fail "the launcher is not executable"
[ ! -e "$TMP/root/opt/stacklinux/data/system/sysdisk.img" ] || fail "the .deb holds the Android image"
dpkg-deb -f "$DEB" Depends | grep -q "libc6" || fail "Depends has no libc6"
if dpkg-deb -f "$DEB" Depends | grep -qE '(^|, )(libx11-6|qemu-system-x86)'; then
  fail "Depends lists a library the bundle carries"
fi
say "layout and Depends are correct"
say "PASS: the .deb works after unpacking"
exit 0
