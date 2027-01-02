#!/bin/bash
# StackLinux host check: says what this Linux machine can run, before you start.
#
#   bash scripts/check-host.sh          # human report
#   bash scripts/check-host.sh --quiet  # only the FAIL/WARN lines and the verdict
#   bash scripts/check-host.sh --json   # one JSON object, for scripts and tooling
#
# Exit code: 0 when the QEMU demo can run (fast or slow), 1 when it cannot.
#
# It looks at the pieces StackLinux needs and prints one line each:
#   [ OK ]  present and usable
#   [WARN]  missing, the demo still runs but slower or with fewer features
#   [FAIL]  missing, the QEMU demo cannot start without it
# Nothing here installs or changes anything. scripts/setup.sh does the install.
#
# The JSON object has this shape (details are the old indented note lines):
#   {"machine": {...}, "checks": [{"level": "OK", "text": "...",
#    "detail": ["..."]}], "counts": {...}, "verdict": ["...", "..."]}
# A report tool can read it without guessing at the printed layout.

set -uo pipefail

QUIET=0
JSON=0
for arg in "$@"; do
  case "$arg" in
    --quiet) QUIET=1 ;;
    --json)  JSON=1; QUIET=1 ;;
    -h|--help)
      sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      printf 'unknown option: %s\n' "$arg" >&2
      printf 'usage: bash scripts/check-host.sh [--quiet|--json]\n' >&2
      exit 2
      ;;
  esac
done

OK=0
WARN=0
FAIL=0
FAST=0          # count of things that make the fast path possible
FAST_NEED=0     # things needed for Waydroid / container fast mode

# In JSON mode nothing goes to stdout until the end, so the report stays valid.
declare -a J_LEVEL=() J_TEXT=() J_DETAIL=()

say() { [ "$JSON" = 1 ] || printf '%s\n' "$*"; }

line() { # line <level> <text>
  case "$1" in
    OK)   OK=$((OK + 1)) ;;
    WARN) WARN=$((WARN + 1)) ;;
    FAIL) FAIL=$((FAIL + 1)) ;;
  esac
  if [ "$JSON" = 1 ]; then
    J_LEVEL+=("$1")
    J_TEXT+=("$2")
    J_DETAIL+=("")
  else
    if [ "$QUIET" = 1 ] && [ "$1" = OK ]; then return 0; fi
    printf '[%4s] %s\n' "$1" "$2"
  fi
}

