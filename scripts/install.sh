#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

SKIP_IMAGE=0
DRY_RUN=0
QUIET=0

usage() {
  echo "Usage: bash scripts/install.sh [--skip-image] [--dry-run] [--quiet]"
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --skip-image) SKIP_IMAGE=1 ;;
    --dry-run) DRY_RUN=1 ;;
    --quiet) QUIET=1 ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; echo "Unknown option: $1" >&2; exit 2 ;;
  esac
  shift
done

say() {
  [ "$QUIET" = 1 ] || printf '%s\n' "$*"
}

image_ready() {
  [ -f "$ROOT/data/system/kernel" ] &&
    [ -f "$ROOT/data/system/initrd.img" ] &&
    [ -f "$ROOT/data/system/sysdisk.img" ]
}

if [ "$DRY_RUN" = 1 ]; then
  say "Dry run; no files will be changed."
  say "Would check host readiness (KVM, GPU, X11, build tools, X11 headers, image tools, and disk space)."
  for item in daemon viewer launcher; do
    case "$item" in
      daemon) output="$ROOT/build/stacklinuxd" ;;
      viewer) output="$ROOT/build/stacklinux-viewer" ;;
      launcher) output="$ROOT/build/stacklinux-launcher" ;;
    esac
    if [ -x "$output" ]; then say "Would keep existing $item: ${output#"$ROOT"/}"
    else say "Would build $item: ${output#"$ROOT"/}"
    fi
  done
  if [ "$SKIP_IMAGE" = 1 ]; then
    say "Would skip Android image preparation (--skip-image)."
  elif image_ready; then
    say "Would keep the existing Android image."
  else
    say "Would prepare the Android image using scripts/setup.sh."
  fi
  if image_ready || [ "$SKIP_IMAGE" = 0 ]; then
    say "Next command: bash scripts/beta-demo.sh"
  else
    say "Next command: build/stacklinux-launcher"
  fi
  exit 0
fi

HOST_OK=1
HOST_REPORT=""
if HOST_REPORT="$(bash "$ROOT/scripts/check-host.sh" --quiet 2>&1)"; then
  :
else
  HOST_OK=0
fi
say "$HOST_REPORT"
if ! pkg-config --exists xft 2>/dev/null; then
  echo "Optional smooth-text packages are missing: sudo apt install libxft-dev libfontconfig1-dev"
  echo "The launcher still builds without them."
fi

MISSING_PKGS=()
add_pkg() {
  local pkg="$1" existing
  for existing in "${MISSING_PKGS[@]:-}"; do
    [ "$existing" = "$pkg" ] && return
  done
  MISSING_PKGS+=("$pkg")
}
have() { command -v "$1" >/dev/null 2>&1; }

for tool in make g++ cc pkg-config; do
  have "$tool" || add_pkg build-essential
done
have pkg-config || add_pkg pkg-config
have curl || add_pkg curl
have python3 || add_pkg python3
if [ ! -f /usr/include/X11/Xlib.h ] &&
   [ ! -f "${STACKLINUX_SYS:-$ROOT/.toolchain/sys}/usr/include/X11/Xlib.h" ]; then
  add_pkg libx11-dev
  add_pkg libxext-dev
fi
if [ -z "${DISPLAY:-}" ] && ! have Xvfb &&
   [ ! -x "${STACKLINUX_SYS:-$ROOT/.toolchain/sys}/usr/bin/Xvfb" ]; then
  add_pkg xvfb
fi

NEED_IMAGE=0
if [ "$SKIP_IMAGE" = 0 ] && ! image_ready; then NEED_IMAGE=1; fi
if [ "$NEED_IMAGE" = 1 ]; then
  if ! have 7z && ! have 7za; then add_pkg p7zip-full; fi
  if ! have unsquashfs || ! have mksquashfs; then add_pkg squashfs-tools; fi
  if ! have debugfs || ! have mkfs.ext4; then add_pkg e2fsprogs; fi
fi

AVAIL_KB="$(df -Pk "$ROOT" 2>/dev/null | awk 'NR==2 {print $4}')"
MIN_KB=4194304
[ "$NEED_IMAGE" = 1 ] && MIN_KB=8388608
if [ "${AVAIL_KB:-0}" -lt "$MIN_KB" ]; then
  HOST_OK=0
  if [ "$SKIP_IMAGE" = 1 ]; then
    echo "Not enough free disk space: need at least 4 GiB for setup." >&2
  else
    echo "Not enough free disk space: need at least 8 GiB for the Android image." >&2
  fi
fi

