#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

pass() { printf 'PASS: %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
skip() { printf 'SKIP: %s\n' "$*"; }

# A few tests compile small programs from the source tree. A package without
# the sources skips them instead of failing.
HAVE_SRC=0
[ -f "$ROOT/daemon/test/renderer_test.cpp" ] && HAVE_SRC=1

if ! recovery_output="$(bash "$ROOT/scripts/test-stream-recover.sh" --dry-run 2>&1)"; then
  fail "stream recovery dry-run"
fi
[[ "$recovery_output" == *"Dry run; no processes will be changed."* ]] || fail "stream recovery dry-run output"
pass "test-stream-recover --dry-run"

if [ "$HAVE_SRC" -eq 1 ]; then
  if ! decoder_limit_output="$(bash "$ROOT/scripts/test-decoder-limit.sh" --dry-run 2>&1)"; then
    printf '%s\n' "$decoder_limit_output" >&2
    fail "decoder limit dry-run"
  fi
  [[ "$decoder_limit_output" == *"display limit: decoders 2/2, using screencap"* ]] ||
    fail "decoder limit dry-run output"
  [[ "$decoder_limit_output" == *"slot release verified"* ]] ||
    fail "decoder limit slot release output"
  pass "test-decoder-limit --dry-run"
else
  skip "test-decoder-limit needs daemon/test"
fi

if [ "$HAVE_SRC" -eq 1 ]; then
  if ! rotate_output="$(bash "$ROOT/scripts/test-log-rotate.sh" --dry-run 2>&1)"; then
    printf '%s\n' "$rotate_output" >&2
    fail "log rotation dry-run"
  fi
  [[ "$rotate_output" == *"PASS: over-limit log rotated and newest lines survived"* ]] ||
    fail "log rotation dry-run output"
  pass "test-log-rotate --dry-run"
else
  skip "test-log-rotate needs daemon/test"
fi

if ! collect_output="$(bash "$ROOT/scripts/test-collect-logs.sh" --dry-run 2>&1)"; then
  printf '%s\n' "$collect_output" >&2
  fail "collect logs dry-run"
fi
[[ "$collect_output" == *"PASS: collect-logs dry-run archived temporary home and diagnostics"* ]] ||
  fail "collect logs dry-run output"
pass "test-collect-logs --dry-run"

if ! arm64_output="$(bash "$ROOT/scripts/check-arm64.sh" --dry-run 2>&1)"; then
  printf '%s\n' "$arm64_output" >&2
  fail "arm64 check dry-run"
fi
[[ "$arm64_output" == *"Exit code 1 when any check fails."* ]] ||
  fail "arm64 check dry-run output"
pass "check-arm64 --dry-run"

if ! screen_output="$(bash "$ROOT/scripts/test-qmp-screendump.sh" --dry-run 2>&1)"; then
  printf '%s\n' "$screen_output" >&2
  fail "guest screen capture dry-run"
fi
[[ "$screen_output" == *"PASS: qmp screendump saved a picture and reported a missing socket"* ]] ||
  fail "guest screen capture dry-run output"
pass "test-qmp-screendump --dry-run"

if ! dry_output="$(bash "$ROOT/scripts/install.sh" --dry-run 2>&1)"; then
  fail "install dry-run"
fi
[[ "$dry_output" == *"Dry run; no files will be changed."* ]] || fail "install dry-run output"
pass "install --dry-run"

if ! verify_output="$(bash "$ROOT/scripts/verify-beta.sh" --dry-run 2>&1)"; then
  fail "verify-beta dry-run"
fi
[[ "$verify_output" == *"own window:"* ]] || fail "verify-beta dry-run output"
pass "verify-beta --dry-run"

if ! package_output="$(bash "$ROOT/scripts/test-package-beta.sh" --dry-run 2>&1)"; then
  fail "package beta dry-run"
fi
[[ "$package_output" == *"PASS: plan is complete"* ]] || fail "package beta dry-run output"
pass "test-package-beta --dry-run"

if ! linux_package_output="$(bash "$ROOT/scripts/test-package-linux.sh" --dry-run 2>&1)"; then
  printf '%s\n' "$linux_package_output" >&2
  fail "linux package dry-run"
fi
[[ "$linux_package_output" == *"PASS: plan is complete"* ]] || fail "linux package dry-run output"
pass "test-package-linux --dry-run"

if ! houdini_output="$(bash "$ROOT/scripts/test-install-houdini.sh" --dry-run 2>&1)"; then
  fail "houdini install dry-run"
fi
[[ "$houdini_output" == *"dry run: nothing was changed"* ]] || fail "houdini install dry-run output"
pass "test-install-houdini --dry-run"

if ! default_prop_output="$(bash "$ROOT/scripts/test-patch-default-prop.sh" 2>&1)"; then
  printf '%s\n' "$default_prop_output"
  fail "ramdisk default.prop patch test"
fi
[[ "$default_prop_output" == *"0 FAIL"* ]] || fail "ramdisk default.prop patch output"
pass "test-patch-default-prop"

if ! flatpak_output="$(bash "$ROOT/scripts/test-flatpak.sh" --dry-run 2>&1)"; then
  printf '%s\n' "$flatpak_output" >&2
  fail "flatpak manifest check"
fi
[[ "$flatpak_output" == *"PASS"* || "$flatpak_output" == *"SKIP"* ]] || fail "flatpak manifest check output"
pass "test-flatpak --dry-run"

if ! snap_output="$(bash "$ROOT/scripts/test-snap.sh" --dry-run 2>&1)"; then
  printf '%s\n' "$snap_output" >&2
  fail "snap recipe check"
fi
[[ "$snap_output" == *"PASS"* || "$snap_output" == *"SKIP"* ]] || fail "snap recipe check output"
pass "test-snap --dry-run"

if ! pins_output="$(bash "$ROOT/scripts/test-bump-package-pins.sh" 2>&1)"; then
  printf '%s\n' "$pins_output" >&2
  fail "bump-package-pins test"
fi
[[ "$pins_output" == *"all cases pass"* || "$pins_output" == *"SKIP"* ]] || fail "bump-package-pins test output"
pass "test-bump-package-pins"

if ! host_output="$(bash "$ROOT/scripts/test-check-host.sh" 2>&1)"; then
  printf '%s\n' "$host_output" >&2
  fail "host check test"
fi
[[ "$host_output" == *"all cases pass"* || "$host_output" == *"SKIP"* ]] ||
  fail "host check test output"
pass "test-check-host"

if ! reljson_output="$(bash "$ROOT/scripts/test-check-release-json.sh" 2>&1)"; then
  printf '%s\n' "$reljson_output" >&2
  fail "release check JSON test"
fi
[[ "$reljson_output" == *"all cases pass"* || "$reljson_output" == *"SKIP"* ]] ||
  fail "release check JSON test output"
pass "test-check-release-json"

if ! vbeta_output="$(bash "$ROOT/scripts/test-verify-beta.sh" 2>&1)"; then
  printf '%s\n' "$vbeta_output" >&2
  fail "verify-beta test"
fi
[[ "$vbeta_output" == *"all cases pass"* || "$vbeta_output" == *"SKIP"* ]] ||
  fail "verify-beta test output"
pass "test-verify-beta"

if ! promote_output="$(bash "$ROOT/scripts/test-promote-changelog.sh" 2>&1)"; then
  printf '%s\n' "$promote_output" >&2
  fail "promote-changelog test"
fi
[[ "$promote_output" == *"0 failed"* || "$promote_output" == *"SKIP"* ]] ||
  fail "promote-changelog test output"
pass "test-promote-changelog"

if ! pre_output="$(bash "$ROOT/scripts/test-pre-release.sh" 2>&1)"; then
  printf '%s\n' "$pre_output" >&2
  fail "pre-release test"
fi
[[ "$pre_output" == *"0 failed"* || "$pre_output" == *"SKIP"* ]] ||
  fail "pre-release test output"
pass "test-pre-release"

if ! shortcut_output="$(bash "$ROOT/scripts/test-make-shortcut.sh" 2>&1)"; then
  printf '%s\n' "$shortcut_output" >&2
  fail "make-shortcut test"
fi
[[ "$shortcut_output" == *"0 failed"* || "$shortcut_output" == *"SKIP"* ]] ||
  fail "make-shortcut test output"
pass "test-make-shortcut"

if ! syntax_output="$(bash "$ROOT/scripts/check-script-syntax.sh" 2>&1)"; then
  printf '%s\n' "$syntax_output" >&2
  fail "script syntax check"
fi
[[ "$syntax_output" == *"scripts parse"* || "$syntax_output" == *"SKIP"* ]] ||
  fail "script syntax check output"
pass "check-script-syntax"

if ! links_output="$(bash "$ROOT/scripts/check-docs-links.sh" 2>&1)"; then
  printf '%s\n' "$links_output" >&2
  fail "docs link check"
fi
[[ "$links_output" == *"relative links point at files"* || "$links_output" == *"SKIP"* ]] ||
  fail "docs link check output"
pass "check-docs-links"

if ! paths_output="$(bash "$ROOT/scripts/check-doc-paths.sh" 2>&1)"; then
  printf '%s\n' "$paths_output" >&2
  fail "doc path check"
fi
[[ "$paths_output" == *"repo paths point at files"* || "$paths_output" == *"SKIP"* ]] ||
  fail "doc path check output"
pass "check-doc-paths"

if ! release_output="$(bash "$ROOT/scripts/check-release.sh" --dry-run 2>&1)"; then
  fail "release and README dry-run"
fi
[[ "$release_output" == *"matches tag"* ]] || fail "release and README dry-run output"
pass "check-release --dry-run"

if usage_output="$(bash "$ROOT/scripts/add-app.sh" 2>&1)"; then
  fail "add-app without arguments should fail"
fi
[[ "$usage_output" == "Usage: bash scripts/add-app.sh"* ]] || fail "add-app usage output"
pass "add-app argument usage"

TMP_HOME=""
DAEMON_PID=""
MOCK_PID=""
cleanup() {
  if [ -n "$DAEMON_PID" ] && kill -0 "$DAEMON_PID" 2>/dev/null; then
    kill "$DAEMON_PID" 2>/dev/null || true
    wait "$DAEMON_PID" 2>/dev/null || true
  fi
  if [ -n "$MOCK_PID" ] && kill -0 "$MOCK_PID" 2>/dev/null; then
    kill "$MOCK_PID" 2>/dev/null || true
    wait "$MOCK_PID" 2>/dev/null || true
  fi
  if [ -n "$TMP_HOME" ]; then
    rm -rf "$TMP_HOME"
  fi
  return 0
}
trap cleanup EXIT
trap 'exit 130' INT TERM

if [ ! -x "$ROOT/build/stacklinuxd" ]; then
  if ! make -C "$ROOT/daemon" >/dev/null; then
    fail "build daemon"
  fi
  pass "build daemon"
else
  pass "build daemon (already built)"
fi

if [ "$HAVE_SRC" -eq 1 ]; then
  if ! g++ -std=c++17 -o "$ROOT/build/renderer-test" "$ROOT/daemon/test/renderer_test.cpp"; then
    fail "build renderer test"
  fi
  if ! "$ROOT/build/renderer-test"; then
    fail "renderer selection without virtio-vga-gl"
  fi
  rm -f "$ROOT/build/renderer-test"
  pass "renderer selection without virtio-vga-gl"
else
  skip "renderer test needs daemon/test"
fi

if [ ! -x "$ROOT/build/stacklinux-viewer" ]; then
  if ! make -C "$ROOT/viewer" >/dev/null 2>&1; then
    X11_PREFIX="${STACKLINUX_SYS:-$ROOT/.toolchain/sys}"
    X11_CFLAGS=""
    X11_LDFLAGS=""
    if [ -d "$X11_PREFIX/usr/include/X11" ]; then
      X11_CFLAGS="-I$X11_PREFIX/usr/include"
      X11_LDFLAGS="-L$X11_PREFIX/usr/lib/x86_64-linux-gnu"
    fi
    mkdir -p "$ROOT/build"
    X11_XEXT=""
    if [ -f "$X11_PREFIX/usr/include/X11/extensions/XShm.h" ] || [ -f /usr/include/X11/extensions/XShm.h ]; then
      X11_XEXT="-lXext"
    fi
    if ! g++ -std=c++17 -O2 $X11_CFLAGS -o "$ROOT/build/stacklinux-viewer" \
      "$ROOT/viewer/stacklinux-viewer.cpp" $X11_LDFLAGS -lX11 $X11_XEXT -pthread >/dev/null 2>&1; then
      fail "build viewer"
    fi
  fi
  pass "build viewer"
else
  pass "build viewer (already built)"
fi
if ! "$ROOT/build/stacklinux-viewer" --help | grep -q -- '--window-size <WxH>'; then
  fail "viewer --window-size usage"
fi
pass "viewer --window-size usage"

if [ ! -x "$ROOT/build/stacklinux-launcher" ]; then
  if ! make -C "$ROOT/launcher" >/dev/null; then
    fail "build launcher"
  fi
  pass "build launcher"
else
  pass "build launcher (already built)"
fi
if ! "$ROOT/build/stacklinux-launcher" --help 2>&1 | grep -q -- '--view <instances|farm>'; then
  fail "launcher farm view route"
fi
pass "launcher farm view route (--view farm)"
if [ "$HAVE_SRC" -eq 1 ]; then
  grep -Fq '"/api/farm/start"' "$ROOT/launcher/stacklinux-launcher.cpp" ||
    fail "launcher farm start request"
  grep -Fq '"/api/farm/stop"' "$ROOT/launcher/stacklinux-launcher.cpp" ||
    fail "launcher farm stop request"
  pass "launcher farm start and stop API routes"
else
  skip "launcher farm API source check needs launcher/ source"
fi

if ! boot_timeout_output="$(bash "$ROOT/scripts/test-boot-timeout.sh" --dry-run 2>&1)"; then
  printf '%s\n' "$boot_timeout_output" >&2
  fail "boot timeout dry-run"
fi
[[ "$boot_timeout_output" == *"PASS: timeout-check failed with boot_error:"* ]] ||
  fail "boot timeout dry-run output"
pass "test-boot-timeout --dry-run"

if ! stale_cleanup_output="$(bash "$ROOT/scripts/test-stale-cleanup.sh" --dry-run 2>&1)"; then
  printf '%s\n' "$stale_cleanup_output" >&2
  fail "stale process cleanup dry-run"
fi
[[ "$stale_cleanup_output" == *"PASS: stale QEMU and scrcpy decoder reclaimed; unrelated sleep process preserved"* ]] ||
  fail "stale process cleanup dry-run output"
pass "test-stale-cleanup --dry-run"

PORT=""
p=19450
while [ "$p" -lt 20000 ]; do
  if ! (exec 3<>"/dev/tcp/127.0.0.1/$p") 2>/dev/null; then
    PORT="$p"
    break
  fi
  p=$((p + 1))
done
[ -n "$PORT" ] || fail "no free TCP port starting at 19450"
pass "free port $PORT"

TMP_HOME="$(mktemp -d)"
SHORTCUT_HOME="$TMP_HOME/shortcut-home"
mkdir -p "$SHORTCUT_HOME"
if ! HOME="$SHORTCUT_HOME" bash "$ROOT/scripts/make-shortcut.sh" smoke-test com.example.game "Test Game" \
  >"$TMP_HOME/shortcut-create.log" 2>&1; then
  cat "$TMP_HOME/shortcut-create.log" >&2
  fail "create desktop shortcut"
fi
SHORTCUT="$SHORTCUT_HOME/.local/share/applications/stacklinux-smoke-test-com.example.game.desktop"
[[ -f "$SHORTCUT" ]] || fail "desktop shortcut file exists"
grep -Fxq 'Type=Application' "$SHORTCUT" || fail "desktop shortcut Type"
grep -Fxq 'Name=Test Game' "$SHORTCUT" || fail "desktop shortcut Name"
grep -Fxq 'Exec=bash scripts/own-window.sh smoke-test com.example.game' "$SHORTCUT" ||
  fail "desktop shortcut Exec"
HOME="$SHORTCUT_HOME" bash "$ROOT/scripts/make-shortcut.sh" --list |
  grep -Fxq "$SHORTCUT" || fail "desktop shortcut list"
HOME="$SHORTCUT_HOME" bash "$ROOT/scripts/make-shortcut.sh" --remove smoke-test com.example.game \
  >/dev/null || fail "remove desktop shortcut"
[[ ! -e "$SHORTCUT" ]] || fail "desktop shortcut removed"
pass "desktop shortcut create, list and remove without daemon"
if [ -f "$ROOT/viewer/own_window_geometry_test.cpp" ]; then
  g++ -std=c++17 -O2 -o "$TMP_HOME/own_window_geometry_test" \
    "$ROOT/viewer/own_window_geometry_test.cpp" || fail "build own-window geometry test"
  "$TMP_HOME/own_window_geometry_test" || fail "own-window geometry test"
  pass "own-window geometry persistence"
else
  skip "own-window geometry test needs viewer/ source"
fi
FAKE_APK="$TMP_HOME/not-an-apk.apk"
printf 'not a zip archive\n' > "$FAKE_APK"
if bash "$ROOT/scripts/add-app.sh" --instance smoke-test --package com.example.fake "$FAKE_APK" \
  >"$TMP_HOME/add-app.log" 2>&1; then
  fail "add-app should reject an invalid APK"
fi
grep -q '^Invalid APK:' "$TMP_HOME/add-app.log" || fail "add-app invalid APK error"
pass "add-app rejects invalid APK before daemon startup"

VALID_APK="$TMP_HOME/fake.apk"
python3 - "$VALID_APK" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w") as apk:
    apk.writestr("AndroidManifest.xml", '<manifest package="com.example.fake"/>')
PY
python3 - "$PORT" <<'PY' >"$TMP_HOME/mock-api.log" 2>&1 &
import json
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer

class API(BaseHTTPRequestHandler):
    def reply(self, body, code=200):
        data = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/api/status":
            self.reply({"ok": True, "instances": [
                {"id": "smoke-test", "boot_completed": True}
            ]})
        elif self.path == "/api/instances/smoke-test":
            self.reply({"ok": True, "instance": {"state": "online"}})
        else:
            self.reply({"error": "not found"}, 404)

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))))
        if self.path == "/api/instances/smoke-test/install":
            self.reply({"ok": True})
        elif self.path == "/api/instances/smoke-test/launch" and body.get("package") == "com.example.fake":
            self.reply({"ok": True})
        elif self.path == "/api/instances/smoke-test/own-window" and body.get("package") == "com.example.fake":
            self.reply({"ok": True, "message": "opened"})
        else:
            self.reply({"error": "unexpected request"}, 400)

    def log_message(self, *_):
        pass