have() { command -v "$1" >/dev/null 2>&1; }
has_mod() { grep -q "^$1 " /proc/modules 2>/dev/null || grep -q "^$1$" /proc/modules 2>/dev/null; }
note() {
  if [ "$JSON" = 1 ]; then
    local i=$(( ${#J_DETAIL[@]} - 1 ))
    if [ "$i" -ge 0 ]; then
      if [ -n "${J_DETAIL[$i]}" ]; then
        J_DETAIL[$i]="${J_DETAIL[$i]}"$'\n'"$*"
      else
        J_DETAIL[$i]="$*"
      fi
    fi
    return 0
  fi
  [ "$QUIET" = 1 ] || printf '        %s\n' "$*"
}

KERNEL="$(uname -srm)"
DISTRO="$( (grep -m1 '^PRETTY_NAME=' /etc/os-release 2>/dev/null || echo PRETTY_NAME=unknown) | cut -d= -f2- | tr -d '"')"
MEM_MB=$(awk '/MemTotal/ {printf "%d", $2/1024}' /proc/meminfo 2>/dev/null || echo 0)
CPU=$(awk -F: '/model name/ {gsub(/^ +/,"",$2); print $2; exit}' /proc/cpuinfo 2>/dev/null || echo unknown)

if [ "$QUIET" = 1 ]; then
  :
else
  printf '\nStackLinux host check\n=====================\n\n'
  printf 'kernel   %s\n' "$KERNEL"
  printf 'distro   %s\n' "$DISTRO"
  printf 'memory   %s MB\n' "$MEM_MB"
  printf 'cpu      %s\n' "$CPU"
  printf '\n'
fi

say 'Checks'
say '------'

# ---------------------------------------------------------------- KVM
if [ -w /dev/kvm ]; then
  line OK "KVM present (/dev/kvm)"
  FAST=$((FAST + 1))
  note "CPU acceleration works, the guest runs close to native speed."
else
  line WARN "no usable /dev/kvm, QEMU falls back to software (TCG, very slow)"
  note "Fix: load kvm_intel or kvm_amd, and add your user to the kvm group."
fi

# ---------------------------------------------------------------- GPU
if [ -e /dev/dri/renderD128 ]; then
  line OK "GPU render node present (/dev/dri/renderD128)"
  FAST=$((FAST + 1))
  note "The viewer can use virtio-vga-gl with host GPU rendering."
else
  line WARN "no /dev/dri/renderD128, the viewer uses a software display"
  note "Fix: install the GPU driver for your card (mesa on Intel or AMD)."
fi

# ---------------------------------------------------------------- X11
if [ -n "${DISPLAY:-}" ] && have xdotool; then
  line OK "X11 display $DISPLAY and xdotool present (real desktop windows)"
elif [ -n "${DISPLAY:-}" ]; then
  line WARN "X11 display $DISPLAY, but xdotool is missing"
  note "Fix: install xdotool, it sends mouse and key input to game windows."
elif have Xvfb; then
  line WARN "no DISPLAY, but Xvfb is present (the demo shows a window on a virtual screen)"
  note "Fix: run StackLinux from your desktop session for real windows."
else
  line FAIL "no DISPLAY and no Xvfb, the viewer has nowhere to draw"
  note "Fix: run from a desktop session, or install xvfb."
fi

# ---------------------------------------------------------------- build tools
MISSING_BUILD=""
for t in make g++ cc pkg-config; do
  have "$t" || MISSING_BUILD="$MISSING_BUILD $t"
done
if [ -z "$MISSING_BUILD" ]; then
  line OK "build tools present (make, g++, cc, pkg-config)"
else
  line FAIL "build tools missing:$MISSING_BUILD"
  note "Fix: install build-essential."
fi
if [ -f /usr/include/X11/Xlib.h ] || [ -f "${STACKLINUX_SYS:-/nonexistent}/usr/include/X11/Xlib.h" ]; then
  line OK "X11 headers present (viewer and launcher can build)"
else
  line FAIL "X11 headers missing, viewer and launcher cannot build"
  note "Fix: install libx11-dev and libxext-dev."
fi
if have pkg-config && pkg-config --exists xft; then
  line OK "Xft and fontconfig development files present (launcher uses smooth text)"
else
  line WARN "Xft/fontconfig development files missing, launcher uses core X11 text"
  note "Fix: install libxft-dev and libfontconfig1-dev for smooth launcher text."
fi

# ---------------------------------------------------------------- image tools
for t in 7z mksquashfs python3; do
  have "$t" && continue
  line WARN "$t missing (needed by scripts/setup.sh for the Android image)"
  note "Fix: install p7zip-full, squashfs-tools and python3."
done
if have curl; then
  line OK "curl present (needed to download setup files and call the daemon API)"
else
  line FAIL "curl missing, setup and scripts/add-app.sh cannot download or call the API"
  note "Fix: sudo apt install curl."
fi

# ---------------------------------------------------------------- display stream
if have ffmpeg; then
  line OK "ffmpeg present (real-time scrcpy H.264 stream decode)"
  if [ -e /dev/dri/renderD128 ] && ffmpeg -hide_banner -hwaccels 2>/dev/null | grep -qx 'vaapi'; then
    line OK "ffmpeg VAAPI decode available (/dev/dri/renderD128)"
  fi
else
  line WARN "ffmpeg missing, display uses the slower screencap fallback (about 10 fps at 800x600)"
  note "Fix: install ffmpeg (no libavcodec headers are needed; the daemon falls back cleanly)."
fi

# ---------------------------------------------------------------- disk
avail_kb=$(df -Pk "${SL_ROOT:-.}" 2>/dev/null | awk 'NR==2 {print $4}')
avail_gb=$(( ${avail_kb:-0} / 1024 / 1024 ))
if [ "$avail_gb" -ge 8 ]; then
  line OK "${avail_gb} GB free disk (image and instances need about 8 GB)"
elif [ "$avail_gb" -ge 4 ]; then
  line WARN "only ${avail_gb} GB free disk, tight for the Android image"
else
  line FAIL "only ${avail_gb} GB free disk, not enough for the image"
fi

# ---------------------------------------------------------------- container fast mode
say ''
say 'Fast mode (Waydroid / containers)'
say '---------------------------------'

if [ -e /dev/binder ] || [ -e /dev/binderfs/binder ]; then
  line OK "Android binder device present (/dev/binder)"
  FAST_NEED=$((FAST_NEED + 1))
elif has_mod binder_linux || has_mod binder; then
  line WARN "binder module loaded, but no /dev/binder node"
  note "Fix: mount binderfs: mkdir -p /dev/binderfs && mount -t binder binder /dev/binderfs"
else
  line WARN "no binder driver, Waydroid cannot start"
  note "Fix: modprobe binder_linux (kernel 5.7 or newer has it)."
fi

have lxc-start && { line OK "lxc-start present"; FAST_NEED=$((FAST_NEED + 1)); } \
  || line WARN "lxc-start missing, Waydroid cannot start"
have waydroid && { line OK "waydroid present"; FAST_NEED=$((FAST_NEED + 1)); } \
  || line WARN "waydroid missing, install it for fast mode"

if have waydroid && [ "$(id -u)" = 0 ]; then
  st=$(waydroid status 2>&1 | head -3)
  if printf '%s' "$st" | grep -qi 'Session:.*RUNNING'; then
    line OK "a Waydroid session is already running"
  else
    note "waydroid status: $(printf '%s' "$st" | tr '\n' ' ')"
  fi
fi

# ---------------------------------------------------------------- verdict
say ''
say 'Verdict'
say '-------'
if [ "$FAIL" -gt 0 ]; then
  VERDICT=("The QEMU demo cannot start yet: fix the $FAIL FAIL line(s) above, then run this again.")
  CODE=1
else
  if [ "$FAST" -ge 2 ]; then
    V1="QEMU mode is ready, and this host has the pieces for fast acceleration (KVM and GPU)."
  else
    V1="QEMU mode is ready, but it will be slow: KVM or a GPU render node is missing."
  fi
  if [ "$FAST_NEED" -ge 3 ]; then
    V2="Waydroid fast mode is ready: binder, lxc and waydroid are all present."
  else
    V2="Waydroid fast mode is not ready yet ($FAST_NEED of 3 pieces); QEMU mode still works."
  fi
  VERDICT=("$V1" "$V2" "Run bash scripts/setup.sh, then bash scripts/beta-demo.sh.")
  CODE=0
fi

if [ "$JSON" = 1 ]; then
  python3 - "$KERNEL" "$DISTRO" "$MEM_MB" "$CPU" "$OK" "$WARN" "$FAIL" "$FAST" "$FAST_NEED" "$CODE" \
    "${#J_TEXT[@]}" "${J_LEVEL[@]}" "${J_TEXT[@]}" "${J_DETAIL[@]}" "${VERDICT[@]}" <<'PY'
import json, sys

a = sys.argv[1:]
kernel, distro, mem, cpu, ok, warn, fail, fast, fast_need, code = a[:10]
n = int(a[10])
levels = a[11:11 + n]
texts = a[11 + n:11 + 2 * n]
details = a[11 + 2 * n:11 + 3 * n]
verdict = a[11 + 3 * n:]

def detail_list(raw):
    return [d for d in raw.split("\n") if d.strip()] if raw and raw.strip() else []

checks = [
    {"level": levels[i], "text": texts[i], "detail": detail_list(details[i])}
    for i in range(n)
]
doc = {
    "machine": {
        "kernel": kernel,
        "distro": distro,
        "memory_mb": int(mem),
        "cpu": cpu,
    },
    "checks": checks,
    "counts": {
        "ok": int(ok),
        "warn": int(warn),
        "fail": int(fail),
        "fast": int(fast),
        "fast_need": int(fast_need),
    },
    "verdict": verdict,
}
print(json.dumps(doc, indent=2))
PY
  exit "$CODE"
fi

for v in "${VERDICT[@]}"; do
  printf '%s\n' "$v"
done
exit "$CODE"
