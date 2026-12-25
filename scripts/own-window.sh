#!/bin/bash
set -euo pipefail

usage() {
  echo "Usage: bash scripts/own-window.sh [--port <port>] [--wait <seconds>] <instance> <package>" >&2
  exit 2
}

port="${SL_PORT:-19400}"
wait_seconds=60
while (($#)); do
  case "$1" in
    --port)
      (($# >= 2)) || usage
      port="$2"
      shift 2
      ;;
    --wait)
      (($# >= 2)) || usage
      wait_seconds="$2"
      shift 2
      ;;
    --help|-h)
      usage
      ;;
    --*)
      usage
      ;;
    *)
      break
      ;;
  esac
done
(($# == 2)) || usage
instance="$1"
package="$2"
[[ "$instance" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "Invalid instance: $instance" >&2; exit 2; }
[[ "$package" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "Invalid package: $package" >&2; exit 2; }
[[ "$port" =~ ^[0-9]+$ ]] && ((port > 0 && port <= 65535)) || {
  echo "Invalid port: $port" >&2
  exit 2
}
[[ "$wait_seconds" =~ ^[0-9]+$ ]] || { echo "Invalid wait duration: $wait_seconds" >&2; exit 2; }

api="http://127.0.0.1:$port"
deadline=$((SECONDS + wait_seconds))
while :; do
  status="$(curl -fsS -m 5 "$api/api/status" 2>/dev/null)" || {
    if ((SECONDS >= deadline)); then
      echo "Could not reach StackLinux daemon at $api" >&2
      exit 1
    fi
    sleep 1
    continue
  }
  if printf '%s' "$status" | python3 -c '
import json, sys
data = json.load(sys.stdin)
instance_id = sys.argv[1]
raise SystemExit(0 if any(
    item.get("id") == instance_id and item.get("boot_completed") is True
    for item in data.get("instances", [])
) else 1)
' "$instance"; then
    break
  fi
  if ((SECONDS >= deadline)); then
    echo "Instance $instance did not finish booting within ${wait_seconds}s" >&2
    exit 1
  fi
  sleep 1
done

body="$(python3 - "$package" <<'PY'
import json, sys
print(json.dumps({"package": sys.argv[1]}))
PY
)"
reply="$(curl -sS -m 30 -X POST -H 'Content-Type: application/json' \
  -d "$body" "$api/api/instances/$instance/own-window")" || {
  echo "Could not request own window from StackLinux daemon" >&2
  exit 1
}
printf '%s\n' "$reply"
printf '%s' "$reply" | python3 -c '
import json, sys
try:
    result = json.load(sys.stdin)
except Exception:
    raise SystemExit(1)
raise SystemExit(0 if result.get("ok") is True else 1)
'