HTTPServer.allow_reuse_address = True
HTTPServer(("127.0.0.1", int(sys.argv[1])), API).serve_forever()
PY
MOCK_PID=$!
mock_ready=0
for _ in $(seq 1 20); do
  if curl -fsS -m 1 -o /dev/null "http://127.0.0.1:$PORT/api/status" 2>/dev/null; then
    mock_ready=1
    break
  fi
  sleep 0.1
done
[ "$mock_ready" = 1 ] || fail "mock API ready"
if ! own_window_output="$(bash "$ROOT/scripts/own-window.sh" --port "$PORT" --wait 1 \
  smoke-test com.example.fake 2>&1)"; then
  printf '%s\n' "$own_window_output" >&2
  fail "own-window helper API request"
fi
[[ "$own_window_output" == *'"ok": true'* ]] || fail "own-window helper output"
pass "own-window helper waits for boot and calls the API"
if ! SL_PORT="$PORT" bash "$ROOT/scripts/add-app.sh" --instance smoke-test "$VALID_APK" \
  >"$TMP_HOME/add-app-valid.log" 2>&1; then
  cat "$TMP_HOME/add-app-valid.log" >&2
  fail "add-app fake APK flow"
fi
grep -q 'Installed com.example.fake' "$TMP_HOME/add-app-valid.log" || fail "add-app install output"
grep -q 'Launched com.example.fake' "$TMP_HOME/add-app-valid.log" || fail "add-app launch output"
pass "add-app parses a fake APK and installs/launches through the API"
kill "$MOCK_PID" 2>/dev/null || true
wait "$MOCK_PID" 2>/dev/null || true
MOCK_PID=""

