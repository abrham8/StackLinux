#!/bin/bash
# Check that a running StackLinux guest is ready to run arm64 (ARM-only) apps
# through Houdini. It reads the guest state with adb and prints OK or FAIL for
# each item. Exit code 1 means at least one item failed.
#
# The adb serial comes from the daemon (the instance adb_port) or from
# ANDROID_SERIAL, so the script works the same on a normal desktop and in CI.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

PORT="${SL_PORT:-19400}"
API="http://127.0.0.1:$PORT"
INSTANCE="${SL_INSTANCE:-}"
SERIAL="${ANDROID_SERIAL:-}"
DRY_RUN=0
FAILS=0

usage() {
  cat <<'EOF'
Usage: bash scripts/check-arm64.sh [options]

Checks that the guest of a running instance can run arm64 apps with Houdini.
It asks the daemon for the instance adb port, or uses ANDROID_SERIAL.

Options:
  --instance ID   instance to check (default: the first instance the daemon lists)
  --serial SERIAL adb serial to use, such as 127.0.0.1:15557 (default: from the daemon)
  --port N        daemon HTTP port (default: 19400, or SL_PORT)
  --dry-run       print what the check would do, change nothing, need no device
  -h, --help      show this text

Checks:
  1. guest abilist64 contains arm64-v8a
  2. ro.dalvik.vm.native.bridge is set
  3. the Houdini files are in the guest
  4. the binfmt_misc entries arm64_dyn and arm64_exe are registered
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --instance) INSTANCE="${2:-}"; shift 2 ;;
    --instance=*) INSTANCE="${1#*=}"; shift ;;
    --serial) SERIAL="${2:-}"; shift 2 ;;
    --serial=*) SERIAL="${1#*=}"; shift ;;
    --port) PORT="${2:-}"; shift 2 ;;
    --port=*) PORT="${1#*=}"; shift ;;
    --dry-run) DRY_RUN=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
done

if [[ ! "$PORT" =~ ^[0-9]+$ ]] || (( 10#$PORT < 1 || 10#$PORT > 65535 )); then
  echo "Daemon port must be a number from 1 to 65535." >&2
  exit 2
fi

API="http://127.0.0.1:$PORT"

if [ "$DRY_RUN" -eq 1 ]; then
  cat <<'EOF'
Dry run; no device will be touched.
Would ask the daemon for the instance adb port, then run these adb checks:
  OK/FAIL  guest abilist64 contains arm64-v8a  (getprop ro.product.cpu.abilist64)
  OK/FAIL  ro.dalvik.vm.native.bridge is set  (expect libhoudini.so)
  OK/FAIL  Houdini files in the guest  (/system/lib64/libhoudini.so, /system/lib/libhoudini.so, /system/bin/houdini64, /system/bin/houdini)
  OK/FAIL  binfmt_misc entries  (/proc/sys/fs/binfmt_misc/arm64_dyn, /proc/sys/fs/binfmt_misc/arm64_exe)
Exit code 1 when any check fails.
EOF
  exit 0
fi

ok() { printf 'OK: %s\n' "$*"; }
no() { printf 'FAIL: %s\n' "$*" >&2; FAILS=$((FAILS + 1)); }
warn() { printf 'WARN: %s\n' "$*"; }

if ! command -v adb >/dev/null 2>&1; then
  echo "adb is required. Install the Android platform tools and put adb on PATH." >&2
  exit 2
fi

if [ -z "$SERIAL" ]; then
  command -v curl >/dev/null 2>&1 || {
    echo "curl is required to ask the daemon for the adb port; install it or set ANDROID_SERIAL." >&2
    exit 2
  }
  if ! curl -fsS -m 3 "$API/api/status" >/dev/null 2>&1; then
    echo "The StackLinux daemon is not running on port $PORT. Start it, or set ANDROID_SERIAL." >&2
    exit 2
  fi
  if [ -z "$INSTANCE" ]; then
    if ! INSTANCE="$(curl -fsS -m 5 "$API/api/instances" |
        python3 -c 'import json,sys; d=json.load(sys.stdin).get("instances") or []; print(d[0]["id"] if d else "")' 2>/dev/null)"; then
      echo "Could not read the instance list from the daemon." >&2
      exit 2
    fi
    if [ -z "$INSTANCE" ]; then
      echo "The daemon has no instances. Create and start one, or use --instance ID." >&2
      exit 2
    fi
  fi
  if ! SERIAL="$(curl -fsS -m 5 "$API/api/instances/$INSTANCE" |
      python3 -c 'import json,sys; i=json.load(sys.stdin)["instance"]; print(i.get("serial") or "127.0.0.1:%d" % i.get("adb_port", 15557))' 2>/dev/null)"; then
    echo "Could not read instance '$INSTANCE' from the daemon." >&2
    exit 2
  fi
