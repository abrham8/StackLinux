#!/bin/bash
# End-to-end beta check on a real machine.
#
# It starts the daemon if it is not running, creates and boots one instance,
# measures the display frame rate, opens one app in its own desktop window and
# writes a small report. Everything it needs is in this repo.
#
#   bash scripts/verify-beta.sh                       # boot, measure, own window with Settings
#   bash scripts/verify-beta.sh --apk game.apk        # also install the game and open it
#   bash scripts/verify-beta.sh --dry-run             # print the plan only
#
# Exit codes: 0 all checks passed, 1 a check failed, 2 bad arguments.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

PORT="${SL_PORT:-19400}"
INSTANCE="beta"
APK=""
PACKAGE="com.android.settings"
LABEL="Settings"
WAIT_MIN="${SL_VERIFY_WAIT_MIN:-20}"
BACKEND="qemu"
CPUS=4
MEM_MB=4096
BENCH_SEC="${SL_VERIFY_BENCH_SEC:-10}"
SKIP_INSTALL=0
DRY_RUN=0
BASE="http://127.0.0.1:$PORT"

usage() {
  cat <<EOF
Usage: bash scripts/verify-beta.sh [options]

  --apk <file.apk>       install this APK into the instance and open it
  --package <name>       package to open in its own window (default com.android.settings)
  --label <name>         window title for the package (default "Settings")
  --instance <id>        instance id to use (default beta)
  --port <n>             daemon port (default \$SL_PORT or 19400)
  --wait <minutes>       how long to wait for the instance to boot (default 20)
  --backend <name>       backend for a new instance: qemu or waydroid (default qemu)
  --cpus <n>             vCPUs for a new instance (default 4)
  --mem <MB>             memory for a new instance in MB (default 4096)
  --bench <seconds>      how long to measure the display frame rate (default 10)
  --skip-install         do not run scripts/install.sh when the image is missing
  --dry-run              print the plan and exit
  -h, --help             show this text
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --apk) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; APK="$2"; shift 2 ;;
    --package) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; PACKAGE="$2"; shift 2 ;;
    --label) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; LABEL="$2"; shift 2 ;;
    --instance) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; INSTANCE="$2"; shift 2 ;;
    --port) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; PORT="$2"; shift 2 ;;
    --wait) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; WAIT_MIN="$2"; shift 2 ;;
    --backend) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; BACKEND="$2"; shift 2 ;;
    --cpus) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; CPUS="$2"; shift 2 ;;
    --mem) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; MEM_MB="$2"; shift 2 ;;
    --skip-install) SKIP_INSTALL=1; shift ;;
    --bench) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; BENCH_SEC="$2"; shift 2 ;;
    --dry-run) DRY_RUN=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