API="http://127.0.0.1:$PORT"
HOME="$TMP_HOME" SL_HOME="$TMP_HOME" "$ROOT/build/stacklinuxd" \
  --root . --home "$TMP_HOME" --port "$PORT" >>"$TMP_HOME/daemon.log" 2>&1 &
DAEMON_PID=$!

ready=0
i=0
while [ "$i" -lt 50 ]; do
  if curl -fsS -m 1 -o /dev/null "$API/api/instances" 2>/dev/null && kill -0 "$DAEMON_PID" 2>/dev/null; then
    ready=1
    break
  fi
  sleep 0.2
  i=$((i + 1))
done
if [ "$ready" -ne 1 ]; then
  printf '%s\n' "daemon log:" >&2
  cat "$TMP_HOME/daemon.log" >&2 || true
  fail "daemon ready on port $PORT within 10 seconds"
fi
pass "daemon ready on port $PORT (pid $DAEMON_PID)"

http_check() {
  local label="$1" method="$2" endpoint="$3" body="${4:-}"
  local code
  local args=(-s -o "$TMP_HOME/response.json" -w '%{http_code}' -m 5 -X "$method")
  if [ -n "$body" ]; then
    args+=(-H 'Content-Type: application/json' -d "$body")
  fi
  if ! code="$(curl "${args[@]}" "$API$endpoint" 2>/dev/null)"; then
    fail "$label (curl error)"
  fi
  case "$code" in
    2??) pass "$label (HTTP $code)" ;;
    *) printf 'FAIL: %s (HTTP %s): ' "$label" "$code" >&2
       cat "$TMP_HOME/response.json" >&2 || true
       printf '\n' >&2
       exit 1 ;;
  esac
}

