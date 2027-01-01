#!/usr/bin/env python3
"""Fake StackLinux daemon for the farm view screen check.

It serves only what the launcher reads: the instance list, the farm counts,
the window size preset and the farm thumbnails. No KVM, no QEMU, no guest.

Every thumbnail is a real 160x120 RGB picture with a moving pattern, so the
launcher draws live previews exactly as it does with real instances.

Usage: python3 scripts/ci/mock-farm-server.py [--port 19400] [--count 4]
"""
import argparse
import json
import os
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

THUMB_W, THUMB_H = 160, 120
COUNT = 4


def thumb(index):
    """A 160x120 RGB picture that differs per instance."""
    data = bytearray()
    hue = index * 47
    for y in range(THUMB_H):
        row = bytearray()
        for x in range(THUMB_W):
            row += bytes(((x * 2 + hue) % 256, (y * 3 + 40) % 256, ((x + y) * 2 + hue) % 256))
        data += row
    return bytes(data)


def instances():
    out = []
    for i in range(COUNT):
        n = i + 1
        if i == 0:
            state, progress = "online", 100
        elif i == 1:
            state, progress = "online", 100
        elif i == 2:
            state, progress = "booting", 62
        else:
            state, progress = "stopped", 0
        out.append({
            "id": "farm-%d" % n,
            "name": "farm-%d" % n,
            "state": state,
            "backend": "qemu",
            "renderer": "software",
            "width": 800,
            "height": 600,
            "cpus": 2,
            "mem_mb": 1024,
            "mac": "52:54:00:00:00:0%d" % n,
            "boot_progress": progress,
            "pid": 4100 + n if state != "stopped" else 0,
            "adb_port": 5554 + (n * 2) if state != "stopped" else 0,
            "cpu_pct": 41.0 + n if state == "online" else 0.0,
            "rss_kb": 1048576 + n * 4096 if state != "stopped" else 0,
            "last_frame_age_ms": 120 + n if state == "online" else -1,
        })
    return out


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def _send(self, code, body, ctype="application/json", extra=None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for key, value in (extra or {}).items():
            self.send_header(key, value)
        self.end_headers()
        self.wfile.write(body)

    def _json(self, code, obj):
        self._send(code, json.dumps(obj).encode())

    def do_GET(self):
        path = self.path.split("?")[0]
        if path in ("/api/instances", "/api/instances/"):
            self._json(200, {"instances": instances()})
            return
        if path == "/api/farm":
            self._json(200, {"farm": {"kvm": True, "max_instances": 4,
                                      "running": sum(1 for i in instances() if i["state"] != "stopped")}})
            return
        if path == "/api/window-size":
            self._json(200, {"preset": "medium"})
            return
        if path.startswith("/api/instances/") and path.endswith("/thumbnail"):
            iid = path.split("/")[3]
            index = 0
            for item in instances():
                if item["id"] == iid:
                    index = int(iid.split("-")[1])
            if not iid.startswith("farm-") or index > 2:
                self._send(404, b'{"error":"no frame yet"}')
                return
            self._send(200, thumb(index), "application/octet-stream",
                       {"X-Width": str(THUMB_W), "X-Height": str(THUMB_H)})
            return
        if path.startswith("/api/instances/") and path.endswith("/apps"):
            self._json(200, {"apps": []})
            return
        if path.startswith("/api/instances/"):
            iid = path.split("/")[3]
            for item in instances():
                if item["id"] == iid:
                    self._json(200, {"instance": item})
                    return
            self._json(404, {"error": "no such instance"})
            return
        self._json(404, {"error": "not found"})

    def do_POST(self):
        length = int(self.headers.get("Content-Length") or 0)
        if length:
            self.rfile.read(length)
        path = self.path.split("?")[0]
        if path == "/api/farm/start":
            self._json(200, {"ok": True})
            return
        if path == "/api/farm/stop":
            self._json(200, {"ok": True})
            return
        if path == "/api/window-size":
            self._json(200, {"ok": True})
            return
        if path.startswith("/api/instances/"):
            self._json(200, {"ok": True})
            return
        self._json(404, {"error": "not found"})


def main():
    global COUNT
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, default=int(os.environ.get("MOCK_PORT", "19400")))
    parser.add_argument("--count", type=int, default=int(os.environ.get("MOCK_COUNT", "4")))
    args = parser.parse_args()
    COUNT = args.count
    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    print("mock farm daemon on 127.0.0.1:%d with %d instances" % (args.port, COUNT), flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
