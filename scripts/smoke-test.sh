#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

pass() { printf 'PASS: %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

TMP_HOME=""
DAEMON_PID=""
cleanup() {
  if [ -n "$DAEMON_PID" ] && kill -0 "$DAEMON_PID" 2>/dev/null; then
    kill "$DAEMON_PID" 2>/dev/null || true
    wait "$DAEMON_PID" 2>/dev/null || true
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

if [ ! -x "$ROOT/build/stacklinux-launcher" ]; then
  if ! make -C "$ROOT/launcher" >/dev/null; then
    fail "build launcher"
  fi
  pass "build launcher"
else
  pass "build launcher (already built)"
fi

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
g++ -std=c++17 -O2 -o "$TMP_HOME/own_window_geometry_test" \
  "$ROOT/viewer/own_window_geometry_test.cpp" || fail "build own-window geometry test"
"$TMP_HOME/own_window_geometry_test" || fail "own-window geometry test"
pass "own-window geometry persistence"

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
http_check "GET /api/instances" GET /api/instances
http_check "POST /api/instances" POST /api/instances '{"name":"smoke-test"}'
http_check "GET /api/instances after create" GET /api/instances

if [[ "$(cat "$TMP_HOME/response.json")" != *'"smoke-test"'* ]]; then
  fail "created instance not listed in /api/instances"
fi
pass "created instance present in /api/instances"

code="$(curl -s -o "$TMP_HOME/response.json" -w '%{http_code}' -m 5 -X POST \
  -H 'Content-Type: application/json' -d '{"package":"org.example.game"}' \
  "$API/api/instances/missing/own-window")"
if [ "$code" != "404" ] || [[ "$(cat "$TMP_HOME/response.json")" != *'"error":"instance not found"'* ]]; then
  fail "POST /api/instances/:id/own-window route"
fi
pass "POST /api/instances/:id/own-window route"