http_check "GET /api/status" GET /api/status
if [[ "$(cat "$TMP_HOME/response.json")" != *'"decode_mode":"none"'* ]]; then
  fail "GET /api/status decode_mode"
fi
pass "GET /api/status decode_mode"
if [[ "$(cat "$TMP_HOME/response.json")" != *'"display_error":""'* ||
      "$(cat "$TMP_HOME/response.json")" != *'"display_restarts":0'* ]]; then
  fail "GET /api/status display recovery fields"
fi
pass "GET /api/status display recovery fields"
if ! python3 - "$TMP_HOME/response.json" <<'PY'
import json
import sys
with open(sys.argv[1], encoding="utf-8") as source:
    status = json.load(source)
if status.get("decoders_active") != 0 or not isinstance(status.get("decoders_max"), int) or status["decoders_max"] < 1:
    raise SystemExit(1)
PY
then
  fail "GET /api/status decoder budget fields"
fi
pass "GET /api/status decoder budget fields"
http_check "GET /api/window-size" GET /api/window-size
if [[ "$(cat "$TMP_HOME/response.json")" != *'"preset":"medium"'* ]]; then
  fail "GET /api/window-size default preset"
fi
http_check "POST /api/window-size" POST /api/window-size '{"preset":"large"}'
if [[ "$(cat "$TMP_HOME/response.json")" != *'"preset":"large"'* ||
      "$(cat "$TMP_HOME/window-size.json")" != *'"preset": "large"'* ]]; then
  fail "POST /api/window-size persistence"
