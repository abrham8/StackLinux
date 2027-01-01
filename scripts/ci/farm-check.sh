#!/usr/bin/env bash
# Farm mode check.
#
# Boot check runs this after the guest is online. It makes the daemon start one
# extra Android instance through the farm API, waits for that instance to come
# online, reads its launcher thumbnail, and then stops the whole farm.
#
# The point is to prove the farm path on a real host: the count and memory
# limits, the instance naming, the thumbnail endpoint and the stop call. Farm
# mode was merged in v0.1.21-beta after unit-level tests only.
#
# Environment:
#   SL_URL          daemon base URL (default http://127.0.0.1:19400)
#   FARM_WAIT_MIN   minutes to wait for the farm instance to come online (15)
#   FARM_MEM_MB     memory per farm instance (1024)
#
# Exit codes: 0 pass or skip (no KVM), 1 a check failed.

set -u

URL="${SL_URL:-http://127.0.0.1:19400}"
WAIT_MIN="${FARM_WAIT_MIN:-15}"
MEM_MB="${FARM_MEM_MB:-1024}"
LOG="logs/farm.log"
mkdir -p logs
: > "$LOG"

say() { echo "$*" | tee -a "$LOG"; }
fail() { say "FAIL: $*"; exit 1; }

# GET a URL, print the body, and return the HTTP code through a file so both
# curl's exit code and the status stay visible in the log.
http_code() { curl -sS -o /dev/null -m 20 -w '%{http_code}' "$@" 2>/dev/null || echo 000; }

say "farm check: daemon at $URL"

# 1. Does this host support farm mode at all? A runner without KVM cannot start
# an instance, and the daemon says so with a 409. Skip instead of failing.
INFO="$(curl -fsS -m 20 "$URL/api/farm" 2>/dev/null)" || fail "cannot read $URL/api/farm"
say "farm info: $INFO"
KVM="$(printf '%s' "$INFO" | python3 -c 'import json,sys; print(json.load(sys.stdin)["farm"]["kvm"])' 2>/dev/null || echo unknown)"
MAXI="$(printf '%s' "$INFO" | python3 -c 'import json,sys; print(json.load(sys.stdin)["farm"]["max_instances"])' 2>/dev/null || echo '')"
say "farm check: kvm=$KVM max_instances=${MAXI:-unknown}"
if [ "$KVM" != "True" ]; then
  say "SKIP: farm mode needs KVM and this host does not have it"
  exit 0
fi

# 2. A count outside the limit must be refused with 400, not accepted quietly.
CODE="$(http_code -X POST -H 'Content-Type: application/json' -d '{"count":0}' "$URL/api/farm/start")"
say "farm check: count=0 gives http $CODE (want 400)"
[ "$CODE" = "400" ] || fail "count=0 was not refused with 400 (got $CODE)"

# 3. Start one small instance and find its id.
BODY="$(curl -sS -m 60 -w '\n%{http_code}' -X POST -H 'Content-Type: application/json' \
  -d "{\"count\":1,\"cpus\":1,\"mem_mb\":$MEM_MB}" "$URL/api/farm/start" 2>/dev/null)" || fail "farm start request failed"
CODE="$(printf '%s' "$BODY" | tail -n1)"
JSON="$(printf '%s' "$BODY" | sed '$d')"
say "farm start: http $CODE body $JSON"
[ "$CODE" = "200" ] || fail "farm start gave http $CODE"
ID="$(printf '%s' "$JSON" | python3 -c 'import json,sys; d=json.load(sys.stdin); print(d["instances"][0]["id"])' 2>/dev/null || true)"
[ -n "$ID" ] || fail "farm start returned no instance id"
case "$ID" in farm-*) ;; *) fail "farm instance id is not farm-*: $ID" ;; esac
say "farm check: started $ID"

# 4. Wait for it to come online. A farm instance boots the same image as the
# main one, so this takes about as long as the first boot did.
DEADLINE=$(( $(date +%s) + WAIT_MIN * 60 ))
STATE=""
while [ "$(date +%s)" -lt "$DEADLINE" ]; do
  # The state lives under "instance" in the reply, not at the top level.
  STATE="$(curl -fsS -m 20 "$URL/api/instances/$ID" 2>/dev/null \
    | python3 -c 'import json,sys; d=json.load(sys.stdin); print(d.get("instance",{}).get("state",""))' 2>/dev/null || echo '')"
  say "farm check: $ID state=${STATE:-?} at $(date -u +%H:%M:%S)"
  case "$STATE" in
    online) break ;;
    offline|stopped|error) fail "$ID ended in state $STATE" ;;
  esac
  sleep 20
