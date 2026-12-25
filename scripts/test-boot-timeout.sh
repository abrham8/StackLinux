#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ "${1:-}" != "--dry-run" ] || [ "$#" -ne 1 ]; then
  echo "Usage: bash scripts/test-boot-timeout.sh --dry-run" >&2
  exit 2
fi

DAEMON="$ROOT/build/stacklinuxd"
if [ ! -x "$DAEMON" ]; then
  echo "Build the daemon first with make -C daemon" >&2
  exit 1
fi

TMP_HOME="$(mktemp -d)"
DAEMON_PID=""
cleanup() {
  if [ -r "$TMP_HOME/instances/timeout-check/vm.pid" ]; then
    vm_pid="$(cat "$TMP_HOME/instances/timeout-check/vm.pid")"
    if [[ "$vm_pid" =~ ^[0-9]+$ ]] && [ -r "/proc/$vm_pid/cmdline" ] &&
       tr '\0' '\n' < "/proc/$vm_pid/cmdline" |
         grep -Fxq "$TMP_HOME/sys/usr/bin/qemu-system-x86_64"; then
      kill -KILL "$vm_pid" 2>/dev/null || true
    fi
  fi
  if [ -n "$DAEMON_PID" ] && kill -0 "$DAEMON_PID" 2>/dev/null; then
    kill "$DAEMON_PID" 2>/dev/null || true
    wait "$DAEMON_PID" 2>/dev/null || true
  fi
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
SYS="$TMP_HOME/sys"
mkdir -p "$SYS/usr/bin" "$TMP_HOME/system" "$TMP_HOME/instances/timeout-check"
: > "$TMP_HOME/system/sysdisk.img"
: > "$TMP_HOME/instances/timeout-check/data.img"
cat > "$SYS/usr/bin/qemu-system-x86_64" <<'PY'
#!/usr/bin/env python3
import os
import socket
import subprocess
import sys
import time

if "--vm" in sys.argv:
    serial_path = sys.argv[sys.argv.index("--vm") + 1]
    listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    listener.bind(serial_path)
    listener.listen(1)
    connection, _ = listener.accept()
    try:
        while True:
            time.sleep(1)
    finally:
        connection.close()
        listener.close()
elif "--version" in sys.argv:
    print("QEMU emulator version test")
elif "-device" in sys.argv and "help" in sys.argv:
    pass
else:
    pidfile = sys.argv[sys.argv.index("-pidfile") + 1]
    serial = sys.argv[sys.argv.index("-serial") + 1]
    serial_path = serial.split(":", 1)[1].split(",", 1)[0]
    vm = subprocess.Popen(
        [sys.executable, __file__, "--vm", serial_path],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        start_new_session=True,
    )
    with open(pidfile, "w", encoding="ascii") as output:
        output.write(str(vm.pid))
PY
chmod +x "$SYS/usr/bin/qemu-system-x86_64"

SL_HOME="$TMP_HOME" SL_SYS="$SYS" SL_BOOT_TIMEOUT_MS=5000 SL_ACCEL=tcg \
  "$DAEMON" --root "$ROOT" --home "$TMP_HOME" --port "$PORT" \
  >"$TMP_HOME/daemon.log" 2>&1 &
DAEMON_PID=$!
API="http://127.0.0.1:$PORT"

ready=0
for _ in $(seq 1 50); do
  if curl -fsS -m 1 -o /dev/null "$API/api/instances" 2>/dev/null; then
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

curl -fsS -m 5 -X POST -H 'Content-Type: application/json' \
  -d '{"id":"timeout-check","backend":"qemu"}' "$API/api/instances" >/dev/null
curl -fsS -m 5 -X POST -H 'Content-Type: application/json' \
  -d '{}' "$API/api/instances/timeout-check/start" >/dev/null

for _ in $(seq 1 60); do
  if curl -fsS -m 2 "$API/api/instances/timeout-check" > "$TMP_HOME/instance.json"; then
    if python3 - "$TMP_HOME/instance.json" <<'PY'
import json
import sys
with open(sys.argv[1], encoding="utf-8") as source:
    instance = json.load(source).get("instance", {})
if instance.get("state") == "error" and instance.get("boot_error", "").strip():
    raise SystemExit(0)
raise SystemExit(1)
PY
    then
      echo "PASS: timeout-check failed with boot_error: $(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["instance"]["boot_error"])' "$TMP_HOME/instance.json")"
      exit 0
    fi
  fi
  if ! kill -0 "$DAEMON_PID" 2>/dev/null; then
    cat "$TMP_HOME/daemon.log" >&2
    echo "Daemon exited before the boot timed out" >&2
    exit 1
  fi
  sleep 0.25
done

cat "$TMP_HOME/instance.json" >&2 2>/dev/null || true
cat "$TMP_HOME/daemon.log" >&2
echo "Instance did not report a boot timeout with boot_error" >&2
exit 1