fi
http_check "POST /api/window-size reset" POST /api/window-size '{"preset":"medium"}'

# A bad preset is refused and must not touch the saved size.
bad_code="$(curl -s -o "$TMP_HOME/response.json" -w '%{http_code}' -m 5 \
  -X POST -H 'Content-Type: application/json' \
  -d '{"preset":"huge"}' "$API/api/window-size" 2>/dev/null)"
if [[ "$bad_code" == 4* ]] &&
      [[ "$(cat "$TMP_HOME/window-size.json")" == *'"preset": "medium"'* ]]; then
  pass "POST /api/window-size refuses a bad preset"
else
  fail "POST /api/window-size refuses a bad preset (HTTP $bad_code)"
fi

# scripts/window-size.sh reads and sets the same preset from a terminal.
if ! size_out="$(bash "$ROOT/scripts/window-size.sh" --port "$PORT" 2>&1)"; then
  fail "window-size.sh reads the preset"
fi
[[ "$size_out" == "medium (900x700)" ]] || fail "window-size.sh reads the preset (got: $size_out)"
pass "window-size.sh reads the preset"
if ! size_out="$(bash "$ROOT/scripts/window-size.sh" --port "$PORT" large 2>&1)"; then
  fail "window-size.sh sets the preset"
fi
if [[ "$(cat "$TMP_HOME/window-size.json")" != *'"preset": "large"'* ]]; then
  fail "window-size.sh sets the preset"
