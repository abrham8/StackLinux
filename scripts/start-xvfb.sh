#!/bin/bash
# Start a virtual X display (Xvfb) from the userspace toolchain.
# Xvfb calls "sh -c /usr/bin/xkbcomp"; inside a private mount namespace we map
# /usr/bin to a small helper dir (sh + xkbcomp) and /usr/share to the toolchain
# share dir (X11/xkb data). No root is needed: user namespaces are used.
# Usage: scripts/start-xvfb.sh [:display] [WxHxD]
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/.toolchain/env.sh"
DISP="${1:-:99}"
GEOM="${2:-1280x900x24}"
NUM="${DISP#:}"
if [ -S "/tmp/.X11-unix/X$NUM" ]; then
  echo "Xvfb already running on $DISP"
  exit 0
fi
mkdir -p "$ROOT/data/xbin" "$ROOT/data/xkbtmp/xkb"
cp -f "$(command -v dash || echo /bin/sh)" "$ROOT/data/xbin/sh"
if [ ! -x "$ROOT/data/xbin/xkbcomp" ]; then
  if [ -x "$STACKLINUX_SYS/usr/bin/xkbcomp" ]; then
    cp -fL "$STACKLINUX_SYS/usr/bin/xkbcomp" "$ROOT/data/xbin/xkbcomp"
  elif command -v xkbcomp >/dev/null 2>&1; then
    cp -fL "$(command -v xkbcomp)" "$ROOT/data/xbin/xkbcomp"
  else
    echo "xkbcomp not found; run bash scripts/setup.sh again, or install x11-xkb-utils." >&2
    exit 1
  fi
fi
[ -x /tmp/slmount ] || { cp "$(command -v mount)" /tmp/slmount && chmod +x /tmp/slmount; }
unshare -Ur -m sh -c '
  /tmp/slmount --bind "'"$STACKLINUX_SYS"'/usr/share" /usr/share &&
  /tmp/slmount --bind "'"$ROOT"'/data/xkbtmp" /var/lib &&
  /tmp/slmount --bind "'"$ROOT"'/data/xbin" /usr/bin &&
  exec "'"$STACKLINUX_SYS"'/usr/bin/Xvfb" '"$DISP"' -screen 0 '"$GEOM"' -nolisten tcp -xkbdir "'"$STACKLINUX_SYS"'/usr/share/X11/xkb"
' > "$ROOT/logs/xvfb.log" 2>&1 &
for i in $(seq 1 40); do
  [ -S "/tmp/.X11-unix/X$NUM" ] && { echo "Xvfb up on $DISP (pid $!)"; exit 0; }
  sleep 0.25
done
echo "Xvfb failed to start; see logs/xvfb.log" >&2
tail -5 "$ROOT/logs/xvfb.log" >&2
exit 1
