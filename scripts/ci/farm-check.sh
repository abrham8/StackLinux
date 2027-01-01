#!/usr/bin/env bash
# Farm mode check.
#
# Boot check runs this after the guest is online. It makes the daemon start two
# extra Android instances through the farm API, waits for both to come online,
# reads a launcher thumbnail from each, and then stops the whole farm.
#
# The point is to prove the farm path on a real host with more than one instance:
# the count and memory limits, the instance naming, the thumbnail endpoint and
# the stop call. Farm mode was merged in v0.1.21-beta after unit-level tests
# only; the first real run proved one extra instance, this proves two.
#
# Environment:
#   SL_URL          daemon base URL (default http://127.0.0.1:19400)
#   FARM_WAIT_MIN   minutes to wait for the farm instances to come online (15)
#   FARM_MEM_MB     memory per farm instance (1024)
#   FARM_COUNT      how many extra instances to start (2, at least 2)
#
# Exit codes: 0 pass or skip (no KVM), 1 a check failed.

set -u

URL="${SL_URL:-http://127.0.0.1:19400}"
WAIT_MIN="${FARM_WAIT_MIN:-15}"
MEM_MB="${FARM_MEM_MB:-1024}"
COUNT="${FARM_COUNT:-2}"
LOG="logs/farm.log"
mkdir -p logs
: > "$LOG"

say() { echo "$*" | tee -a "$LOG"; }
fail() { say "FAIL: $*"; exit 1; }

# GET a URL, print the body, and return the HTTP code through a file so both
# curl's exit code and the status stay visible in the log.
# curl with -w still prints 000 when the transfer fails, so no fallback echo is
# needed here; adding one printed 000000 instead of 000.
http_code() { curl -sS -o /dev/null -m 20 -w '%{http_code}' "$@" 2>/dev/null; }

say "farm check: daemon at $URL"

# 1. Does this host support farm mode at all? A runner without KVM cannot start
# an instance, and the daemon says so with a 409. Skip instead of failing.
INFO="$(curl -fsS -m 20 "$URL/api/farm" 2>/dev/null)" || fail "cannot read $URL/api/farm"
say "farm info: $INFO"
KVM="$(printf '%s' "$INFO" | python3 -c 'import json,sys; print(json.load(sys.stdin)["farm"]["kvm"])' 2>/dev/null || echo unknown)"
MAXI="$(printf '%s' "$INFO" | python3 -c 'import json,sys; print(json.load(sys.stdin)["farm"]["max_instances"])' 2>/dev/null || echo '')"
say "farm check: kvm=$KVM max_instances=${MAXI:-unknown} wanted=$COUNT"
if [ "$KVM" != "True" ]; then
  say "SKIP: farm mode needs KVM and this host does not have it"
  exit 0
fi
# The daemon has the last word on the count. Ask for as many as it allows, but
# never fewer than two, since one instance alone is already proven.
case "$MAXI" in
  ''|*[!0-9]*) : ;;
  *)
    if [ "$MAXI" -lt 2 ]; then
      say "SKIP: daemon max_instances is $MAXI, so two instances cannot be tested"
      exit 0
    fi
    if [ "$COUNT" -gt "$MAXI" ]; then
      say "farm check: daemon allows $MAXI instances, so asking for $MAXI instead of $COUNT"
      COUNT="$MAXI"
    fi
    ;;
esac

# 2. A count outside the limit must be refused with 400, not accepted quietly.
CODE="$(http_code -X POST -H 'Content-Type: application/json' -d '{"count":0}' "$URL/api/farm/start")"
say "farm check: count=0 gives http $CODE (want 400)"
[ "$CODE" = "400" ] || fail "count=0 was not refused with 400 (got $CODE)"

# 3. Start COUNT small instances and find their ids.
BODY="$(curl -sS -m 120 -w '\n%{http_code}' -X POST -H 'Content-Type: application/json' \
  -d "{\"count\":$COUNT,\"cpus\":1,\"mem_mb\":$MEM_MB}" "$URL/api/farm/start" 2>/dev/null)" || fail "farm start request failed"
CODE="$(printf '%s' "$BODY" | tail -n1)"
JSON="$(printf '%s' "$BODY" | sed '$d')"
say "farm start: http $CODE body $JSON"
[ "$CODE" = "200" ] || fail "farm start gave http $CODE"
IDS="$(printf '%s' "$JSON" | python3 -c 'import json,sys; d=json.load(sys.stdin); print(" ".join(i["id"] for i in d["instances"]))' 2>/dev/null || true)"
[ -n "$IDS" ] || fail "farm start returned no instance ids"
GOT=0
for ID in $IDS; do
  case "$ID" in farm-*) ;; *) fail "farm instance id is not farm-*: $ID" ;; esac
  GOT=$(( GOT + 1 ))