fi
pass "window-size.sh sets the preset"
bash "$ROOT/scripts/window-size.sh" --port "$PORT" medium >/dev/null 2>&1
if bash "$ROOT/scripts/window-size.sh" --port "$PORT" huge >/dev/null 2>&1; then
  fail "window-size.sh refuses a bad preset"
else
  [[ $? -eq 2 ]] && pass "window-size.sh refuses a bad preset" || fail "window-size.sh refuses a bad preset"
fi
if [[ "$(cat "$TMP_HOME/window-size.json")" != *'"preset": "medium"'* ]]; then
  fail "window-size.sh keeps the preset after a bad value"
fi
pass "window-size.sh keeps the preset after a bad value"

# An exact size is saved instead of a preset, and the script can set it too.
http_check "POST /api/window-size exact size" POST /api/window-size '{"size":"1024x768"}'
if [[ "$(cat "$TMP_HOME/response.json")" != *'"size":"1024x768"'* ||
      "$(cat "$TMP_HOME/response.json")" != *'"preset":"custom"'* ||
      "$(cat "$TMP_HOME/window-size.json")" != *'"size": "1024x768"'* ]]; then
  fail "POST /api/window-size exact size"
fi
pass "POST /api/window-size exact size"
if ! size_out="$(bash "$ROOT/scripts/window-size.sh" --port "$PORT" 2>&1)"; then
  fail "window-size.sh reads an exact size"
