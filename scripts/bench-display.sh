#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if [ -f "$ROOT/.toolchain/env.sh" ]; then . "$ROOT/.toolchain/env.sh"; fi
QUIET=0
case "${1:-}" in
  "") ;;
  --quiet) QUIET=1 ;;
  *) echo "Usage: sh scripts/bench-display.sh [--quiet]" >&2; exit 2 ;;
esac

for tool in curl python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "bench-display: $tool is required" >&2; exit 1; }
done
[ -x "$ROOT/build/stacklinuxd" ] || { echo "bench-display: build/stacklinuxd is missing; run scripts/setup.sh first" >&2; exit 1; }
[ -f "$ROOT/data/system/sysdisk.img" ] || { echo "bench-display: Android system image is missing; run scripts/setup.sh first" >&2; exit 1; }

PORT=${SL_BENCH_PORT:-19490}
API=http://127.0.0.1:$PORT
TMP_HOME=$(mktemp -d)
INSTANCE=""
DAEMON_PID=""
cleanup() {
  if [ -n "$INSTANCE" ]; then
    curl -s -m 5 -X DELETE "$API/api/instances/$INSTANCE" >/dev/null 2>&1 || :
  fi
  if [ -n "$DAEMON_PID" ]; then
    kill "$DAEMON_PID" 2>/dev/null || :
    wait "$DAEMON_PID" 2>/dev/null || :
  fi
  rm -rf "$TMP_HOME"
}
trap cleanup 0
trap 'exit 1' HUP INT TERM
mkdir -p "$TMP_HOME/home"
ln -s "$ROOT/data/system" "$TMP_HOME/home/system"
SL_ROOT="$ROOT" SL_HOME="$TMP_HOME/home" SL_SYS="${SL_SYS:-$ROOT/.toolchain/sys}" SL_DISPLAY=stream \
  "$ROOT/build/stacklinuxd" --root "$ROOT" --home "$TMP_HOME/home" --port "$PORT" \
  >"$TMP_HOME/daemon.log" 2>&1 &
DAEMON_PID=$!

ready=0
i=0
while [ "$i" -lt 40 ]; do
  if curl -fsS -m 1 "$API/api/status" >/dev/null 2>&1; then ready=1; break; fi
  sleep 0.25
  i=$((i + 1))
done
[ "$ready" -eq 1 ] || { cat "$TMP_HOME/daemon.log" >&2; echo "bench-display: daemon did not start on port $PORT" >&2; exit 1; }

run_case() {
  width=$1
  height=$2
  INSTANCE="slbench-$width"
  curl -fsS -m 10 -X POST -H 'Content-Type: application/json' \
    -d "{\"id\":\"$INSTANCE\",\"name\":\"Display benchmark $width x $height\",\"backend\":\"qemu\",\"width\":$width,\"height\":$height}" \
    "$API/api/instances" >/dev/null
  curl -fsS -m 10 -X POST "$API/api/instances/$INSTANCE/start" >/dev/null

  online=0
  i=0
  while [ "$i" -lt 240 ]; do
    state=$(curl -fsS -m 5 "$API/api/instances/$INSTANCE" | python3 -c 'import json,sys; print(json.load(sys.stdin)["instance"]["state"])')
    if [ "$state" = online ]; then online=1; break; fi
    case "$state" in error|offline) echo "bench-display: $INSTANCE entered $state" >&2; exit 1 ;; esac
    sleep 5
    i=$((i + 1))
  done
  [ "$online" -eq 1 ] || { echo "bench-display: timed out waiting for $INSTANCE" >&2; exit 1; }

  # Let the stream start before collecting a fixed-duration sample.
  i=0
  while [ "$i" -lt 30 ]; do
    mode=$(curl -fsS -m 5 "$API/api/instances/$INSTANCE" | python3 -c 'import json,sys; print(json.load(sys.stdin)["instance"].get("display_path","none"))')
    [ "$mode" = stream ] && break
    sleep 1
    i=$((i + 1))
  done
  if [ "$QUIET" -eq 0 ]; then printf 'Measuring %sx%s for %s seconds ...\n' "$width" "$height" "${SL_BENCH_SECONDS:-20}"; fi
  daemon_pid=$(curl -fsS -m 5 "$API/api/status" | python3 -c 'import json,sys; print(json.load(sys.stdin)["pid"])')
  threads=${SL_FFMPEG_THREADS:-auto}
  case "$threads" in 1|2|auto) ;; *) threads=auto ;; esac
  python3 - "$daemon_pid" "$API" "$INSTANCE" "${SL_BENCH_SECONDS:-20}" "$threads" <<'PY'
import json
import os
import sys
import time
import urllib.request

daemon_pid = int(sys.argv[1])
api, instance, duration, threads = sys.argv[2], sys.argv[3], float(sys.argv[4]), sys.argv[5]
ticks_per_second = os.sysconf("SC_CLK_TCK")

def proc_stat(pid):
    try:
        text = open("/proc/%d/stat" % pid).read()
        fields = text[text.rfind(")") + 2:].split()
        return int(fields[1]), int(fields[11]) + int(fields[12])
    except (OSError, ValueError, IndexError):
        return None

def get_status():
    with urllib.request.urlopen(api + "/api/status", timeout=5) as response:
        return json.load(response)

previous = {}
cpu_ticks = {"daemon": 0, "ffmpeg": 0}
end = time.monotonic() + duration
while True:
    status = get_status()
    current = {}
    daemon = proc_stat(daemon_pid)
    if daemon:
        current[daemon_pid] = daemon[1]
    children_path = "/proc/%d/task/%d/children" % (daemon_pid, daemon_pid)
    try:
        children = [int(p) for p in open(children_path).read().split()]
    except OSError:
        children = []
    for pid in children:
        item = proc_stat(pid)
        if item:
            ppid, ticks = item
            if ppid == daemon_pid and os.path.exists("/proc/%d/comm" % pid):
                try:
                    name = open("/proc/%d/comm" % pid).read().strip()
                except OSError:
                    name = ""
                if name == "ffmpeg":
                    current[-pid] = ticks
    for key, ticks in current.items():
        if key in previous:
            cpu_ticks["daemon" if key > 0 else "ffmpeg"] += max(0, ticks - previous[key])
    previous = current
    try:
        details = next(item for item in status.get("instances", []) if item.get("id") == instance)
    except StopIteration:
        details = {}
    if time.monotonic() >= end:
        break
    time.sleep(0.2)

daemon_cpu = cpu_ticks["daemon"] / ticks_per_second
ffmpeg_cpu = cpu_ticks["ffmpeg"] / ticks_per_second
fps = details.get("fps", 0)
avg = details.get("avg_frame_ms", 0)
p95 = details.get("p95_frame_ms", 0)
mode = details.get("decode_mode", "none")
path = details.get("display_path", "none")
print("%s: fps=%.2f avg=%.2fms p95=%.2fms decode=%s threads=%s path=%s daemon_cpu=%.2fs ffmpeg_cpu=%.2fs" %
      (instance.replace("slbench-", "") + "x" + str(details.get("height", "?")),
       fps, avg, p95, mode, threads, path, daemon_cpu, ffmpeg_cpu))
PY
  curl -fsS -m 10 -X DELETE "$API/api/instances/$INSTANCE" >/dev/null
  INSTANCE=""
}

run_case 800 600
run_case 1280 720
