#!/bin/bash
# package-arch.sh - make an Arch PKGBUILD and source tarball from the staged
# app tree the AppImage uses.
#
# Usage:
#   bash scripts/package-arch.sh                   # stage with package-appimage.sh, then write files
#   bash scripts/package-arch.sh --tree DIR        # use an already staged payload tree
#   bash scripts/package-arch.sh --no-build        # do not rebuild binaries while staging
#   bash scripts/package-arch.sh --version v0.1.18-beta
#   bash scripts/package-arch.sh --dry-run         # print the plan, change nothing
#
# Output:
#   dist/PKGBUILD
#   dist/stacklinux-<version>-x86_64.tar.gz
#
# makepkg is not on Ubuntu 22.04, so this script does not build a .pkg.tar.zst.
# On an Arch machine run: cd dist && makepkg -si
# The layout is the same as the .deb: /opt/stacklinux, /usr/bin/stacklinux,
# a desktop entry and an icon. The Android image is not in the package.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST="$ROOT/dist"
TREE=""
VERSION=""
DRY=0
DO_BUILD=1

while [ "$#" -gt 0 ]; do
  case "$1" in
    --tree) [ "$#" -ge 2 ] || { echo "--tree needs a folder" >&2; exit 2; }; TREE="$2"; shift 2 ;;
    --version) [ "$#" -ge 2 ] || { echo "--version needs a value" >&2; exit 2; }; VERSION="$2"; shift 2 ;;
    --no-build) DO_BUILD=0; shift ;;
    --dry-run) DRY=1; shift ;;
    -h|--help) sed -n '2,23p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done

say() { printf '[arch] %s\n' "$*"; }
die() { printf '[arch] FAIL: %s\n' "$*" >&2; exit 1; }

# shellcheck disable=SC1091
. "$ROOT/scripts/package-linux-common.sh"

[ -n "$VERSION" ] || VERSION="$(linux_version "$ROOT")"

ARCH_VERSION="$(linux_plain_version "$VERSION")"
ARCH_VERSION="${ARCH_VERSION%%~*}"

if [ "$DRY" -eq 1 ]; then
  say "dry run: no file is built or changed"
  say "would stage the app tree with: bash scripts/package-appimage.sh --keep${TREE:+ (or use tree $TREE)}"
  say "would write dist/PKGBUILD and dist/stacklinux-$VERSION-x86_64.tar.gz"
  say "would install the tree under /opt/stacklinux, /usr/bin/stacklinux, a desktop entry and an icon"
  say "makepkg is not on Ubuntu 22.04; on Arch run: cd dist && makepkg -si"
  say "PASS: plan is complete"
  exit 0
fi

# The icon is only needed when a file is really built, so a dry run works in
# a package that does not carry assets/.
ICON="$ROOT/assets/stacklinux.png"
[ -f "$ICON" ] || die "assets/stacklinux.png is missing"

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

WORK="$DIST/arch-work"
SRC_NAME="stacklinux-$VERSION"
SRC_DIR="$WORK/$SRC_NAME"
SRC_TAR="$DIST/$SRC_NAME-x86_64.tar.gz"
rm -rf "$WORK"
mkdir -p "$SRC_DIR/app" "$WORK/files" "$DIST"

say "stage the source tarball"
cp -a "$TREE/." "$SRC_DIR/app/"
write_stacklinux_launcher "$WORK/files/stacklinux" "$VERSION"
write_stacklinux_desktop "$WORK/files/stacklinux.desktop"
cp "$ICON" "$WORK/files/stacklinux.png"
cp "$WORK/files/stacklinux" "$SRC_DIR/stacklinux"
cp "$WORK/files/stacklinux.desktop" "$SRC_DIR/stacklinux.desktop"
cp "$WORK/files/stacklinux.png" "$SRC_DIR/stacklinux.png"

say "pack $SRC_TAR"
tar --warning=no-file-changed -czf "$SRC_TAR" -C "$WORK" "$SRC_NAME" || {
  rc=$?
  [ "$rc" -le 1 ] || die "tar failed (exit $rc)"
}
SHA="$(sha256sum "$SRC_TAR" | awk '{print $1}')"

cat > "$DIST/PKGBUILD" <<EOF
# Maintainer: StackLinux <stacklinux@users.noreply.github.com>
pkgname=stacklinux
pkgver=$ARCH_VERSION
pkgrel=1
pkgdesc="Android games and apps on your Linux desktop (beta $VERSION)"
arch=('x86_64')
url="https://github.com/abrham8/StackLinux"
license=('MIT')
# libselinux is not an Arch package any more, and the binaries do not link it:
# `objdump -p` on launcher, viewer and daemon shows no libselinux entry.
depends=('glibc' 'gcc-libs' 'zlib' 'openssl' 'gnutls' 'systemd-libs' 'acl' 'attr' 'libcap' 'pcre2' 'libxml2' 'zstd' 'lz4' 'libffi' 'gmp' 'nettle' 'libgcrypt' 'libgpg-error' 'libtasn1' 'libidn2' 'libunistring' 'p11-kit' 'libxft' 'fontconfig' 'freetype2' 'python' 'curl')
options=('!strip')
source=("$SRC_NAME-x86_64.tar.gz")
sha256sums=('$SHA')

package() {
  mkdir -p "\$pkgdir/opt/stacklinux"
  cp -a "\$srcdir/$SRC_NAME/app/." "\$pkgdir/opt/stacklinux/"
  install -Dm755 "\$srcdir/$SRC_NAME/stacklinux" "\$pkgdir/usr/bin/stacklinux"
  install -Dm644 "\$srcdir/$SRC_NAME/stacklinux.desktop" "\$pkgdir/usr/share/applications/stacklinux.desktop"
  install -Dm644 "\$srcdir/$SRC_NAME/stacklinux.png" "\$pkgdir/usr/share/icons/hicolor/256x256/apps/stacklinux.png"
}
EOF
rm -rf "$WORK"

say "done: $DIST/PKGBUILD"
say "done: $SRC_TAR ($(stat -c %s "$SRC_TAR") bytes)"
say "sha256: $SHA"
say "on Arch: cd dist && makepkg -si"