fi
[[ "$size_out" == "custom (1024x768)" ]] || fail "window-size.sh reads an exact size (got: $size_out)"
pass "window-size.sh reads an exact size"
if ! size_out="$(bash "$ROOT/scripts/window-size.sh" --port "$PORT" 1280x720 2>&1)"; then
  fail "window-size.sh sets an exact size"
fi
[[ "$(cat "$TMP_HOME/window-size.json")" == *'"size": "1280x720"'* ]] ||
  fail "window-size.sh sets an exact size"
pass "window-size.sh sets an exact size"
if bash "$ROOT/scripts/window-size.sh" --port "$PORT" 10x10 >/dev/null 2>&1; then
  fail "window-size.sh refuses a size out of range"
else
  [[ $? -eq 2 ]] && pass "window-size.sh refuses a size out of range" || fail "window-size.sh refuses a size out of range"
fi
[[ "$(cat "$TMP_HOME/window-size.json")" == *'"size": "1280x720"'* ]] ||
  fail "window-size.sh keeps the size after a bad value"
pass "window-size.sh keeps the size after a bad value"
bad_code="$(curl -s -o "$TMP_HOME/response.json" -w '%{http_code}' -m 5 \
  -X POST -H 'Content-Type: application/json' \
  -d '{"size":"huge"}' "$API/api/window-size" 2>/dev/null)"
if [[ "$bad_code" == 4* ]] &&
      [[ "$(cat "$TMP_HOME/window-size.json")" == *'"size": "1280x720"'* ]]; then
  pass "POST /api/window-size refuses a bad size"
else
  fail "POST /api/window-size refuses a bad size (HTTP $bad_code)"
fi
bash "$ROOT/scripts/window-size.sh" --port "$PORT" medium >/dev/null 2>&1
if [[ "$(cat "$TMP_HOME/window-size.json")" == *'"preset": "medium"'* &&
      "$(cat "$TMP_HOME/window-size.json")" != *'"size"'* ]]; then
  pass "a preset replaces a saved exact size"
else
  fail "a preset replaces a saved exact size"
fi
http_check "GET /api/instances" GET /api/instances
http_check "POST /api/instances" POST /api/instances '{"name":"smoke-test"}'
http_check "GET /api/instances after create" GET /api/instances

if [[ "$(cat "$TMP_HOME/response.json")" != *'"smoke-test"'* ]]; then
  fail "created instance not listed in /api/instances"
fi
pass "created instance present in /api/instances"
if [[ "$(cat "$TMP_HOME/response.json")" != *'"display_error":""'* ||
      "$(cat "$TMP_HOME/response.json")" != *'"display_restarts":0'* ||
      "$(cat "$TMP_HOME/response.json")" != *'"boot_error":""'* ||
      "$(cat "$TMP_HOME/response.json")" != *'"boot_ms":0'* ]]; then
  fail "instance summary display recovery fields"
fi
pass "instance summary boot and display fields"
http_check "GET /api/status instance boot fields" GET /api/status
if [[ "$(cat "$TMP_HOME/response.json")" != *'"boot_error":""'* ||
      "$(cat "$TMP_HOME/response.json")" != *'"boot_ms":0'* ]]; then
  fail "GET /api/status instance boot fields"
fi
pass "GET /api/status instance boot fields"