done
if [ "$STATE" != "online" ]; then
  say "farm now: $(curl -fsS -m 20 "$URL/api/farm" 2>/dev/null || echo unavailable)"
  tail -n 20 "$LOG" >/dev/null 2>&1 || true
  fail "$ID did not come online in $WAIT_MIN minutes (last state ${STATE:-unknown})"
fi

# 5. The launcher reads one thumbnail per instance, about one frame per second.
# The endpoint answers a raw RGB image (width x height x 3 bytes) and puts the
# size in X-Width and X-Height, so check the size matches and the picture is
# not an empty black box.
HEADERS="logs/farm-thumb.headers"
# The endpoint answers 404 until the guest has sent its first frame, so give it
# a couple of minutes after online instead of failing on the first try.
THUMB_DEADLINE=$(( $(date +%s) + 120 ))
while :; do
  CODE="$(curl -sS -o logs/farm-thumb.rgb -D "$HEADERS" -m 30 -w '%{http_code}' \
    "$URL/api/instances/$ID/thumbnail" 2>/dev/null || echo 000)"
  say "farm check: thumbnail http $CODE, $(stat -c %s logs/farm-thumb.rgb 2>/dev/null || echo 0) bytes"
  [ "$CODE" = "200" ] && break
  [ "$(date +%s)" -lt "$THUMB_DEADLINE" ] || fail "thumbnail gave http $CODE (want 200)"
  sleep 10
done
grep -qi 'content-type: application/octet-stream' "$HEADERS" || fail "thumbnail is not served as raw RGB bytes"
TW="$(grep -i '^x-width:' "$HEADERS" | tr -dc '0-9')"
TH="$(grep -i '^x-height:' "$HEADERS" | tr -dc '0-9')"
SIZE="$(stat -c %s logs/farm-thumb.rgb 2>/dev/null || echo 0)"
case "$TW" in ''|*[!0-9]*) fail "thumbnail has no X-Width header" ;; esac
case "$TH" in ''|*[!0-9]*) fail "thumbnail has no X-Height header" ;; esac
WANT=$(( TW * TH * 3 ))
say "farm check: thumbnail ${TW}x${TH}, $SIZE bytes (want $WANT)"
[ "$SIZE" = "$WANT" ] || fail "thumbnail body is $SIZE bytes, want $WANT for ${TW}x${TH} RGB"
# A thumbnail of a booted guest is not one flat colour. Count the distinct
# pixels on a coarse grid so a black or white box fails.
python3 - logs/farm-thumb.rgb "$TW" "$TH" <<'PY' || fail "thumbnail has no picture in it (flat colour)"
import sys
path, tw, th = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
data = open(path, "rb").read()
seen = set()
for y in range(0, th, 4):
    row = y * tw * 3
    for x in range(0, tw, 4):
        i = row + x * 3
        seen.add(data[i:i + 3])
print(f"farm check: thumbnail has {len(seen)} distinct colours on the sample grid")
sys.exit(0 if len(seen) >= 8 else 1)
PY

# 6. Stop the whole farm. This also stops the main instance, which the next
# step does anyway, so the run stays clean.
CODE="$(http_code -X POST "$URL/api/farm/stop")"
say "farm check: farm stop gives http $CODE (want 200)"
[ "$CODE" = "200" ] || fail "farm stop gave http $CODE"

# 7. Nothing may be left running after stop.
LEFT="$(curl -fsS -m 20 "$URL/api/farm" 2>/dev/null \
  | python3 -c 'import json,sys; print(json.load(sys.stdin)["farm"]["running"])' 2>/dev/null || echo '')"
say "farm check: running after stop = ${LEFT:-unknown} (want 0)"
[ "$LEFT" = "0" ] || fail "the farm still reports ${LEFT:-unknown} running instance(s) after stop"

say "PASS: farm mode started, showed and stopped a real instance"
{
  echo "### Farm mode check"
  echo ""
  echo "- started \`$ID\` (1 vCPU, $MEM_MB MB) through \`POST /api/farm/start\`"
  echo "- instance reached state online"
  echo "- thumbnail served as a raw RGB image (${TW}x${TH}, $SIZE bytes)"
  echo "- \`POST /api/farm/stop\` left 0 running instances"
} >> "${GITHUB_STEP_SUMMARY:-/dev/null}"
exit 0
