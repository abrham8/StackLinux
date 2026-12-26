#!/usr/bin/env python3
"""Save a picture of the guest screen through the QEMU control socket.

Usage: python3 scripts/qmp-screendump.py [-home DIR | --socket PATH] OUT.ppm

Why: a guest that never prints anything on the serial console (Bliss OS 14 on
a slow cloud runner) leaves no trace of how far it got. QEMU can write the
guest framebuffer to a file over its QMP socket, so a failed boot still shows
the last screen: the boot menu, the boot logo, the Android home screen.

Exit codes: 0 = picture saved, 1 = QMP error, 2 = socket not found.
"""

import argparse
import json
import os
import socket
import sys
import time


def qmp_call(sock, command, arguments=None):
    payload = {"execute": command}
    if arguments is not None:
        payload["arguments"] = arguments
    sock.sendall((json.dumps(payload) + "\n").encode())
    buf = b""
    # Skip asynchronous events until the greeting for this command arrives.
    while b'"return"' not in buf and b'"error"' not in buf:
        chunk = sock.recv(65536)
        if not chunk:
            raise RuntimeError("QMP connection closed")
        buf += chunk
        if b'"return"' in buf or b'"error"' in buf:
            break
        time.sleep(0.05)
    text = buf.decode("utf-8", "replace")
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith("{"):
            continue
        try:
            msg = json.loads(line)
        except ValueError:
            continue
        if "error" in msg:
            raise RuntimeError("QMP error: " + str(msg["error"]))
        if "return" in msg and command != "qmp_capabilities":
            return msg["return"]
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--socket", default="")
    ap.add_argument("-home", "--home", default="data")
    ap.add_argument("--instance", default="beta")
    args = ap.parse_args()

    # The daemon keeps its QEMU files under <home>/instances/<id>/.
    path = args.socket or os.path.abspath(
        os.path.join(args.home, "instances", args.instance, "qmp.sock")
    )
    if not os.path.exists(path):
        print("no QMP socket at " + path, file=sys.stderr)
        return 2
    out = os.path.abspath(args.out)
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(10)
    try:
        s.connect(path)
    except OSError as e:
        print("cannot connect to " + path + ": " + str(e), file=sys.stderr)
        return 2
    try:
        s.recv(65536)  # greeting
    except OSError:
        pass
    try:
        qmp_call(s, "qmp_capabilities")
        qmp_call(s, "screendump", {"filename": out})
    except (RuntimeError, OSError) as e:
        print("screendump failed: " + str(e), file=sys.stderr)
        return 1
    finally:
        s.close()
    if not os.path.exists(out):
        print("QEMU reported no error, but no file was written", file=sys.stderr)
        return 1
    print("saved " + out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