code="$(curl -s -o "$TMP_HOME/response.json" -w '%{http_code}' -m 5 -X POST \
  -H 'Content-Type: application/json' -d '{"package":"org.example.game"}' \
  "$API/api/instances/missing/own-window")"
if [ "$code" != "404" ] || [[ "$(cat "$TMP_HOME/response.json")" != *'"error":"instance not found"'* ]]; then
  fail "POST /api/instances/:id/own-window route"
fi
pass "POST /api/instances/:id/own-window route"

http_check "GET /api/farm" GET /api/farm
if ! python3 - "$TMP_HOME/response.json" <<'PY'
import json
import sys
with open(sys.argv[1], encoding="utf-8") as source:
    data = json.load(source)
farm = data.get("farm", {})
defaults = farm.get("defaults", {})
if defaults.get("cpus") != 1 or defaults.get("mem_mb") != 1536:
    raise SystemExit(1)
if not isinstance(farm.get("max_instances"), int) or farm["max_instances"] < 1:
    raise SystemExit(1)
if not isinstance(farm.get("kvm"), bool) or not isinstance(farm.get("mem_available_mb"), int):
    raise SystemExit(1)
for item in data.get("instances", []):
    if not str(item.get("mac", "")).startswith("52:54:00:"):
        raise SystemExit(1)
    for key in ("state", "boot_progress", "pid", "adb_port", "rss_kb", "cpu_pct", "last_frame_ms"):
        if key not in item:
            raise SystemExit(1)
PY
then
  fail "GET /api/farm fields"
fi
pass "GET /api/farm defaults and instance farm fields"

code="$(curl -s -o "$TMP_HOME/response.json" -w '%{http_code}' -m 5 -X POST \
  -H 'Content-Type: application/json' -d '{"count":0}' "$API/api/farm/start")"
if [ "$code" != "400" ] || [[ "$(cat "$TMP_HOME/response.json")" != *'farm count'* ]]; then
  fail "POST /api/farm/start rejects count 0"
fi
pass "POST /api/farm/start rejects an invalid count"

code="$(curl -s -o "$TMP_HOME/response.json" -w '%{http_code}' -m 10 -X POST \
  -H 'Content-Type: application/json' -d '{"count":2}' "$API/api/farm/start")"
if ! python3 - "$code" "$TMP_HOME/response.json" <<'PY'
import json
import sys
status = int(sys.argv[1])
with open(sys.argv[2], encoding="utf-8") as source:
    data = json.load(source)
if status == 200:
    items = data.get("instances", [])
    if not data.get("ok") or len(items) != 2:
        raise SystemExit(1)
    ids = {item.get("id") for item in items}
    ports = {item.get("adb_port") for item in items}
    macs = {item.get("mac") for item in items}
    if len(ids) != 2 or len(ports) != 2 or len(macs) != 2:
        raise SystemExit(1)
    for item in items:
        if not item.get("name") or not str(item.get("mac", "")).startswith("52:54:00:"):
            raise SystemExit(1)
elif status == 409:
    message = str(data.get("error", "")).lower()
    if not any(word in message for word in ("kvm", "memory", "slot")):
        raise SystemExit(1)
else:
    raise SystemExit(1)
PY
then
  fail "POST /api/farm/start count 2"
fi
if [ "$code" = "200" ]; then
  pass "POST /api/farm/start creates 2 instances with unique ports and MACs"
  http_check "POST /api/farm/stop" POST /api/farm/stop '{}'
else
  pass "POST /api/farm/start refuses clearly without KVM slots or memory (HTTP $code)"
fi

THUMB_ID="$(python3 - "$TMP_HOME/instances.json" <<'PY'
import json
import sys
with open(sys.argv[1], encoding="utf-8") as source:
    items = json.load(source)
print(items[-1]["id"] if items else "")
PY
)"
[ -n "$THUMB_ID" ] || fail "created instance id for thumbnail test"
code="$(curl -s -o "$TMP_HOME/response.json" -w '%{http_code}' -m 5 \
  "$API/api/instances/$THUMB_ID/thumbnail")"
if [ "$code" != "404" ] || [[ "$(cat "$TMP_HOME/response.json")" != *'no frame yet'* ]]; then
  fail "GET /api/instances/:id/thumbnail without a frame"
fi
pass "GET /api/instances/:id/thumbnail without a frame"
