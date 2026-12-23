#!/usr/bin/env python3
"""Tiny QMP (QEMU Machine Protocol) client used for tests and debugging.

Usage: qmp.py <socket> <command> [json-arguments]
       qmp.py <socket> hmp "<human monitor command>"
"""
import json
import socket
import sys
import time


class QMP:
    def __init__(self, path, timeout=10):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.settimeout(timeout)
        self.s.connect(path)
        self.f = self.s.makefile("rwb", buffering=0)
        self._read_msg()  # greeting
        self.cmd("qmp_capabilities")

    def _read_msg(self):
        while True:
            line = self.f.readline()
            if not line:
                return None
            try:
                return json.loads(line.decode())
            except Exception:
                continue

    def cmd(self, name, args=None):
        msg = {"execute": name}
        if args:
            msg["arguments"] = args
        self.f.write((json.dumps(msg) + "\n").encode())
        while True:
            r = self._read_msg()
            if r is None or "id" in r or "return" in r or "error" in r:
                return r

    def hmp(self, line):
        return self.cmd("human-monitor-command", {"command-line": line})


if __name__ == "__main__":
    q = QMP(sys.argv[1])
    if sys.argv[2] == "hmp":
        print(json.dumps(q.hmp(sys.argv[3]), indent=1))
    else:
        args = json.loads(sys.argv[3]) if len(sys.argv) > 3 else None
        print(json.dumps(q.cmd(sys.argv[2], args), indent=1))
