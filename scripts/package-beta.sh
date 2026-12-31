#!/bin/bash
# package-beta.sh - build StackLinux and pack a beta tarball you can hand to
# someone or drop on another Linux machine.
#
# Usage:
#   bash scripts/package-beta.sh            # build, then dist/stacklinux-beta-<date>.tar.gz
#   bash scripts/package-beta.sh --no-build # pack what is already in build/
#   bash scripts/package-beta.sh --keep     # keep the staging folder in dist/
#
# The tarball holds the three binaries, the scripts, bin/ and tools/ and the
# docs. It does not hold the Android image: scripts/setup.sh downloads that on
# the target machine, once.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="$ROOT/build"
DIST="$ROOT/dist"
DO_BUILD=1
KEEP=0

for arg in "$@"; do
  case "$arg" in
    --no-build) DO_BUILD=0 ;;
    --keep) KEEP=1 ;;
    -h|--help) sed -n '2,12p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $arg" >&2; exit 2 ;;
  esac
done

say() { printf '[package] %s\n' "$*"; }
die() { printf '[package] FAIL: %s\n' "$*" >&2; exit 1; }

need_bin() {
  [ -x "$BUILD/$1" ] || die "$BUILD/$1 is missing or not executable"
}

if [ "$DO_BUILD" -eq 1 ]; then
  command -v g++ >/dev/null 2>&1 || die "g++ not found. Install a C++17 compiler first."
  [ -f /usr/include/X11/Xlib.h ] || die "X11 headers not found. Install libx11-dev first."
  say "build daemon"
  make -C "$ROOT/daemon" >/dev/null
  say "build viewer"
  X11_VIEW_CFLAGS=""
  X11_VIEW_LDFLAGS=""
  X11_VIEW_XEXT=""
  if [ -f "$ROOT/.toolchain/sys/usr/include/X11/extensions/XShm.h" ]; then
    X11_VIEW_CFLAGS="-I$ROOT/.toolchain/sys/usr/include"
    X11_VIEW_LDFLAGS="-L$ROOT/.toolchain/sys/usr/lib/x86_64-linux-gnu"
    X11_VIEW_XEXT="-lXext"
  elif [ -f /usr/include/X11/extensions/XShm.h ]; then
    X11_VIEW_XEXT="-lXext"
  fi
  g++ -std=c++17 -O2 $X11_VIEW_CFLAGS -o "$BUILD/stacklinux-viewer" \
    "$ROOT/viewer/stacklinux-viewer.cpp" $X11_VIEW_LDFLAGS -lX11 $X11_VIEW_XEXT -pthread
  say "build launcher"
  make -C "$ROOT/launcher" >/dev/null
fi

need_bin stacklinuxd
need_bin stacklinux-viewer
need_bin stacklinux-launcher

STAMP="$(date +%Y%m%d)"
NAME="stacklinux-beta"
STAGE="$DIST/$NAME"
TARBALL="$DIST/$NAME-$STAMP.tar.gz"

rm -rf "$STAGE"
mkdir -p "$STAGE/bin" "$STAGE/scripts" "$STAGE/tools" "$STAGE/android" "$DIST"

say "stage files"
cp "$BUILD/stacklinuxd" "$BUILD/stacklinux-viewer" "$BUILD/stacklinux-launcher" "$STAGE/bin/"
chmod 755 "$STAGE/bin/"*

# The three binaries live in build/ in a source tree; the scripts look there.
mkdir -p "$STAGE/build"
cp "$BUILD/stacklinuxd" "$BUILD/stacklinux-viewer" "$BUILD/stacklinux-launcher" "$STAGE/build/"

cp "$ROOT/bin/stacklinuxd" "$STAGE/bin/stacklinuxd" 2>/dev/null || true
chmod 755 "$STAGE/bin/stacklinuxd" 2>/dev/null || true
cp "$ROOT"/scripts/*.sh "$STAGE/scripts/" 2>/dev/null || true
# Helper programs that are not shell scripts (qmp-screendump.py is a python tool).
cp "$ROOT"/scripts/*.py "$STAGE/scripts/" 2>/dev/null || true
cp -r "$ROOT/tools/." "$STAGE/tools/" 2>/dev/null || true
cp -r "$ROOT/android/." "$STAGE/android/" 2>/dev/null || true
# The Linux package scripts use assets/stacklinux.png for the icon.
mkdir -p "$STAGE/assets"
cp -r "$ROOT/assets/." "$STAGE/assets/" 2>/dev/null || true
# The self test compiles small test programs from the source tree, so ship the
# sources as well. A full source tree also lets the user rebuild the binaries.
for dir in daemon viewer launcher; do
  [ -d "$ROOT/$dir" ] && cp -r "$ROOT/$dir" "$STAGE/" 2>/dev/null || true
done
rm -rf "$STAGE/daemon/build" "$STAGE/viewer/build" "$STAGE/launcher/build"
for f in README.md PROJECT_STATUS.md CHANGELOG.md; do
  [ -f "$ROOT/$f" ] && cp "$ROOT/$f" "$STAGE/"
done

cat > "$STAGE/RUN-ME.md" <<'EOF'
# StackLinux beta

1. Run the machine check: `bash scripts/check-host.sh`
   It says what is missing for fast mode. Fix what it marks FAIL.
2. Set up and build: `bash scripts/setup.sh`
   This downloads the Android image once.
3. Start the demo: `bash scripts/beta-demo.sh`
4. Run the self test: `bash scripts/smoke-test.sh`
   The test needs g++ because it compiles a few small test programs.
5. Rebuild if you want: `make -C daemon`, `make -C viewer`, `make -C launcher`.
   The source is in `daemon/`, `viewer/` and `launcher/`.
6. See what changed in each beta: read `CHANGELOG.md`.

Needs: bash, python3, curl, g++, libx11-dev, and an X11 display (Xvfb is fine).
EOF

say "pack $TARBALL"
# Some file systems report a changing time while tar reads; that is only a
# warning. Exit 2 or more is a real failure.
RC=0
tar --warning=no-file-changed -czf "$TARBALL" -C "$DIST" "$NAME" || RC=$?
[ "$KEEP" -eq 1 ] || rm -rf "$STAGE"
[ "$RC" -le 1 ] || die "tar failed (exit $RC)"
[ -f "$TARBALL" ] || die "tarball was not created"

SIZE="$(du -h "$TARBALL" | cut -f1)"
COUNT="$(tar -tzf "$TARBALL" | wc -l)"
say "PASS: $TARBALL ($SIZE, $COUNT entries)"
