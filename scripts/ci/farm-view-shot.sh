#!/usr/bin/env bash
# Farm view screen check.
#
# Boot check 214 proved that farm mode starts, streams and stops two instances.
# It never looked at the Farm view itself, because that is a launcher window and
# the boot check only sees the daemon. This script opens the real launcher on
# the Farm view against the mock daemon in scripts/ci/mock-farm-server.py, takes
# a picture of the window, and checks that the picture really holds the view:
# many colours, the accent green, and a live thumbnail area.
#
# If the launcher fails to log in to the daemon, cannot draw, or draws an empty
# screen, this script exits 1.
#
# Environment:
#   DISPLAY        the X display to use (needed, e.g. :99 from Xvfb)
#   SL_PORT        daemon port for the mock (default 19477)
#   SL_SHOT        output picture path (default logs/farm-view.png)
#   SL_LAUNCHER    launcher binary (default build/stacklinux-launcher)
#
# Exit codes: 0 pass, 1 a check failed.

set -u

PORT="${SL_PORT:-19477}"
SHOT="${SL_SHOT:-logs/farm-view.png}"
LAUNCHER="${SL_LAUNCHER:-build/stacklinux-launcher}"
URL="http://127.0.0.1:${PORT}"

mkdir -p logs "$(dirname "$SHOT")"
LOG="logs/farm-view.log"
: > "$LOG"

say() { echo "$*" | tee -a "$LOG"; }
fail() { say "FAIL: $*"; exit 1; }

[ -n "${DISPLAY:-}" ] || fail "DISPLAY is not set; start Xvfb first"
[ -x "$LAUNCHER" ] || fail "$LAUNCHER is missing; run make -C launcher"
command -v xwd > /dev/null || fail "xwd is missing (apt-get install x11-apps)"
command -v convert > /dev/null || fail "convert is missing (apt-get install imagemagick)"

say "farm view check: display $DISPLAY, mock daemon on port $PORT"

python3 scripts/ci/mock-farm-server.py --port "$PORT" --count 4 >> "$LOG" 2>&1 &
MOCK_PID=$!
LAUNCHER_PID=""
cleanup() {
  [ -n "$LAUNCHER_PID" ] && kill "$LAUNCHER_PID" 2>/dev/null
  kill "$MOCK_PID" 2>/dev/null
  wait 2>/dev/null
}
trap cleanup EXIT

for _ in $(seq 1 20); do
  curl -fsS -m 2 "$URL/api/farm" > /dev/null 2>&1 && break
  sleep 0.3
done
curl -fsS -m 2 "$URL/api/farm" > /dev/null 2>&1 || fail "mock daemon did not answer on $URL"

"$LAUNCHER" --host 127.0.0.1 --port "$PORT" --view farm >> "$LOG" 2>&1 &
LAUNCHER_PID=$!

WID=""
for _ in $(seq 1 40); do
  WID="$(xdotool search --name "StackLinux Launcher" 2>/dev/null | head -1)"
  [ -n "$WID" ] && break
  kill -0 "$LAUNCHER_PID" 2>/dev/null || fail "the launcher exited early; see $LOG"
  sleep 0.25
done
[ -n "$WID" ] || fail "the launcher window did not appear"

# The view refreshes the instance list every 2 s and the thumbnails every 1 s,
# so wait a little longer than that before the picture.
sleep 5

XWD="logs/farm-view.xwd"
if ! xwd -silent -id "$WID" -out "$XWD" >> "$LOG" 2>&1; then
  xwd -root -display "$DISPLAY" -silent -out "$XWD" >> "$LOG" 2>&1 || fail "xwd could not read the screen"
fi
[ -s "$XWD" ] || fail "xwd wrote no data"
convert "$XWD" "$SHOT" >> "$LOG" 2>&1 || fail "convert could not read the xwd file"
rm -f "$XWD"
[ -s "$SHOT" ] || fail "the picture was not written"

say "picture: $SHOT ($(identify -format '%wx%h' "$SHOT" 2>/dev/null))"

# 1. A real drawing has many colours; a blank window has one or two.
COLOURS="$(identify -format '%k' "$SHOT" 2>/dev/null || echo 0)"
say "colours: $COLOURS"
[ "${COLOURS:-0}" -gt 200 ] || fail "the window looks blank ($COLOURS colours)"

# 2. The accent green (#3ddc84) is used by the farm buttons and the running
# dots, so it must be there. Turn everything that is not near the green black,
# then read the mean brightness: green pixels average about 0.54.
GREEN="$(convert "$SHOT" -fuzz 8% -fill black +opaque '#3ddc84' -colorspace gray \
          -format '%[fx:mean]' info: 2>/dev/null || echo 0)"
say "accent mean: $GREEN"
awk -v m="${GREEN:-0}" 'BEGIN { exit !(m > 0.0008) }' || fail "no accent green in the view"

# 3. Each farm tile holds a 160x120 live thumbnail full of saturated colour.
# Two thumbnails alone cover about 3.7% of the window, while text and the green
# buttons stay far under that, so a high share of saturated pixels means the
# previews were drawn and not just the empty "Waiting for frame" text.
SATURATED="$(convert "$SHOT" -colorspace HSL -channel G -separate +channel \
             -threshold 50% -format '%[fx:mean]' info: 2>/dev/null || echo 0)"
say "saturated share: $SATURATED"
awk -v s="${SATURATED:-0}" 'BEGIN { exit !(s > 0.02) }' || fail "the live thumbnails were not drawn (saturated share $SATURATED)"

say "PASS: the Farm view draws with instances, live thumbnails and the accent green"
exit 0