fi

echo "Checking guest $SERIAL (instance: ${INSTANCE:-from serial})"

g() { timeout 25 adb -s "$SERIAL" shell getprop "$1" 2>/dev/null | tr -d '\r' | head -1 || true; }

if ! timeout 25 adb -s "$SERIAL" wait-for-device 2>/dev/null; then
  no "guest $SERIAL is not reachable with adb (is the instance started and booted?)"
  echo "arm64 check: $FAILS failure(s)." >&2
  exit 1
fi

# 1. abilist64 must list arm64-v8a.
ABILIST64="$(g ro.product.cpu.abilist64)"
if [ -z "$ABILIST64" ]; then
  ABILIST64="$(g ro.product.cpu.abilist | tr ',' '\n' | grep -x 'arm64-v8a' || true)"
fi
if printf '%s\n' "$ABILIST64" | grep -q 'arm64-v8a'; then
  ok "abilist64 contains arm64-v8a ($ABILIST64)"
else
  no "abilist64 does not contain arm64-v8a (got: ${ABILIST64:-empty}); run bash scripts/install-houdini.sh --abi arm64"
fi

# 2. The native bridge property must be set.
BRIDGE="$(g ro.dalvik.vm.native.bridge)"
if [ -n "$BRIDGE" ]; then
  ok "ro.dalvik.vm.native.bridge is set to $BRIDGE"
  if [ "$BRIDGE" != "libhoudini.so" ]; then
    printf 'NOTE: expected libhoudini.so. Another bridge is set, so ARM apps may not use Houdini.\n'
  fi
else
  no "ro.dalvik.vm.native.bridge is empty; run bash scripts/install-houdini.sh"
fi

# 3. The Houdini files must be in the guest.
MISSING=""
for f in /system/lib64/libhoudini.so /system/lib/libhoudini.so /system/bin/houdini64 /system/bin/houdini; do
  if ! timeout 25 adb -s "$SERIAL" shell "[ -e $f ]" 2>/dev/null; then
    MISSING="$MISSING $f"
  fi
done
if [ -z "$MISSING" ]; then
  ok "Houdini files are in the guest (libhoudini.so, houdini, houdini64)"
else
  no "Houdini files are missing in the guest:$MISSING"
fi

# 4. The binfmt_misc entries must be registered (the boot rc adds them with
# enable_nativebridge). Houdini registers arm64_dyn/arm64_exe for 64-bit ARM
# code and arm_dyn/arm_exe for 32-bit ARM code.
BINFMT="$(timeout 25 adb -s "$SERIAL" shell ls /proc/sys/fs/binfmt_misc 2>/dev/null | tr -d '\r' || true)"
if printf '%s\n' "$BINFMT" | grep -qx 'arm64_dyn' && printf '%s\n' "$BINFMT" | grep -qx 'arm64_exe'; then
  ok "binfmt_misc entries arm64_dyn and arm64_exe are registered"
else
  no "binfmt_misc entries arm64_dyn and arm64_exe are not both registered; reboot the guest, then check /system/etc/init/stacklinux-houdini.rc"
fi
if printf '%s\n' "$BINFMT" | grep -qx 'arm_dyn'; then
  ok "binfmt_misc entry arm_dyn is registered (32-bit ARM code)"
else
  warn "binfmt_misc entry arm_dyn is missing, so 32-bit ARM code will not run"
fi

if [ "$FAILS" -gt 0 ]; then
  echo "arm64 check: $FAILS failure(s)." >&2
  exit 1
fi
echo "arm64 check: all checks passed."
