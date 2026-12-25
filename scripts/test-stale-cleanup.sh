#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ "${1:-}" != "--dry-run" ] || [ "$#" -ne 1 ]; then
  echo "Usage: bash scripts/test-stale-cleanup.sh --dry-run" >&2
  exit 2
fi

DAEMON="$ROOT/build/stacklinuxd"
if [ ! -x "$DAEMON" ]; then
  echo "Build the daemon first with make -C daemon" >&2
  exit 1
fi

TMP_HOME="$(mktemp -d)"
DAEMON_PID=""
QEMU_PID=""
FFMPEG_PID=""
SLEEP_PID=""
cleanup() {
  for pid in "$DAEMON_PID" "$QEMU_PID" "$FFMPEG_PID" "$SLEEP_PID"; do
    if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
      kill "$pid" 2>/dev/null || true
      wait "$pid" 2>/dev/null || true
    fi
  done
  rm -rf "$TMP_HOME"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

PORT="$(python3 - <<'PY'
import socket
with socket.socket() as sock:
    sock.bind(("127.0.0.1", 0))
    print(sock.getsockname()[1])
PY
)"
QEMU_DIR="$TMP_HOME/instances/qemu-check"
FFMPEG_DIR="$TMP_HOME/instances/ffmpeg-check"
SLEEP_DIR="$TMP_HOME/instances/sleep-check"
mkdir -p "$TMP_HOME/sys/usr/bin" "$TMP_HOME/system" "$QEMU_DIR" "$FFMPEG_DIR" "$SLEEP_DIR"

cat > "$TMP_HOME/process.cpp" <<'CPP'
#include <cstdio>
#include <cstring>
#include <unistd.h>
int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--version") == 0) {
    puts("QEMU emulator version test");
    return 0;
  }
  for (;;) pause();
}
CPP
g++ -std=c++17 -o "$TMP_HOME/sys/usr/bin/qemu-system-x86_64" "$TMP_HOME/process.cpp"
cp "$TMP_HOME/sys/usr/bin/qemu-system-x86_64" "$TMP_HOME/sys/usr/bin/ffmpeg"

"$TMP_HOME/sys/usr/bin/qemu-system-x86_64" "$QEMU_DIR/qmp.sock" &
QEMU_PID=$!
"$TMP_HOME/sys/usr/bin/ffmpeg" "$FFMPEG_DIR" &
FFMPEG_PID=$!
sleep 300 &
SLEEP_PID=$!
printf '%s\n' "$QEMU_PID" > "$QEMU_DIR/vm.pid"
printf '%s\n' "$FFMPEG_PID" > "$FFMPEG_DIR/ffmpeg.pid"
printf '%s\n' "$SLEEP_PID" > "$SLEEP_DIR/vm.pid"
for dir in "$QEMU_DIR" "$FFMPEG_DIR" "$SLEEP_DIR"; do
  : > "$dir/qmp.sock"
  : > "$dir/serial.sock"
done
python3 - "$TMP_HOME/instances.json" <<'PY'
import json
import sys
with open(sys.argv[1], "w", encoding="utf-8") as output:
    json.dump([
        {"id": "qemu-check", "backend": "qemu"},
        {"id": "ffmpeg-check", "backend": "qemu"},
        {"id": "sleep-check", "backend": "qemu"},
    ], output)
PY

SL_HOME="$TMP_HOME" SL_SYS="$TMP_HOME/sys" SL_ROOT="$ROOT" \
  "$DAEMON" --root "$ROOT" --home "$TMP_HOME" --port "$PORT" >"$TMP_HOME/daemon.log" 2>&1 &
DAEMON_PID=$!
API="http://127.0.0.1:$PORT"
ready=0
for _ in $(seq 1 50); do
  if curl -fsS -m 1 "$API/api/status" > "$TMP_HOME/status.json" 2>/dev/null; then
    ready=1
    break
  fi
  sleep 0.1
done
if [ "$ready" -ne 1 ]; then
  cat "$TMP_HOME/daemon.log" >&2
  echo "Daemon did not become ready" >&2
  exit 1
fi

if ! python3 - "$TMP_HOME/status.json" <<'PY'
import json
import sys
with open(sys.argv[1], encoding="utf-8") as source:
    status = json.load(source)
if status.get("reclaimed") != 2:
    raise SystemExit(f"expected two reclaimed processes, got {status.get('reclaimed')}")
states = {item["id"]: item["state"] for item in status.get("instances", [])}
if states != {"qemu-check": "stopped", "ffmpeg-check": "stopped", "sleep-check": "stopped"}:
    raise SystemExit(f"unexpected instance states: {states}")
PY
then
  cat "$TMP_HOME/daemon.log" >&2
  for pid in "$QEMU_PID" "$FFMPEG_PID"; do
    printf 'pid %s exe=%s cmdline=' "$pid" "$(readlink "/proc/$pid/exe" 2>/dev/null || true)" >&2
    tr '\0' ' ' < "/proc/$pid/cmdline" 2>/dev/null >&2 || true
    printf '\n' >&2
  done
  exit 1
fi

for pid in "$QEMU_PID" "$FFMPEG_PID"; do
  for _ in $(seq 1 40); do
    if [ ! -e "/proc/$pid" ] || [ "$(awk '{print $3}' "/proc/$pid/stat")" = "Z" ]; then
      break
    fi
    sleep 0.05
  done
  wait "$pid" 2>/dev/null || true
  if kill -0 "$pid" 2>/dev/null; then
    echo "stale process $pid is still alive" >&2
    exit 1
  fi
done
if ! kill -0 "$SLEEP_PID" 2>/dev/null; then
  echo "unrelated sleep process was terminated" >&2
  exit 1
fi
for dir in "$QEMU_DIR" "$FFMPEG_DIR" "$SLEEP_DIR"; do
  for file in qmp.sock serial.sock vm.pid ffmpeg.pid; do
    [ ! -e "$dir/$file" ] || { echo "stale artifact remains: $dir/$file" >&2; exit 1; }
  done
done
grep -Fq "[qemu-check] reclaimed stale process $QEMU_PID" "$TMP_HOME/daemon.log"
grep -Fq "[ffmpeg-check] reclaimed stale process $FFMPEG_PID" "$TMP_HOME/daemon.log"
echo "PASS: stale QEMU and scrcpy decoder reclaimed; unrelated sleep process preserved"
