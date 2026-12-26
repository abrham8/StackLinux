#!/bin/bash
# package-appimage.sh - pack StackLinux into one AppImage file.
#
# Usage:
#   bash scripts/package-appimage.sh                 # build, then dist/StackLinux-<ver>-x86_64.AppImage
#   bash scripts/package-appimage.sh --no-build      # pack what is already in build/
#   bash scripts/package-appimage.sh --from-tarball dist/stacklinux-beta-YYYYMMDD.tar.gz
#   bash scripts/package-appimage.sh --keep          # keep the staging folder
#   bash scripts/package-appimage.sh --tool PATH     # use this appimagetool file
#   bash scripts/package-appimage.sh --version v0.1.8-beta
#
# What the AppImage does:
#   Double-click it and it opens the StackLinux launcher. The file holds a
#   payload tarball. On first run it unpacks the payload into
#   ~/.local/share/stacklinux/appimage/<version>/ and runs from there, because
#   the AppImage itself is read-only.
#
#   The Android image is not in the AppImage. Run
#     ./StackLinux-x86_64.AppImage shell scripts/install.sh
#   once, or let the scripts download it on first use.
#
# Options as commands in the AppImage:
#   ./StackLinux-x86_64.AppImage daemon      # start the daemon in the foreground
#   ./StackLinux-x86_64.AppImage verify      # full check: boot, frame rate, own window
#   ./StackLinux-x86_64.AppImage host-check  # machine check report
#   ./StackLinux-x86_64.AppImage shell CMD   # run a command inside the app tree
#
# The AppImage needs FUSE to mount itself. Without FUSE, run it with
# --appimage-extract-and-run.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST="$ROOT/dist"
DO_BUILD=1
KEEP=0
FROM_TARBALL=""
TOOL=""
VERSION=""
OUTPUT=""

while [ "$#" -gt 0 ]; do
  case "$1" in
    --no-build) DO_BUILD=0; shift ;;
    --keep) KEEP=1; shift ;;
    --from-tarball) [ "$#" -ge 2 ] || { echo "--from-tarball needs a file" >&2; exit 2; }; FROM_TARBALL="$2"; shift 2 ;;
    --tool) [ "$#" -ge 2 ] || { echo "--tool needs a path" >&2; exit 2; }; TOOL="$2"; shift 2 ;;
    --version) [ "$#" -ge 2 ] || { echo "--version needs a value" >&2; exit 2; }; VERSION="$2"; shift 2 ;;
    --output) [ "$#" -ge 2 ] || { echo "--output needs a path" >&2; exit 2; }; OUTPUT="$2"; shift 2 ;;
    -h|--help) sed -n '2,30p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done

say() { printf '[appimage] %s\n' "$*"; }
die() { printf '[appimage] FAIL: %s\n' "$*" >&2; exit 1; }

[ -f "$ROOT/assets/stacklinux.png" ] || die "assets/stacklinux.png is missing"

if [ -z "$VERSION" ]; then
  VERSION="$(sed -n 's/^## v\([^ ]*\).*/v\1/p' "$ROOT/CHANGELOG.md" 2>/dev/null | head -1)"
  [ -n "$VERSION" ] || VERSION="v$(date +%Y%m%d)"
fi

WORK="$DIST/appimage-work"
APPDIR="$WORK/StackLinux.AppDir"
rm -rf "$WORK"
mkdir -p "$APPDIR" "$DIST"

# ------------------------------------------------------------------ 1. payload
PAYLOAD="$WORK/payload"
mkdir -p "$PAYLOAD"

if [ -n "$FROM_TARBALL" ]; then
  [ -f "$FROM_TARBALL" ] || die "tarball not found: $FROM_TARBALL"
  say "stage from tarball $FROM_TARBALL"
  TMP_UNPACK="$WORK/unpack"
  mkdir -p "$TMP_UNPACK"
  tar xzf "$FROM_TARBALL" -C "$TMP_UNPACK"
  SRC="$(find "$TMP_UNPACK" -mindepth 1 -maxdepth 1 -type d | head -1)"
  [ -n "$SRC" ] || die "the tarball has no top folder"
  cp -a "$SRC/." "$PAYLOAD/"
else
  if [ "$DO_BUILD" -eq 1 ]; then
    say "build and pack the beta tarball first"
    bash "$ROOT/scripts/package-beta.sh"
  else
    bash "$ROOT/scripts/package-beta.sh" --no-build
  fi
  TARBALL="$(ls -t "$DIST"/stacklinux-beta-*.tar.gz | head -1)"
  say "stage from tarball $TARBALL"
  TMP_UNPACK="$WORK/unpack"
  mkdir -p "$TMP_UNPACK"
  tar xzf "$TARBALL" -C "$TMP_UNPACK"
  SRC="$(find "$TMP_UNPACK" -mindepth 1 -maxdepth 1 -type d | head -1)"
  cp -a "$SRC/." "$PAYLOAD/"
fi

