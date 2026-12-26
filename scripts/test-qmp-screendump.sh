#!/bin/bash
# Test for scripts/qmp-screendump.py.
#
# It starts a fake QEMU control socket that answers the two calls the script
# makes, then checks that the picture is saved and that a missing socket is
# reported with exit code 2.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ "${1:-}" != "--dry-run" ] || [ "$#" -ne 1 ]; then
  echo "Usage: bash scripts/test-qmp-screendump.sh --dry-run" >&2
  exit 2
fi

command -v python3 >/dev/null || { echo "SKIP: python3 is missing"; exit 0; }

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT
mkdir -p "$TMP_DIR/home/instances/beta"

python3 - "$TMP_DIR" "$ROOT/scripts/qmp-screendump.py" <<'PY'
import json
import os
import socket
import subprocess
import sys
import threading

tmp, script = sys.argv[1], sys.argv[2]
sock_path = os.path.join(tmp, "home", "instances", "beta", "qmp.sock")
out = os.path.join(tmp, "screen.ppm")

srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
srv.bind(sock_path)
srv.listen(1)


def serve():
    conn, _ = srv.accept()
    conn.sendall(b'{"QMP": {"version": {"qemu": {}}}}\n')
    buf = b""
    while True:
        data = conn.recv(4096)
        if not data:
            return
        buf += data
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            msg = json.loads(line)
            if msg["execute"] == "screendump":
                # A one-pixel PPM stands in for the guest screen.
                with open(msg["arguments"]["filename"], "wb") as f:
                    f.write(b"P6\n1 1\n255\n\x00\x00\x00")
            conn.sendall(b'{"return": {}}\n')


threading.Thread(target=serve, daemon=True).start()

good = subprocess.run(
    [sys.executable, script, "--home", os.path.join(tmp, "home"),
     "--instance", "beta", out],
    capture_output=True, text=True,
)
if good.returncode != 0:
    print("FAIL: screendump exit " + str(good.returncode) + ": " + good.stderr)
    sys.exit(1)
if not os.path.exists(out) or os.path.getsize(out) == 0:
    print("FAIL: the picture was not written")
    sys.exit(1)
print("screendump saved a picture")

missing = subprocess.run(
    [sys.executable, script, "--home", os.path.join(tmp, "none"),
     "--instance", "beta", out + ".2"],
    capture_output=True, text=True,
)
if missing.returncode != 2:
    print("FAIL: a missing socket gave exit " + str(missing.returncode))
    sys.exit(1)
print("missing socket reported with exit 2")
PY

echo "PASS: qmp screendump saved a picture and reported a missing socket"
