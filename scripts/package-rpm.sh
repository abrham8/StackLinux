#!/bin/bash
# package-rpm.sh - build an .rpm from the staged app tree the AppImage uses.
#
# Usage:
#   bash scripts/package-rpm.sh                    # stage with package-appimage.sh, then build
#   bash scripts/package-rpm.sh --tree DIR         # use an already staged payload tree
#   bash scripts/package-rpm.sh --no-build         # do not rebuild binaries while staging
#   bash scripts/package-rpm.sh --version v0.1.18-beta
#   bash scripts/package-rpm.sh --dry-run          # print the plan, change nothing
#
# Output: dist/StackLinux-<version>-1.x86_64.rpm
#
# Needs rpmbuild. On Ubuntu 22.04 it comes from the "rpm" package:
#   sudo apt-get install -y rpm
# The layout is the same as the .deb: /opt/stacklinux, /usr/bin/stacklinux,
# a desktop entry and an icon. The Android image is not in the package.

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
    -h|--help) sed -n '2,21p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done

say() { printf '[rpm] %s\n' "$*"; }
die() { printf '[rpm] FAIL: %s\n' "$*" >&2; exit 1; }

# shellcheck disable=SC1091
. "$ROOT/scripts/package-linux-common.sh"

[ -n "$VERSION" ] || VERSION="$(linux_version "$ROOT")"

# The same library packages the .deb needs: only what the bundle does not carry.
REQUIRES="libc.so.6()(64bit), libgcc_s.so.1()(64bit), libstdc++.so.6()(64bit), libz.so.1()(64bit), libssl.so.3()(64bit), libcrypto.so.3()(64bit), libgnutls.so.30()(64bit), libsystemd.so.0()(64bit), libudev.so.1()(64bit), libblkid.so.1()(64bit), libmount.so.1()(64bit), libacl.so.1()(64bit), libattr.so.1()(64bit), libselinux.so.1()(64bit), libcap.so.2()(64bit), libpcre2-8.so.0()(64bit), libxml2.so.2()(64bit), libzstd.so.1()(64bit), liblz4.so.1()(64bit), libffi.so.8()(64bit), libgmp.so.10()(64bit), libnettle.so.8()(64bit), libhogweed.so.6()(64bit), libgcrypt.so.20()(64bit), libgpg-error.so.0()(64bit), libtasn1.so.6()(64bit), libidn2.so.0()(64bit), libunistring.so.2()(64bit), libp11-kit.so.0()(64bit), libXft.so.2()(64bit), libfontconfig.so.1()(64bit), libfreetype.so.6()(64bit), python3, curl"

if [ "$DRY" -eq 1 ]; then
  say "dry run: no file is built or changed"
  say "would stage the app tree with: bash scripts/package-appimage.sh --keep${TREE:+ (or use tree $TREE)}"
  say "would install the tree under /opt/stacklinux"
  say "would add /usr/bin/stacklinux, /usr/share/applications/stacklinux.desktop and /usr/share/icons/hicolor/256x256/apps/stacklinux.png"
  say "would write dist/StackLinux-$VERSION-1.x86_64.rpm with rpmbuild"
  say "PASS: plan is complete"
  exit 0
fi

# The icon is only needed when a file is really built, so a dry run works in
# a package that does not carry assets/.
ICON="$ROOT/assets/stacklinux.png"
[ -f "$ICON" ] || die "assets/stacklinux.png is missing"

command -v rpmbuild >/dev/null 2>&1 || die "rpmbuild not found. Install the rpm package first."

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

WORK="$DIST/rpm-work"
TOP="$WORK/rpmbuild"
rm -rf "$WORK"
mkdir -p "$TOP/SPECS" "$TOP/BUILD" "$TOP/RPMS" "$TOP/SOURCES" "$TOP/SRPMS" "$WORK/files" "$DIST"

write_stacklinux_launcher "$WORK/files/stacklinux" "$VERSION"
write_stacklinux_desktop "$WORK/files/stacklinux.desktop"
cp "$ICON" "$WORK/files/stacklinux.png"

RPM_VERSION="$(linux_plain_version "$VERSION")"
RPM_VERSION="${RPM_VERSION%%~*}"
RELEASE="1"
case "$VERSION" in
  *-*) RELEASE="0.${VERSION##*-}" ;;
esac

cat > "$TOP/SPECS/stacklinux.spec" <<EOF
Name: stacklinux
Version: $RPM_VERSION
Release: ${RELEASE}%{?dist}
Summary: Android games and apps on your Linux desktop
License: MIT
URL: https://github.com/abrham8/StackLinux
BuildArch: x86_64
AutoReqProv: no
Requires: $REQUIRES

%description
StackLinux runs an Android x86_64 system in a QEMU virtual machine and
shows it in a window on your Linux desktop. The Android image is
downloaded on first run and is not part of this package.

%prep

%build

%install
mkdir -p %{buildroot}/opt/stacklinux
cp -a "$TREE/." %{buildroot}/opt/stacklinux/
install -Dm755 "$WORK/files/stacklinux" %{buildroot}/usr/bin/stacklinux
install -Dm644 "$WORK/files/stacklinux.desktop" %{buildroot}/usr/share/applications/stacklinux.desktop
install -Dm644 "$WORK/files/stacklinux.png" %{buildroot}/usr/share/icons/hicolor/256x256/apps/stacklinux.png

%files
/opt/stacklinux
/usr/bin/stacklinux
/usr/share/applications/stacklinux.desktop
/usr/share/icons/hicolor/256x256/apps/stacklinux.png
EOF

NAME="StackLinux-$VERSION-${RELEASE}.x86_64.rpm"
[ -n "$OUTPUT" ] || OUTPUT="$DIST/$NAME"

say "build $OUTPUT"
rm -f "$OUTPUT"
mkdir -p "$(dirname "$OUTPUT")"
rpmbuild --define "_topdir $TOP" --target x86_64 -bb "$TOP/SPECS/stacklinux.spec" >"$WORK/rpmbuild.log" 2>&1 || {
  tail -30 "$WORK/rpmbuild.log" >&2
  die "rpmbuild failed"
}
BUILT="$(find "$TOP/RPMS" -name '*.rpm' | head -1)"
[ -n "$BUILT" ] && [ -s "$BUILT" ] || die "rpmbuild wrote no file"
cp "$BUILT" "$OUTPUT"
rm -rf "$WORK"

SIZE="$(stat -c %s "$OUTPUT")"
say "done: $OUTPUT ($SIZE bytes)"
say "sha256: $(sha256sum "$OUTPUT" | awk '{print $1}')"
