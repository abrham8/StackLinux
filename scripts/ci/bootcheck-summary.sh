#!/usr/bin/env bash
# Summarise a downloaded boot-check artifact folder in one screen.
# Usage: scripts/ci/bootcheck-summary.sh <artifact-folder>
# The folder holds logs/ (or is the logs folder itself).
set -u

DIR="${1:-}"
if [ -z "$DIR" ] || [ ! -d "$DIR" ]; then
  echo "usage: $0 <artifact-folder>" >&2
  exit 2
fi
LOGS="$DIR/logs"
[ -d "$LOGS" ] || LOGS="$DIR"
OUT="$LOGS/daemon.out"
[ -f "$OUT" ] || OUT="$(ls "$LOGS"/*.out 2>/dev/null | head -1)"

echo "boot-check summary: $DIR"

if [ -n "${OUT:-}" ] && [ -f "$OUT" ]; then
  boot_ms="$(grep -m1 -oE 'boot completed in [0-9]+ ms' "$OUT" | grep -oE '[0-9]+' | head -1)"
  if [ -n "${boot_ms:-}" ]; then
    echo "boot:            $((boot_ms / 1000)) s"
  else
    echo "boot:            NOT REACHED"
  fi
  echo "guest screen:    $(grep -m1 -oE 'guest screen [0-9]+x[0-9]+' "$OUT" | sed 's/guest screen //' || true)"
  disp="$(grep -m1 'display source:' "$OUT" | sed 's/.*display source: *//')"
  echo "display source:  ${disp:-none}"
  first="$(grep -m1 -oE 'first dump [0-9]+ ms' "$OUT" | grep -oE '[0-9]+' | head -1)"
  if [ -n "$first" ]; then echo "first dump:      $first ms"; else echo "first dump:      none logged"; fi
  slow="$(grep -oE 'slow screendump: [0-9]+ ms' "$OUT" | grep -oE '[0-9]+' | sort -n | tail -1)"
  if [ -n "$slow" ]; then echo "slowest dump:    $slow ms"; else echo "slowest dump:    none logged"; fi
  lost="$(grep -c 'adb transport lost' "$OUT" || true)"
  echo "adb lost:        $lost"
else
  echo "daemon.out:      MISSING"
  lost=0
fi

echo "houdini:         $(head -c 200 "$LOGS/houdini.txt" 2>/dev/null | tr '\n' ' ' | cut -c1-100)" 2>/dev/null

pkg="$(tr -d '\r\n' < "$LOGS/app-package.txt" 2>/dev/null | head -c 80)"
echo "app package:     ${pkg:-unknown}"
inst="$(grep -v '^[[:space:]]*$' "$LOGS/app-install.txt" 2>/dev/null | tail -1)"
echo "app install:     ${inst:-empty}"
pid="$(tr -d '\r\n ' < "$LOGS/app-pid.txt" 2>/dev/null)"
echo "app pid:         ${pid:-none}"
proof_bytes="$(wc -c < "$LOGS/app-arm-proof.txt" 2>/dev/null | tr -d ' ')"
echo "arm proof:       ${proof_bytes:-0} bytes"

screens="$(ls "$LOGS"/app-screen-*.png 2>/dev/null | wc -l | tr -d ' ')"
nonempty=0
for f in "$LOGS"/app-screen-*.png; do
  [ -s "$f" ] && nonempty=$((nonempty + 1))
done
echo "app screens:     $nonempty of $screens not empty"

boot_ms="${boot_ms:-0}"
verdict="FAIL"
if [ "${boot_ms:-0}" -gt 0 ] && [ "$lost" -eq 0 ] && [ -n "$pid" ]; then
  verdict="PASS"
elif [ "${boot_ms:-0}" -gt 0 ] && [ "$lost" -eq 0 ]; then
  verdict="PARTIAL (boot clean, no app pid)"
fi
echo "verdict:         $verdict"
