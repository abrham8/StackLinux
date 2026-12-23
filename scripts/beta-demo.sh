#!/bin/bash
# StackLinux beta demo: start the daemon, boot instance "beta", launch one app
# and open its window on the host X display.
#
#   scripts/beta-demo.sh [package]     (default: com.android.settings)
#   SL_PORT=19401 SL_DISPLAY=:99 scripts/beta-demo.sh
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/.toolchain/env.sh"
PORT="${SL_PORT:-19400}"
DISP="${SL_DISPLAY:-:99}"
PKG="${1:-com.android.settings}"
export SL_HOME="${SL_HOME:-$ROOT/data}"
API="http://127.0.0.1:$PORT"
mkdir -p "$ROOT/logs" "$SL_HOME"

if ! curl -s -m 2 "$API/api/status" >/dev/null 2>&1; then
  (STACKLINUXD_BIN="$ROOT/build/stacklinuxd" nohup "$ROOT/bin/stacklinuxd" --port "$PORT" --home "$SL_HOME" >> "$ROOT/logs/daemon.out" 2>&1 &)
  for _ in $(seq 1 30); do curl -s -m 2 "$API/api/status" >/dev/null 2>&1 && break; sleep 0.5; done
  curl -s -m 2 "$API/api/status" >/dev/null 2>&1 || { echo "daemon did not start; see logs/daemon.out" >&2; exit 1; }
fi

if ! curl -s -m 5 "$API/api/instances/beta" | grep -q '"ok":true'; then
  curl -s -m 10 -X POST "$API/api/instances" -d '{"id":"beta","name":"Beta","cpus":4,"mem_mb":3072}' >/dev/null
fi

echo "starting instance beta ..."
curl -s -m 10 -X POST "$API/api/instances/beta/start" >/dev/null
for i in $(seq 1 240); do
  st="$(curl -s -m 5 "$API/api/instances/beta" | python3 -c 'import json,sys; print(json.load(sys.stdin)["instance"]["state"])' 2>/dev/null)"
  [ "$st" = "online" ] && break
  [ "$i" = "240" ] && { echo "instance did not come online (state=$st)" >&2; exit 1; }
  sleep 5
done
echo "instance online"

echo "launching $PKG ..."
curl -s -m 90 -X POST "$API/api/instances/beta/launch" -d "{\"package\":\"$PKG\"}" | python3 -c 'import json,sys; d=json.load(sys.stdin); print("launch ok:", d.get("ok"))'

# Virtual X display when no desktop session is present.
if [ -z "${DISPLAY:-}" ] || [ ! -S "/tmp/.X11-unix/X${DISP#:}" ]; then
  bash "$ROOT/scripts/start-xvfb.sh" "$DISP" 1024x768x24 || exit 1
fi
echo "opening host window on $DISP ..."
DISPLAY="$DISP" nohup "$ROOT/build/stacklinux-viewer" --instance beta --host 127.0.0.1 --port "$PORT" \
  --title "StackLinux - Beta" > "$ROOT/logs/viewer.log" 2>&1 &
sleep 3
echo "viewer pid $!"
echo "screenshot: curl -s -o shot.png '$API/api/instances/beta/frame?format=png'"
