#!/bin/bash
# StackLinux beta demo: boot instance "beta", launch one app and open its window.
#
#   scripts/beta-demo.sh [package]          (default: com.android.settings)
#
# Environment overrides:
#   SL_PORT (19400)  SL_DISPLAY (stream|screencap)  SL_CPUS  SL_MEM  SL_RENDERER (auto|virgl|virtio|software)
#   For the X display, use DISPLAY (SL_DISPLAY=:99 is still accepted when it is not stream|screencap).
#
# Speed depends on the host:
#   /dev/kvm            -> hardware CPU acceleration (KVM)
#   /dev/dri/renderD128 -> host GPU (virtio-vga-gl)
# Without them the demo still runs, with a clear warning, on software emulation.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/.toolchain/env.sh"
PORT="${SL_PORT:-19400}"
case "${SL_DISPLAY:-}" in
  stream|screencap) DISP="${DISPLAY:-:99}" ;;
  "") DISP=":99" ;;
  *) DISP="$SL_DISPLAY" ;;
esac
PKG="${1:-com.android.settings}"
export SL_HOME="${SL_HOME:-$ROOT/data}"
API="http://127.0.0.1:$PORT"
mkdir -p "$ROOT/logs" "$SL_HOME"

warn() { printf 'WARNING: %s\n' "$*" >&2; }

# ---------------------------------------------------------------- host checks
HAVE_KVM=0
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then HAVE_KVM=1; fi
HAVE_GPU=0
if [ -e /dev/dri/renderD128 ]; then HAVE_GPU=1; fi

if [ "$HAVE_KVM" = 1 ]; then
  echo "[host] /dev/kvm found: CPU acceleration uses KVM."
else
  warn "no usable /dev/kvm: QEMU will use software CPU emulation (TCG)."
  warn "Android boot takes about 2-3 minutes and the display runs at a few frames per minute."
  warn "For real use, run on a Linux host with KVM enabled (kvm_intel or kvm_amd module loaded)."
fi
if [ "$HAVE_GPU" = 1 ]; then
  echo "[host] GPU render node /dev/dri/renderD128 found: guest uses virtio-vga-gl."
else
  warn "no GPU render node /dev/dri/renderD128: guest uses the software 2D adapter (vmware-svga)."
  warn "Add a GPU driver and render node (for example Mesa) for GPU display, or pass SL_RENDERER=software."
fi

HOST_CPUS="$(nproc 2>/dev/null || echo 2)"
DEF_CPUS="$HOST_CPUS"
[ "$DEF_CPUS" -gt 4 ] && DEF_CPUS=4
[ "$DEF_CPUS" -lt 2 ] && DEF_CPUS=2
MEM_MB="$(awk '/MemTotal/ {printf "%d", $2/1024}' /proc/meminfo 2>/dev/null || echo 4096)"
DEF_MEM=3072
if [ "$MEM_MB" -ge 7000 ]; then DEF_MEM=4096; elif [ "$MEM_MB" -lt 4000 ]; then DEF_MEM=2048; fi
CPUS="${SL_CPUS:-$DEF_CPUS}"
MEM="${SL_MEM:-$DEF_MEM}"
RENDERER="${SL_RENDERER:-auto}"

# ---------------------------------------------------------------- daemon
if ! curl -s -m 2 "$API/api/status" >/dev/null 2>&1; then
  (STACKLINUXD_BIN="$ROOT/build/stacklinuxd" nohup bash "$ROOT/bin/stacklinuxd" --port "$PORT" --home "$SL_HOME" >> "$ROOT/logs/daemon.out" 2>&1 &)
  for _ in $(seq 1 30); do curl -s -m 2 "$API/api/status" >/dev/null 2>&1 && break; sleep 0.5; done
  curl -s -m 2 "$API/api/status" >/dev/null 2>&1 || { echo "daemon did not start; see logs/daemon.out" >&2; exit 1; }
fi