# Bundle the userspace toolchain when it is present. Then the AppImage carries
# QEMU, Xvfb and the X11 helpers, and the target machine only downloads the
# Android image.
if [ -d "$ROOT/.toolchain/sys" ]; then
  say "bundle the userspace toolchain"
  mkdir -p "$PAYLOAD/.toolchain"
  cp -a "$ROOT/.toolchain/sys" "$PAYLOAD/.toolchain/"
  [ -d "$ROOT/.toolchain/android-platform-tools" ] && \
    cp -a "$ROOT/.toolchain/android-platform-tools" "$PAYLOAD/.toolchain/"
  # A symlink to a host binary (used by setup.sh when the deb fetch fails)
  # would point nowhere on another machine. Drop it and say so.
  if [ -L "$PAYLOAD/.toolchain/sys/usr/bin/qemu-system-x86_64" ]; then
    say "WARNING: the toolchain QEMU is a symlink to a host path; it is not bundled"
    rm -f "$PAYLOAD/.toolchain/sys/usr/bin/qemu-system-x86_64"
  fi
  if [ -f "$ROOT/.toolchain/env.sh" ]; then
    cp "$ROOT/.toolchain/env.sh" "$PAYLOAD/.toolchain/env.sh"
  fi
  rm -rf "$PAYLOAD/.toolchain/sys/var/cache" "$PAYLOAD/.toolchain"/*/cache 2>/dev/null || true
else
  say "WARNING: no .toolchain here; the AppImage does not carry QEMU/Xvfb."
  say "         Run bash scripts/install.sh first, or let the user run install.sh inside it."
fi

say "payload files: $(find "$PAYLOAD" -type f | wc -l), packed + unpacked sizes follow"
tar czf "$APPDIR/payload.tar.gz" -C "$PAYLOAD" .
NAME="StackLinux-$VERSION-x86_64.AppImage"
[ -n "$OUTPUT" ] || OUTPUT="$DIST/$NAME"

# ------------------------------------------------------------------ 2. AppDir
cp "$ROOT/assets/stacklinux.png" "$APPDIR/stacklinux.png"
cat > "$APPDIR/StackLinux.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=StackLinux
Comment=Android games and apps on your Linux desktop
Exec=AppRun
Icon=stacklinux
Terminal=false
Categories=Game;Emulator;
EOF

cat > "$APPDIR/AppRun" <<EOF
#!/bin/bash
# StackLinux AppImage entry point. The AppImage is read-only, so the real files
# live in the user data folder and are unpacked there on first run.
set -e
HERE="\$(cd "\$(dirname "\$(readlink -f "\$0")")" && pwd)"
VERSION="$VERSION"
DATA="\${STACKLINUX_APPIMAGE_DIR:-\${XDG_DATA_HOME:-\$HOME/.local/share}/stacklinux/appimage/\$VERSION}"
if [ ! -f "\$DATA/.ready" ]; then
  echo "StackLinux \$VERSION: first run, unpacking into \$DATA ..."
  rm -rf "\$DATA.tmp"
  mkdir -p "\$DATA.tmp"
  tar xzf "\$HERE/payload.tar.gz" -C "\$DATA.tmp"
  rm -rf "\$DATA"
  mv "\$DATA.tmp" "\$DATA"
  : > "\$DATA/.ready"
fi
cd "\$DATA"
# shellcheck disable=SC1091
[ -f "\$DATA/.toolchain/env.sh" ] && . "\$DATA/.toolchain/env.sh"
mkdir -p "\$DATA/logs" "\$DATA/data"
export SL_HOME="\${SL_HOME:-\$DATA/data}"

CMD="\${1:-launcher}"
case "\$CMD" in
  daemon)
    shift
    exec bash bin/stacklinuxd --port "\${SL_PORT:-19400}" --home "\$SL_HOME" "\$@"
    ;;
  verify)
    shift
    exec bash scripts/verify-beta.sh "\$@"
    ;;
  host-check)
    shift
    exec bash scripts/check-host.sh "\$@"
    ;;
  shell)
    shift
    exec "\$@"
    ;;
  launcher)
    shift
    if ! curl -fsS -m 2 "http://127.0.0.1:\${SL_PORT:-19400}/api/status" >/dev/null 2>&1; then
      STACKLINUXD_BIN="\$DATA/build/stacklinuxd" nohup bash bin/stacklinuxd --port "\${SL_PORT:-19400}" --home "\$SL_HOME" \\
        >> "\$DATA/logs/daemon.out" 2>&1 &
      for i in \$(seq 1 20); do
        curl -fsS -m 1 "http://127.0.0.1:\${SL_PORT:-19400}/api/status" >/dev/null 2>&1 && break
        sleep 0.5
      done
    fi
    exec build/stacklinux-launcher "\$@"
    ;;
  *)
    echo "usage: \$0 [launcher | daemon | verify | host-check | shell CMD ...]" >&2
    exit 2
    ;;
esac
EOF
chmod 755 "$APPDIR/AppRun"

# ------------------------------------------------------------------ 3. AppImage
if [ -z "$TOOL" ]; then
  TOOL="$ROOT/.cache/appimagetool-x86_64.AppImage"
fi
if [ ! -x "$TOOL" ]; then
  say "download appimagetool into .cache"
  mkdir -p "$(dirname "$TOOL")"
  curl -fsSL -o "$TOOL" \
    "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage" \
    || die "cannot download appimagetool"
  chmod 755 "$TOOL"
fi

say "pack $OUTPUT"
rm -f "$OUTPUT"
ARCH=x86_64 "$TOOL" --appimage-extract-and-run --no-appstream "$APPDIR" "$OUTPUT" >"$WORK/appimagetool.log" 2>&1 || {
  tail -20 "$WORK/appimagetool.log" >&2
  die "appimagetool failed"
}
chmod 755 "$OUTPUT"
[ -s "$OUTPUT" ] || die "appimagetool wrote no file"

if [ "$KEEP" -eq 0 ]; then
  rm -rf "$WORK"
fi

SIZE="$(stat -c %s "$OUTPUT")"
say "done: $OUTPUT ($SIZE bytes)"
say "sha256: $(sha256sum "$OUTPUT" | awk '{print $1}')"
say "try it: $OUTPUT --appimage-extract-and-run host-check"
