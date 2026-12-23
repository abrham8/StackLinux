#!/usr/bin/env python3
import json
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import unquote, urlsplit


instances = [
    {"id": "demo", "name": "Demo instance", "state": "online"},
    {"id": "offline", "name": "Offline instance", "state": "offline"},
]
apps = [
    {"package": "com.android.settings", "label": "Settings"},
    {"package": "org.example.game", "label": "Example Game"},
]


class Handler(BaseHTTPRequestHandler):
    def respond(self, status, value):
        body = json.dumps(value).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = urlsplit(self.path).path
        if path == "/api/instances":
            self.respond(200, {"instances": instances})
        elif path.endswith("/apps"):
            self.respond(200, {"ok": True, "apps": apps})
        else:
            self.respond(404, {"error": "not found"})

    def do_POST(self):
        path = urlsplit(self.path).path
        body = self.rfile.read(int(self.headers.get("Content-Length", "0")))
        if path == "/api/instances":
            value = json.loads(body or b"{}")
            instance_id = "created"
            instances.append({"id": instance_id, "name": value.get("name", instance_id), "state": "offline"})
            self.respond(201, {"ok": True, "instance": instances[-1]})
        elif path.endswith("/start") or path.endswith("/stop"):
            state = "online" if path.endswith("/start") else "offline"
            self.respond(200, {"ok": True, "state": state})
        elif path.endswith("/launch"):
            self.respond(200, {"ok": True, "package": json.loads(body).get("package", "")})
        else:
            self.respond(404, {"error": "not found"})

    def log_message(self, _format, *_args):
        pass


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, default=19400)
    args = parser.parse_args()
    HTTPServer(("127.0.0.1", args.port), Handler).serve_forever()