# ---------------------------------------------------------------- instance
if ! curl -s -m 5 "$API/api/instances/beta" | grep -q '"ok":true'; then
  curl -s -m 10 -X POST "$API/api/instances" \
    -d "{\"id\":\"beta\",\"name\":\"Beta\",\"cpus\":$CPUS,\"mem_mb\":$MEM,\"renderer\":\"$RENDERER\"}" >/dev/null
else
  curl -s -m 10 -X POST "$API/api/instances/beta/config" \
    -d "{\"renderer\":\"$RENDERER\"}" >/dev/null
fi

echo "[beta] starting instance ..."
curl -s -m 10 -X POST "$API/api/instances/beta/start" >/dev/null
LAST=""
for i in $(seq 1 240); do
  STATE_JSON="$(curl -s -m 5 "$API/api/instances/beta")"
  st="$(printf '%s' "$STATE_JSON" | python3 -c 'import json,sys; print(json.load(sys.stdin)["instance"]["state"])' 2>/dev/null)"
  if [ "$st" != "$LAST" ] && [ -n "$st" ]; then
    echo "[beta] state: $st"
    LAST="$st"
  fi
  [ "$st" = "online" ] && break
  case "$st" in
    error|offline) printf '%s' "$STATE_JSON" | python3 -c 'import json,sys; d=json.load(sys.stdin)["instance"]; print("instance failed:", d.get("error"))' 2>/dev/null; exit 1 ;;
  esac
  sleep 5
done
[ "$LAST" = "online" ] || { echo "[beta] timeout waiting for online state" >&2; exit 1; }

for _ in $(seq 1 15); do
  IM="$(curl -s -m 5 "$API/api/instances/beta" | python3 -c 'import json,sys; print(json.load(sys.stdin)["instance"].get("input_mode","none"))' 2>/dev/null)"
  [ "$IM" != "none" ] && break
  sleep 2
done
curl -s -m 5 "$API/api/instances/beta" | python3 -c '
import json,sys
d=json.load(sys.stdin)["instance"]
print("[beta] online: boot %.1fs, %s vCPU, %d MB, accel=%s, gpu=%s, screen %dx%d, input=%s" % (
    d.get("boot_ms",0)/1000.0, d.get("cpus",0), d.get("mem_mb",0), d.get("accel","?"), d.get("gpu","?"),
    d.get("width",0), d.get("height",0), d.get("input_mode","?")))
'

echo "[beta] launching $PKG ..."
curl -s -m 90 -X POST "$API/api/instances/beta/launch" -d "{\"package\":\"$PKG\"}" | \
  python3 -c 'import json,sys; d=json.load(sys.stdin); print("[beta] launch ok:", d.get("ok"))'

# ---------------------------------------------------------------- host window
if [ -n "${DISPLAY:-}" ] && [ -S "/tmp/.X11-unix/X${DISPLAY#:}" ]; then
  echo "[host] using existing X display $DISPLAY"
else
  echo "[host] no X display found: starting Xvfb on $DISP (software virtual display)."
  warn "start the viewer from a desktop session for a real on-screen window: DISPLAY=:0 build/stacklinux-viewer --instance beta --port $PORT"
  bash "$ROOT/scripts/start-xvfb.sh" "$DISP" 1024x768x24 || exit 1
  export DISPLAY="$DISP"
fi
echo "[beta] opening host window on $DISPLAY ..."
DISPLAY="$DISPLAY" nohup "$ROOT/build/stacklinux-viewer" --instance beta --host 127.0.0.1 --port "$PORT" \
  --package "$PKG" \
  --title "StackLinux - Beta" > "$ROOT/logs/viewer.log" 2>&1 &
echo "[beta] viewer pid $!"
sleep 2
echo
echo "API:        $API/api/instances/beta"
echo "screenshot: curl -s -o shot.png '$API/api/instances/beta/frame?format=png'"
echo "stop:       curl -s -X POST '$API/api/instances/beta/stop'"