if [ -n "${MISSING_PKGS[*]:-}" ]; then HOST_OK=0; fi
if [ "$HOST_OK" != 1 ]; then
  if [ -n "${MISSING_PKGS[*]:-}" ]; then
    printf 'Missing host packages. Install them with:\n  sudo apt install'
    printf ' %s' "${MISSING_PKGS[@]}"
    printf '\n'
  fi
  echo "Fix the host requirements above, then rerun bash scripts/install.sh." >&2
  exit 1
fi

INITIAL_DAEMON=0
INITIAL_LAUNCHER=0
INITIAL_VIEWER=0
image_ready && INITIAL_IMAGE=1 || INITIAL_IMAGE=0
[ -x "$ROOT/build/stacklinuxd" ] && INITIAL_DAEMON=1
[ -x "$ROOT/build/stacklinux-launcher" ] && INITIAL_LAUNCHER=1
if [ -x "$ROOT/build/stacklinux-viewer" ] || [ -x "$ROOT/bin/stacklinux-viewer" ]; then INITIAL_VIEWER=1; fi

if [ "$SKIP_IMAGE" = 1 ]; then
  if [ "$QUIET" = 1 ]; then
    STACKLINUX_SKIP_BUILD=1 bash "$ROOT/scripts/setup.sh" --skip-image >/dev/null
  else
    STACKLINUX_SKIP_BUILD=1 bash "$ROOT/scripts/setup.sh" --skip-image
  fi
else
  if [ "$QUIET" = 1 ]; then
    STACKLINUX_SKIP_BUILD=1 bash "$ROOT/scripts/setup.sh" >/dev/null
  else
    STACKLINUX_SKIP_BUILD=1 bash "$ROOT/scripts/setup.sh"
  fi
fi

if [ "$INITIAL_DAEMON" = 0 ]; then
  if [ "$QUIET" = 1 ]; then make -C daemon >/dev/null; else make -C daemon; fi
fi
if [ "$INITIAL_VIEWER" = 0 ]; then
  mkdir -p "$ROOT/bin" "$ROOT/build"
  VIEWER_CFLAGS=()
  VIEWER_LDFLAGS=()
  VIEWER_XEXT=()
  X11_PREFIX="${STACKLINUX_SYS:-$ROOT/.toolchain/sys}"
  if [ -f "$X11_PREFIX/usr/include/X11/Xlib.h" ]; then
    VIEWER_CFLAGS=(-I"$X11_PREFIX/usr/include")
    VIEWER_LDFLAGS=(-L"$X11_PREFIX/usr/lib/x86_64-linux-gnu")
  fi
  if [ -f "$X11_PREFIX/usr/include/X11/extensions/XShm.h" ] ||
     [ -f /usr/include/X11/extensions/XShm.h ]; then
    VIEWER_XEXT=(-lXext)
  fi
  if [ "$QUIET" = 1 ]; then
    g++ -std=c++17 -O2 "${VIEWER_CFLAGS[@]}" viewer/stacklinux-viewer.cpp \
      "${VIEWER_LDFLAGS[@]}" -lX11 "${VIEWER_XEXT[@]}" -pthread -o build/stacklinux-viewer >/dev/null
  else
    g++ -std=c++17 -O2 "${VIEWER_CFLAGS[@]}" viewer/stacklinux-viewer.cpp \
      "${VIEWER_LDFLAGS[@]}" -lX11 "${VIEWER_XEXT[@]}" -pthread -o build/stacklinux-viewer
  fi
fi
# Keep a copy in bin/ too: older scripts and the daemon look there first.
if [ -x "$ROOT/build/stacklinux-viewer" ]; then
  mkdir -p "$ROOT/bin"
  cp "$ROOT/build/stacklinux-viewer" "$ROOT/bin/stacklinux-viewer"
fi
if [ "$INITIAL_LAUNCHER" = 0 ]; then
  if [ "$QUIET" = 1 ]; then make -C launcher >/dev/null; else make -C launcher; fi
fi

if [ "$QUIET" != 1 ]; then
  printf '\nInstall summary:\n'
  echo "  prepared rootless toolchain and runtime files"
  [ "$INITIAL_DAEMON" = 1 ] && echo "  kept daemon build" || echo "  built daemon"
  [ "$INITIAL_VIEWER" = 1 ] && echo "  kept viewer build" || echo "  built viewer (build/stacklinux-viewer)"
  [ "$INITIAL_LAUNCHER" = 1 ] && echo "  kept launcher build" || echo "  built launcher"
  if [ "$SKIP_IMAGE" = 1 ]; then
    echo "  skipped Android image (--skip-image)"
  elif [ "$INITIAL_IMAGE" = 1 ]; then
    echo "  kept existing Android image"
  else
    echo "  prepared Android image"
  fi
  if image_ready; then
    echo "Next command: bash scripts/beta-demo.sh"
  else
    echo "Next command: build/stacklinux-launcher"
  fi
fi
