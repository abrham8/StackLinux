#!/bin/bash
# package-deb.sh - build a .deb from the staged app tree the AppImage uses.
#
# Usage:
#   bash scripts/package-deb.sh                    # stage with package-appimage.sh, then build
#   bash scripts/package-deb.sh --tree DIR         # use an already staged payload tree
#   bash scripts/package-deb.sh --no-build         # do not rebuild binaries while staging
#   bash scripts/package-deb.sh --version v0.1.18-beta
#   bash scripts/package-deb.sh --dry-run          # print the plan, change nothing
#
# Output: dist/StackLinux-<version>-amd64.deb
#
# The package puts the app in /opt/stacklinux, adds the /usr/bin/stacklinux
# launcher, a desktop entry and an icon. The Android image is not in the
# package: the app downloads it on first run, same as the AppImage.
#
# Depends lists only libraries the bundle does not carry. The toolchain in the
# package holds QEMU, Xvfb and the X11 libraries. scripts/prune-toolchain-libs.sh
# removes the base libraries from the bundle, so the host must supply those.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST="$ROOT/dist"
TREE=""
VERSION=""
OUTPUT=""
DRY=0
DO_BUILD=1

while [ "$#" -gt 0 ]; do
  case "$1" in
    --tree) [ "$#" -ge 2 ] || { echo "--tree needs a folder" >&2; exit 2; }; TREE="$2"; shift 2 ;;
    --version) [ "$#" -ge 2 ] || { echo "--version needs a value" >&2; exit 2; }; VERSION="$2"; shift 2 ;;
    --output) [ "$#" -ge 2 ] || { echo "--output needs a path" >&2; exit 2; }; OUTPUT="$2"; shift 2 ;;
    --no-build) DO_BUILD=0; shift ;;
    --dry-run) DRY=1; shift ;;
    -h|--help) sed -n '2,20p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done

say() { printf '[deb] %s\n' "$*"; }
die() { printf '[deb] FAIL: %s\n' "$*" >&2; exit 1; }

# shellcheck disable=SC1091
. "$ROOT/scripts/package-linux-common.sh"

[ -n "$VERSION" ] || VERSION="$(linux_version "$ROOT")"

# Library packages the bundle does not carry:
# libc, libstdc++, libgcc, zlib and the pruned crypto/glib/system libraries,
# plus Xft and fontconfig for the launcher on a machine without them.
DEPENDS="libc6 (>= 2.35), libgcc-s1, libstdc++6, zlib1g, libssl3, libgnutls30, libsystemd0, libudev1, libblkid1, libmount1, libacl1, libattr1, libselinux1, libcap2, libpcre2-8-0, libxml2, libzstd1, liblz4-1, libffi8, libgmp10, libnettle8, libhogweed6, libgcrypt20, libgpg-error0, libtasn1-6, libidn2-0, libunistring2, libp11-kit0, libxft2, libfontconfig1, libfreetype6, python3, curl"

if [ "$DRY" -eq 1 ]; then
  say "dry run: no file is built or changed"
  say "would stage the app tree with: bash scripts/package-appimage.sh --keep${TREE:+ (or use tree $TREE)}"
  say "would install the tree under /opt/stacklinux"
  say "would add /usr/bin/stacklinux, /usr/share/applications/stacklinux.desktop and /usr/share/icons/hicolor/256x256/apps/stacklinux.png"
  say "would write dist/StackLinux-$VERSION-amd64.deb with dpkg-deb"
  say "Depends: $DEPENDS"
  say "PASS: plan is complete"
  exit 0
fi

# The icon is only needed when a file is really built, so a dry run works in
# a package that does not carry assets/.
ICON="$ROOT/assets/stacklinux.png"
[ -f "$ICON" ] || die "assets/stacklinux.png is missing"

command -v dpkg-deb >/dev/null 2>&1 || die "dpkg-deb not found"

if [ -z "$TREE" ]; then
  say "stage the app tree with package-appimage.sh"
  if [ "$DO_BUILD" -eq 1 ]; then
    bash "$ROOT/scripts/package-appimage.sh" --keep --version "$VERSION"
  else
    bash "$ROOT/scripts/package-appimage.sh" --keep --no-build --version "$VERSION"
  fi
  TREE="$DIST/appimage-work/payload"
fi
[ -d "$TREE" ] || die "staged app tree not found: $TREE"
[ -f "$TREE/bin/stacklinuxd" ] || die "the staged tree has no bin/stacklinuxd: $TREE"
linux_refuse_image "$TREE"

WORK="$DIST/deb-work"
PKG="$WORK/stacklinux"
rm -rf "$WORK"
mkdir -p "$PKG/DEBIAN" "$PKG/opt/stacklinux" "$PKG/usr/bin" \
  "$PKG/usr/share/applications" "$PKG/usr/share/icons/hicolor/256x256/apps" "$DIST"

say "copy the staged tree into /opt/stacklinux"
cp -a "$TREE/." "$PKG/opt/stacklinux/"
write_stacklinux_launcher "$PKG/usr/bin/stacklinux" "$VERSION"
write_stacklinux_desktop "$PKG/usr/share/applications/stacklinux.desktop"
cp "$ICON" "$PKG/usr/share/icons/hicolor/256x256/apps/stacklinux.png"

DEB_VERSION="$(linux_plain_version "$VERSION")"
SIZE_KB="$(du -sk "$PKG" | awk '{print $1}')"
cat > "$PKG/DEBIAN/control" <<EOF
Package: stacklinux
Version: $DEB_VERSION
Section: games
Priority: optional
Architecture: amd64
Maintainer: StackLinux <stacklinux@users.noreply.github.com>
Installed-Size: $SIZE_KB
Depends: $DEPENDS
Homepage: https://github.com/abrham8/StackLinux
Description: Android games and apps on your Linux desktop
 StackLinux runs an Android x86_64 system in a QEMU virtual machine and
 shows it in a window on your Linux desktop. The Android image is
 downloaded on first run and is not part of this package.
EOF

NAME="StackLinux-$VERSION-amd64.deb"
[ -n "$OUTPUT" ] || OUTPUT="$DIST/$NAME"

say "build $OUTPUT"
rm -f "$OUTPUT"
mkdir -p "$(dirname "$OUTPUT")"
dpkg-deb --root-owner-group --build "$PKG" "$OUTPUT" >"$WORK/dpkg-deb.log" 2>&1 || {
  tail -20 "$WORK/dpkg-deb.log" >&2
  die "dpkg-deb failed"
}
[ -s "$OUTPUT" ] || die "dpkg-deb wrote no file"
rm -rf "$WORK"

SIZE="$(stat -c %s "$OUTPUT")"
say "done: $OUTPUT ($SIZE bytes)"
say "sha256: $(sha256sum "$OUTPUT" | awk '{print $1}')"