done
say "farm check: started $GOT instance(s): $IDS (asked for $COUNT)"
[ "$GOT" = "$COUNT" ] || fail "farm start gave $GOT instance(s), asked for $COUNT"

# 4. Wait for all of them to come online. A farm instance boots the same image
# as the main one, so this takes about as long as the first boot did, and two
# instances share the host with the main one.
DEADLINE=$(( $(date +%s) + WAIT_MIN * 60 ))
state_of() {
  curl -fsS -m 20 "$URL/api/instances/$1" 2>/dev/null \
    | python3 -c 'import json,sys; d=json.load(sys.stdin); print(d.get("instance",{}).get("state",""))' 2>/dev/null || echo ''
}
while :; do
  ALL=1
  LINE=""
  for ID in $IDS; do
    STATE="$(state_of "$ID")"
    LINE="$LINE $ID=${STATE:-?}"
    case "$STATE" in
      online) ;;
      offline|stopped|error) fail "$ID ended in state $STATE" ;;
      *) ALL=0 ;;
    esac
  done
  say "farm check:$(printf '%s' "$LINE") at $(date -u +%H:%M:%S)"
  [ "$ALL" = "1" ] && break
  if [ "$(date +%s)" -ge "$DEADLINE" ]; then
    say "farm now: $(curl -fsS -m 20 "$URL/api/farm" 2>/dev/null || echo unavailable)"
    fail "farm instances did not all come online in $WAIT_MIN minutes (last:$(printf '%s' "$LINE"))"
  fi
  sleep 20
done

# 5. The launcher reads one thumbnail per instance, about one frame per second.
# The endpoint answers a raw RGB image (width x height x 3 bytes) and puts the
# size in X-Width and X-Height, so check the size matches. For the first
# instance also check that the picture is not one flat colour.
THUMB_SUMMARY=""
for ID in $IDS; do
  HEADERS="logs/farm-thumb-$ID.headers"
  RGB="logs/farm-thumb-$ID.rgb"
  # The endpoint answers 404 until the guest has sent its first frame, so give
  # it a couple of minutes after online instead of failing on the first try.
  THUMB_DEADLINE=$(( $(date +%s) + 120 ))
  while :; do
    CODE="$(curl -sS -o "$RGB" -D "$HEADERS" -m 30 -w '%{http_code}' \
      "$URL/api/instances/$ID/thumbnail" 2>/dev/null)"
    say "farm check: $ID thumbnail http $CODE, $(stat -c %s "$RGB" 2>/dev/null || echo 0) bytes"
    [ "$CODE" = "200" ] && break
    if [ "$(date +%s)" -ge "$THUMB_DEADLINE" ]; then
      fail "$ID thumbnail gave http $CODE (want 200)"
    fi
    sleep 10
  done
  grep -qi 'content-type: application/octet-stream' "$HEADERS" || fail "$ID thumbnail is not served as raw RGB bytes"
  TW="$(grep -i '^x-width:' "$HEADERS" | tr -dc '0-9')"
  TH="$(grep -i '^x-height:' "$HEADERS" | tr -dc '0-9')"
  SIZE="$(stat -c %s "$RGB" 2>/dev/null || echo 0)"
  case "$TW" in ''|*[!0-9]*) fail "$ID thumbnail has no X-Width header" ;; esac
  case "$TH" in ''|*[!0-9]*) fail "$ID thumbnail has no X-Height header" ;; esac
  WANT=$(( TW * TH * 3 ))
  say "farm check: $ID thumbnail ${TW}x${TH}, $SIZE bytes (want $WANT)"
  [ "$SIZE" = "$WANT" ] || fail "$ID thumbnail body is $SIZE bytes, want $WANT for ${TW}x${TH} RGB"
  # A thumbnail of a booted guest is not one flat colour. Count the distinct
  # pixels on a coarse grid so a black or white box fails.
  python3 - "$RGB" "$TW" "$TH" <<'PY' || fail "$ID thumbnail has no picture in it (flat colour)"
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
  THUMB_SUMMARY="$THUMB_SUMMARY
- \`$ID\` served a raw RGB thumbnail (${TW}x${TH}, $SIZE bytes)"
done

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

say "PASS: farm mode started $GOT instances, showed them and stopped them"
{
  echo "### Farm mode check"
  echo ""
  echo "- started $GOT instances through \`POST /api/farm/start\` (1 vCPU, $MEM_MB MB each): $IDS"
  echo "- every instance reached state online"
  printf '%s\n' "$THUMB_SUMMARY" | sed 's/^- //' | sed '/^$/d' | sed 's/^/- /'
  echo "- \`POST /api/farm/stop\` left 0 running instances"
} >> "${GITHUB_STEP_SUMMARY:-/dev/null}"
exit 0
