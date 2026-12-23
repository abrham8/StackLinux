#!/usr/bin/env python3
"""Minimal client for a QEMU unix-socket serial console.

Usage:
  sl-serial.py <socket> send "<command>"     send a line (adds \\r)
  sl-serial.py <socket> read [seconds]       print output for N seconds (default 3)
  sl-serial.py <socket> waitfor "<pattern>" [timeout_seconds]
  sl-serial.py <socket> run "<command>" [wait_seconds]   send + collect output
"""
import socket
import sys
import time


def connect(path, timeout=5):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(timeout)
    s.connect(path)
    return s


def read_for(s, seconds):
    out = b""
    end = time.time() + seconds
    while time.time() < end:
        s.settimeout(max(0.05, end - time.time()))
        try:
            d = s.recv(65536)
            if not d:
                break
            out += d
        except socket.timeout:
            break
        except OSError:
            break
    return out.decode("utf-8", "replace")


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    sock, cmd = sys.argv[1], sys.argv[2]
    if cmd == "send":
        s = connect(sock)
        s.sendall((sys.argv[3] + "\r").encode())
        time.sleep(0.3)
        return 0
    if cmd == "read":
        s = connect(sock)
        sys.stdout.write(read_for(s, float(sys.argv[3]) if len(sys.argv) > 3 else 3.0))
        return 0
    if cmd == "run":
        s = connect(sock)
        try:
            s.recv(65536)
        except OSError:
            pass
        s.sendall((sys.argv[3] + "\r").encode())
        time.sleep(float(sys.argv[4]) if len(sys.argv) > 4 else 3.0)
        sys.stdout.write(read_for(s, 1.0))
        return 0
    if cmd == "waitfor":
        pat = sys.argv[3].encode()
        timeout = float(sys.argv[4]) if len(sys.argv) > 4 else 60.0
        s = connect(sock)
        buf = b""
        end = time.time() + timeout
        while time.time() < end:
            s.settimeout(max(0.1, end - time.time()))
            try:
                d = s.recv(65536)
                if not d:
                    break
                buf += d
                sys.stdout.write(d.decode("utf-8", "replace"))
                sys.stdout.flush()
                if pat in buf:
                    return 0
            except socket.timeout:
                continue
        return 2
    print(__doc__)
    return 1


if __name__ == "__main__":
    sys.exit(main())