if [[ ! "$PORT" =~ ^[0-9]+$ ]] || (( 10#$PORT < 1 || 10#$PORT > 65535 )); then
  echo "Port must be a number from 1 to 65535." >&2
  exit 2
fi
if [[ ! "$WAIT_MIN" =~ ^[0-9]+$ ]] || (( 10#$WAIT_MIN < 1 )); then
  echo "Wait minutes must be a positive number." >&2
  exit 2
fi
if [ "$BACKEND" != "qemu" ] && [ "$BACKEND" != "waydroid" ]; then
  echo "Backend must be qemu or waydroid." >&2
  exit 2
fi
if [[ ! "$CPUS" =~ ^[0-9]+$ ]] || (( 10#$CPUS < 1 )); then
  echo "CPUs must be a positive number." >&2
  exit 2
fi
if [[ ! "$MEM_MB" =~ ^[0-9]+$ ]] || (( 10#$MEM_MB < 512 )); then
  echo "Memory must be a number of MB from 512 or more." >&2
  exit 2
fi
if [[ ! "$BENCH_SEC" =~ ^[0-9]+$ ]] || (( 10#$BENCH_SEC < 2 )); then
  echo "Bench seconds must be a number from 2 or more." >&2
  exit 2
fi
BASE="http://127.0.0.1:$PORT"

PASS=0
FAILED=""
pass() { PASS=$((PASS + 1)); printf 'PASS: %s\n' "$*"; }
fail() { FAILED="$FAILED$*; "; printf 'FAIL: %s\n' "$*" >&2; }
note() { printf 'info: %s\n' "$*"; }

if (( DRY_RUN )); then
  note "root: $ROOT"
  note "daemon: $BASE (start bin/stacklinuxd on port $PORT if it is not running)"
  note "instance: $INSTANCE (create it with backend $BACKEND, $CPUS vCPU, $MEM_MB MB and boot it, wait up to $WAIT_MIN min)"
  note "benchmark: 3 s warm-up, then ${BENCH_SEC} s of display frames"
  [ -n "$APK" ] && note "install: $APK"
  note "own window: $PACKAGE ($LABEL - StackLinux)"
  note "report: logs/verify-beta.json"
  exit 0
fi

for tool in curl python3; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "$tool is required; install it with: sudo apt install $tool" >&2
    exit 1
  fi
done

api() { # api METHOD PATH [BODY]
  local method="$1" path="$2" body="${3:-}"
  if [ -n "$body" ]; then
    curl -sS -m 120 -X "$method" -H 'Content-Type: application/json' -d "$body" "$BASE$path"
  else
    curl -sS -m 120 -X "$method" "$BASE$path"
  fi
}

json_field() { # json_field JSON KEY
  python3 -c 'import json,sys
try: d=json.load(sys.stdin)
except Exception: print(""); raise SystemExit(0)
k=sys.argv[1]
for part in k.split("."):
    if isinstance(d, dict) and part in d: d=d[part]
    else: d=""; break
print(d if not isinstance(d, bool) else str(d).lower())' "$2" <<<"$1"
}

mkdir -p logs
DAEMON_STARTED=0

# 1. The image must be there, or install it first.
if [ ! -f data/system/sysdisk.img ]; then
  if (( SKIP_INSTALL )); then
    fail "no Android image in data/ and --skip-install was given"
  elif [ -x scripts/install.sh ] || [ -f scripts/install.sh ]; then
    note "Android image missing, running scripts/install.sh (this downloads about 920 MB)"
    if bash scripts/install.sh; then pass "install.sh"; else fail "install.sh"; fi
  else
    fail "scripts/install.sh is missing"
  fi
else
  pass "Android image present"
fi

if [ -n "$FAILED" ]; then
  echo "Stopped early: $FAILED" >&2
  exit 1
fi

# 2. The daemon must answer.
if api GET /api/status >/dev/null 2>&1; then
  pass "daemon already running on port $PORT"
else
  if [ ! -x bin/stacklinuxd ] && [ ! -f bin/stacklinuxd ]; then
    fail "bin/stacklinuxd is missing"
  else
    note "starting the daemon on port $PORT"
    SL_HOME="$ROOT/data" nohup bash bin/stacklinuxd --port "$PORT" >logs/daemon.out 2>&1 &
    DAEMON_STARTED=$!
    for _ in $(seq 1 40); do
      api GET /api/status >/dev/null 2>&1 && break
      sleep 0.5
    done
    if api GET /api/status >/dev/null 2>&1; then pass "daemon started"; else fail "daemon did not start (see logs/daemon.out)"; fi
  fi
fi

cleanup() {
  if (( DAEMON_STARTED > 0 )) && kill -0 "$DAEMON_STARTED" 2>/dev/null; then
    api POST "/api/instances/$INSTANCE/stop" >/dev/null 2>&1 || true
    kill "$DAEMON_STARTED" 2>/dev/null || true
  fi
}
trap cleanup EXIT

if [ -n "$FAILED" ]; then
  echo "Stopped early: $FAILED" >&2
  exit 1
fi

# 3. The instance must exist and boot.
status="$(api GET /api/status)"
have_instance="$(python3 -c 'import json,sys
try: d=json.loads(sys.argv[2] or "{}")
except Exception: print(0); raise SystemExit(0)
print(sum(1 for i in d.get("instances", []) if i.get("id") == sys.argv[1]))' "$INSTANCE" "$status" 2>/dev/null || echo 0)"
if [ "${have_instance:-0}" = "0" ]; then
  note "creating instance $INSTANCE (backend $BACKEND)"
  created="$(api POST /api/instances "{\"id\":\"$INSTANCE\",\"name\":\"StackLinux Beta\",\"backend\":\"$BACKEND\",\"cpus\":$CPUS,\"mem_mb\":$MEM_MB,\"width\":800,\"height\":600,\"renderer\":\"auto\"}")"
  if [ "$(json_field "$created" ok)" = "true" ]; then pass "create instance"; else fail "create instance: $(json_field "$created" error)"; fi
else
  pass "instance $INSTANCE exists"
fi

if [ -z "$FAILED" ]; then
  if [ "$(json_field "$(api GET "/api/instances/$INSTANCE")" instance.state)" != "running" ]; then
    note "starting instance $INSTANCE (the first boot is slow without KVM)"
    api POST "/api/instances/$INSTANCE/start" >/dev/null
  fi
  deadline=$(( $(date +%s) + WAIT_MIN * 60 ))
  online=0
  last=""
  while [ "$(date +%s)" -lt "$deadline" ]; do
    inst="$(api GET "/api/instances/$INSTANCE" 2>/dev/null || echo '{}')"
    last="$(json_field "$inst" instance.state)"
    if [ "$(json_field "$inst" instance.boot_completed)" = "true" ]; then online=1; break; fi
    if [ "$last" = "stopped" ] || [ "$last" = "error" ]; then break; fi
    sleep 5
  done
  if (( online )); then pass "instance $INSTANCE booted"; else fail "instance $INSTANCE did not boot (state: ${last:-unknown})"; fi
fi

# 4. Display path, input mode and frame rate.
display_path="$(json_field "$(api GET /api/status)" display_path)"
note "display path: ${display_path:-unknown}"
if [ -z "$FAILED" ]; then
  # A bench started right after boot reads the slow first frames, so warm the
  # display up first and throw that number away.
  note "warming up the display for 3 s"
  api POST /api/bench "{\"instance\":\"$INSTANCE\",\"seconds\":3}" >/dev/null || true
  bench="$(api POST /api/bench "{\"instance\":\"$INSTANCE\",\"seconds\":$BENCH_SEC}")"
  fps="$(json_field "$bench" display.fps)"
  avg="$(json_field "$bench" display.avg_frame_ms)"
  if [ -n "$fps" ]; then pass "display frames: ${fps} fps (avg ${avg:-?} ms)"; else fail "benchmark returned no frame rate"; fi
fi

# 5. The APK, if one was given.
if [ -n "$APK" ] && [ -z "$FAILED" ]; then
  if [ ! -f "$APK" ]; then
    fail "APK not found: $APK"
  else
    note "installing $APK"
    if bash scripts/add-app.sh "$APK" --instance "$INSTANCE"; then pass "add-app.sh"; else fail "add-app.sh"; fi
  fi
fi

# 6. An app in its own resizable desktop window.
if [ -z "$FAILED" ]; then
  own="$(api POST "/api/instances/$INSTANCE/own-window" "{\"package\":\"$PACKAGE\",\"label\":\"$LABEL\"}")"
  if [ "$(json_field "$own" started)" = "true" ]; then
    pass "own window opened for $PACKAGE"
    sleep 3
    if command -v xdotool >/dev/null 2>&1; then
      wid="$(DISPLAY="${DISPLAY:-:0}" xdotool search --name "$LABEL - StackLinux" 2>/dev/null | head -1 || true)"
      if [ -n "$wid" ]; then
        pass "own window found on the desktop (id $wid)"
        DISPLAY="${DISPLAY:-:0}" xdotool windowsize "$wid" 1000 700 2>/dev/null || true
        if command -v import >/dev/null 2>&1; then
          DISPLAY="${DISPLAY:-:0}" import -window "$wid" logs/own-window.png 2>/dev/null \
            && note "screenshot: logs/own-window.png"
        fi
      else
        fail "own window did not appear on the desktop"
      fi
    else
      note "xdotool is not installed, so the window was not checked on the desktop"
    fi
  else
    fail "own window: $(json_field "$own" error)"
  fi
fi

# 7. Report.
inst="$(api GET "/api/instances/$INSTANCE" 2>/dev/null || echo '{}')"
python3 - "$INSTANCE" "$PORT" "$inst" "${fps:-}" "${avg:-}" "$FAILED" <<'PY' >logs/verify-beta.json
import json, sys
instance = json.loads(sys.argv[3] or "{}").get("instance") or {}
fps = sys.argv[4]
report = {
    "instance": sys.argv[1],
    "port": int(sys.argv[2]),
    "ok": not sys.argv[6].strip(),
    "problems": [p.strip() for p in sys.argv[6].split(";") if p.strip()],
    "state": instance.get("state", ""),
    "backend": instance.get("backend", ""),
    "accel": instance.get("accel", ""),
    "renderer": instance.get("renderer", ""),
    "display_path": instance.get("display_path", ""),
    "input_mode": instance.get("input_mode", ""),
    "boot_ms": instance.get("boot_ms", 0),
    "fps": float(fps) if fps else None,
    "avg_frame_ms": float(sys.argv[5]) if sys.argv[5] else None,
}
print(json.dumps(report, indent=2))
PY
note "report: logs/verify-beta.json"

echo
if [ -n "$FAILED" ]; then
  echo "Beta check FAILED: $FAILED" >&2
  exit 1
fi
echo "Beta check PASSED: $PASS checks"
