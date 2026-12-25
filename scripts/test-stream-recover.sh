#!/bin/bash
set -euo pipefail

usage() {
  echo "Usage: bash scripts/test-stream-recover.sh [--port <port>] [--timeout <seconds>] <instance>"
  echo "       bash scripts/test-stream-recover.sh --dry-run"
}

PORT="${SL_PORT:-19400}"
TIMEOUT=15
DRY_RUN=0
INSTANCE=""

while [ "$#" -gt 0 ]; do
  case "$1" in
    --dry-run) DRY_RUN=1; shift ;;
    --port)
      [ "$#" -ge 2 ] || { usage >&2; exit 2; }
      PORT="$2"; shift 2 ;;
    --timeout)
      [ "$#" -ge 2 ] || { usage >&2; exit 2; }
      TIMEOUT="$2"; shift 2 ;;
    -h|--help) usage; exit 0 ;;
    -*)
      usage >&2
      exit 2 ;;
    *)
      [ -z "$INSTANCE" ] || { usage >&2; exit 2; }
      INSTANCE="$1"; shift ;;
  esac
done

if ! [[ "$PORT" =~ ^[0-9]+$ ]] || [ "$PORT" -lt 1 ] || [ "$PORT" -gt 65535 ]; then
  echo "Invalid port: $PORT" >&2
  exit 2
fi
if ! [[ "$TIMEOUT" =~ ^[0-9]+$ ]] || [ "$TIMEOUT" -lt 1 ] || [ "$TIMEOUT" -gt 60 ]; then
  echo "Invalid timeout: $TIMEOUT" >&2
  exit 2
fi

parse_status() {
  python3 -c '
import json
import sys

data = json.load(sys.stdin)
instance_id = sys.argv[1]
instance = next((item for item in data.get("instances", []) if item.get("id") == instance_id), None)
if instance is None:
    raise SystemExit("instance not found in /api/status")
values = [
    data.get("home", ""),
    str(instance.get("frame_seq", 0)),
    instance.get("display_path", ""),
    instance.get("decode_mode", ""),
    instance.get("display_error", "") or "-",
    str(instance.get("display_restarts", 0)),
    instance.get("state", ""),
    str(bool(instance.get("boot_completed", False))).lower(),
]
print("\t".join(values))
' "$1"
}

if [ "$DRY_RUN" -eq 1 ]; then
  sample="$(parse_status dry-run-instance <<'JSON'
{"home":"/tmp/stacklinux-test","instances":[{"id":"dry-run-instance","frame_seq":4,"display_path":"stream","decode_mode":"software","display_error":"","display_restarts":2,"state":"online","boot_completed":true}]}
JSON
)" || { echo "Dry-run status parser failed" >&2; exit 1; }
  [[ "$sample" == $'/tmp/stacklinux-test\t4\tstream\tsoftware\t-\t2\tonline\ttrue' ]] || {
    echo "Dry-run status parser returned unexpected fields" >&2
    exit 1
  }
  echo "Dry run; no processes will be changed."
  exit 0
fi

if [ -z "$INSTANCE" ] || ! [[ "$INSTANCE" =~ ^[A-Za-z0-9._-]+$ ]] || [ "$INSTANCE" = "." ] || [ "$INSTANCE" = ".." ]; then
  usage >&2
  exit 2
fi

API="http://127.0.0.1:$PORT"
get_snapshot() {
  curl -fsS -m 3 "$API/api/status" | parse_status "$INSTANCE"
}

snapshot="$(get_snapshot)" || { echo "Could not read instance status from $API/api/status" >&2; exit 1; }
IFS=$'\t' read -r HOME_DIR FRAME_SEQ DISPLAY_PATH DECODE_MODE DISPLAY_ERROR RESTARTS STATE BOOT_COMPLETED <<< "$snapshot"
if [ "$STATE" != "online" ] || [ "$BOOT_COMPLETED" != "true" ]; then
  echo "Instance $INSTANCE is not online" >&2
  exit 1
fi
if [ "$DISPLAY_PATH" != "stream" ]; then
  echo "Instance $INSTANCE is using display_path=$DISPLAY_PATH, not stream" >&2
  exit 1
fi

PID_FILE="$HOME_DIR/instances/$INSTANCE/ffmpeg.pid"
if [ ! -r "$PID_FILE" ]; then
  echo "ffmpeg pid file not found: $PID_FILE" >&2
  exit 1
fi
FFMPEG_PID="$(cat "$PID_FILE")"
if ! [[ "$FFMPEG_PID" =~ ^[0-9]+$ ]] || [ ! -e "/proc/$FFMPEG_PID/exe" ] ||
   [ "$(basename "$(readlink -f "/proc/$FFMPEG_PID/exe")")" != "ffmpeg" ]; then
  echo "pid file does not identify a live ffmpeg child for $INSTANCE" >&2
  exit 1
fi

kill -TERM "$FFMPEG_PID"
echo "Sent SIGTERM to ffmpeg pid $FFMPEG_PID for $INSTANCE; waiting up to ${TIMEOUT}s"
END=$((SECONDS + TIMEOUT))
while [ "$SECONDS" -lt "$END" ]; do
  snapshot="$(get_snapshot)" || { sleep 0.5; continue; }
  IFS=$'\t' read -r _ CURRENT_SEQ CURRENT_PATH _ _ CURRENT_RESTARTS CURRENT_STATE _ <<< "$snapshot"
  if [ "$CURRENT_RESTARTS" -eq "$((RESTARTS + 1))" ] &&
     [ "$CURRENT_SEQ" -gt "$FRAME_SEQ" ] &&
     [ "$CURRENT_PATH" = "stream" ] &&
     [ "$CURRENT_STATE" = "online" ]; then
    echo "PASS: $INSTANCE resumed stream frames; display_restarts=$CURRENT_RESTARTS"
    exit 0
  fi
  sleep 0.5
done

echo "FAIL: $INSTANCE did not resume stream frames with exactly one restart within ${TIMEOUT}s" >&2
exit 1
