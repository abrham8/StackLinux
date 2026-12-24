#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PORT="${SL_PORT:-19400}"
INSTANCE=beta
PACKAGE=""
APK=""

if [[ ! "$PORT" =~ ^[0-9]+$ ]] || (( 10#$PORT < 1 || 10#$PORT > 65535 )); then
  echo "SL_PORT must be a number from 1 to 65535." >&2
  exit 2
fi

usage() {
  echo "Usage: bash scripts/add-app.sh <path-to.apk> [--instance <id>] [--package <name>]"
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --instance)
      [ "$#" -ge 2 ] || { usage >&2; exit 2; }
      INSTANCE="$2"
      shift 2
      ;;
    --package)
      [ "$#" -ge 2 ] || { usage >&2; exit 2; }
      PACKAGE="$2"
      shift 2
      ;;
    -h|--help) usage; exit 0 ;;
    --*) usage >&2; echo "Unknown option: $1" >&2; exit 2 ;;
    *)
      [ -z "$APK" ] || { usage >&2; echo "Only one APK may be specified." >&2; exit 2; }
      APK="$1"
      shift
      ;;
  esac
done

if [ -z "$APK" ]; then
  usage >&2
  exit 2
fi
if [[ ! "$INSTANCE" =~ ^[A-Za-z0-9._-]+$ ]]; then
  echo "Invalid instance id: use only letters, numbers, '.', '_' or '-'." >&2
  exit 2
fi
if [ ! -f "$APK" ] || [[ "${APK,,}" != *.apk ]]; then
  echo "APK not found or filename does not end in .apk: $APK" >&2
  exit 1
fi
if ! command -v python3 >/dev/null 2>&1; then
  echo "python3 is required; install it with: sudo apt install python3" >&2
  exit 1
fi
APK="$(cd "$(dirname "$APK")" && pwd)/$(basename "$APK")"
if ! python3 - "$APK" <<'PY'
import sys, zipfile
try:
    with zipfile.ZipFile(sys.argv[1]) as apk:
        if "AndroidManifest.xml" not in apk.namelist():
            raise ValueError("missing AndroidManifest.xml")
        manifest = apk.read("AndroidManifest.xml")
        if not manifest:
            raise ValueError("empty AndroidManifest.xml")
except Exception as exc:
    print(f"Invalid APK: {exc}", file=sys.stderr)
    raise SystemExit(1)
PY
then
  exit 1
fi

if [ -z "$PACKAGE" ] && command -v aapt >/dev/null 2>&1; then
  PACKAGE="$(aapt dump badging "$APK" 2>/dev/null |
    sed -n "s/^package: name='\([^']*\)'.*/\1/p" | head -n 1 || true)"
fi
if [ -z "$PACKAGE" ]; then
  PACKAGE="$(python3 - "$APK" <<'PY'
import re
import struct
import sys
import zipfile
import xml.etree.ElementTree as ET

def u16(data, at):
    return struct.unpack_from("<H", data, at)[0]

def u32(data, at):
    return struct.unpack_from("<I", data, at)[0]

def length8(data, at):
    first = data[at]
    if first & 0x80:
        return ((first & 0x7f) << 8) | data[at + 1], at + 2
    return first, at + 1

def length16(data, at):
    first = u16(data, at)
    if first & 0x8000:
        return ((first & 0x7fff) << 16) | u16(data, at + 2), at + 4
    return first, at + 2

def binary_package(data):
    strings = []
    offset = 8
    while offset + 8 <= len(data):
        kind, header_size, size = u16(data, offset), u16(data, offset + 2), u32(data, offset + 4)
        if size < 8 or offset + size > len(data):
            return ""
        if kind == 0x0001:
            count, flags, strings_start = u32(data, offset + 8), u32(data, offset + 16), u32(data, offset + 20)
            table = offset + header_size
            strings = []
            for index in range(count):
                position = offset + strings_start + u32(data, table + index * 4)
                try:
                    if flags & 0x100:
                        _, position = length8(data, position)
                        byte_count, position = length8(data, position)
                        value = data[position:position + byte_count].decode("utf-8")
                    else:
                        char_count, position = length16(data, position)
                        value = data[position:position + char_count * 2].decode("utf-16le")
                    strings.append(value)
                except (IndexError, struct.error, UnicodeError):
                    strings.append("")
        elif kind == 0x0102 and strings:
            attr_start = u16(data, offset + 24)
            attr_size = u16(data, offset + 26)
            attr_count = u16(data, offset + 28)
            base = offset + 16 + attr_start
            for index in range(attr_count):
                attr = base + index * attr_size
                name_index, raw_index = u32(data, attr + 4), u32(data, attr + 8)
                if name_index < len(strings) and strings[name_index] == "package":
                    if raw_index != 0xffffffff and raw_index < len(strings):
                        return strings[raw_index]
                    data_type, value_index = data[attr + 15], u32(data, attr + 16)
                    if data_type == 3 and value_index < len(strings):
                        return strings[value_index]
                    return ""
        offset += size
    return ""

try:
    with zipfile.ZipFile(sys.argv[1]) as apk:
        manifest = apk.read("AndroidManifest.xml")
    try:
        root = ET.fromstring(manifest)
        package = root.attrib.get("package", "")
    except ET.ParseError:
        package = binary_package(manifest)
except Exception:
    package = ""
if not re.fullmatch(r"[A-Za-z0-9_]+(?:\.[A-Za-z0-9_]+)*", package):
    print("Could not read the package name; pass it with --package.", file=sys.stderr)
    raise SystemExit(1)
print(package)
PY
)" || {
    echo "Could not determine APK package name; pass it with --package <name>." >&2
    exit 1
  }
fi
if [[ ! "$PACKAGE" =~ ^[A-Za-z0-9_]+([.][A-Za-z0-9_]+)*$ ]]; then
  echo "Invalid Android package name: $PACKAGE" >&2
  exit 2
fi

if ! command -v curl >/dev/null 2>&1; then
  echo "curl is required; install it with: sudo apt install curl" >&2
  exit 1
fi
DAEMON="$ROOT/build/stacklinuxd"
if [ ! -x "$DAEMON" ]; then
  echo "StackLinux daemon is missing; run bash scripts/install.sh first." >&2
  exit 1
fi
API="http://127.0.0.1:$PORT"
SL_HOME="${SL_HOME:-$ROOT/data}"

if ! curl -fsS -m 2 "$API/api/status" >/dev/null 2>&1; then
  mkdir -p "$SL_HOME" "$ROOT/logs"
  nohup "$DAEMON" --root "$ROOT" --home "$SL_HOME" --port "$PORT" \
    >>"$ROOT/logs/daemon.out" 2>&1 </dev/null &
  ready=0
  for _ in $(seq 1 30); do
    if curl -fsS -m 2 "$API/api/status" >/dev/null 2>&1; then
      ready=1
      break
    fi
    sleep 0.5
  done
  if [ "$ready" != 1 ]; then
    echo "Could not start the StackLinux daemon; see $ROOT/logs/daemon.out." >&2
    exit 1
  fi
  echo "Started StackLinux daemon on port $PORT."
fi

if ! curl -fsS -m 5 "$API/api/instances/$INSTANCE" >/dev/null 2>&1; then
  body="$(python3 - "$INSTANCE" <<'PY'
import json, sys
print(json.dumps({"id": sys.argv[1], "name": "StackLinux " + sys.argv[1]}))
PY
)"
  response="$(curl -fsS -m 10 -H 'Content-Type: application/json' \
    -d "$body" "$API/api/instances")" || {
      echo "Could not create instance '$INSTANCE'." >&2
      exit 1
    }
  if ! printf '%s' "$response" | python3 -c 'import json,sys; raise SystemExit(0 if json.load(sys.stdin).get("ok") else 1)' 2>/dev/null; then
    echo "Could not create instance '$INSTANCE': $response" >&2
    exit 1
  fi
  echo "Created instance '$INSTANCE'."
fi

state_json="$(curl -fsS -m 5 "$API/api/instances/$INSTANCE")" || {
  echo "Could not read instance '$INSTANCE'." >&2
  exit 1
}
state="$(printf '%s' "$state_json" | python3 -c 'import json,sys; print(json.load(sys.stdin).get("instance", {}).get("state", ""))' 2>/dev/null || true)"
if [ "$state" != online ]; then
  response="$(curl -fsS -m 15 -X POST "$API/api/instances/$INSTANCE/start")" || {
    echo "Could not start instance '$INSTANCE'." >&2
    exit 1
  }
  if ! printf '%s' "$response" | python3 -c 'import json,sys; raise SystemExit(0 if json.load(sys.stdin).get("ok") else 1)' 2>/dev/null; then
    echo "Could not start instance '$INSTANCE': $response" >&2
    exit 1
  fi
  echo "Waiting for instance '$INSTANCE' to boot..."
  online=0
  for _ in $(seq 1 240); do
    state_json="$(curl -fsS -m 5 "$API/api/instances/$INSTANCE" 2>/dev/null || true)"
    state="$(printf '%s' "$state_json" | python3 -c 'import json,sys; print(json.load(sys.stdin).get("instance", {}).get("state", ""))' 2>/dev/null || true)"
    if [ "$state" = online ]; then online=1; break; fi
    if [ "$state" = error ]; then
      detail="$(printf '%s' "$state_json" | python3 -c 'import json,sys; print(json.load(sys.stdin).get("instance", {}).get("error", ""))' 2>/dev/null || true)"
      echo "Instance '$INSTANCE' failed to boot: $detail" >&2
      exit 1
    fi
    sleep 5
  done
  if [ "$online" != 1 ]; then
    echo "Timed out waiting for instance '$INSTANCE' to come online." >&2
    exit 1
  fi
fi

install_body="$(python3 - "$APK" <<'PY'
import json, sys
print(json.dumps({"path": sys.argv[1]}))
PY
)"
response="$(curl -fsS -m 360 -H 'Content-Type: application/json' \
  -d "$install_body" "$API/api/instances/$INSTANCE/install")" || {
    echo "APK installation request failed for '$APK'." >&2
    exit 1
  }
if ! printf '%s' "$response" | python3 -c 'import json,sys; raise SystemExit(0 if json.load(sys.stdin).get("ok") else 1)' 2>/dev/null; then
  detail="$(printf '%s' "$response" | python3 -c 'import json,sys; d=json.load(sys.stdin); print(d.get("error", d.get("steps", "")))' 2>/dev/null || printf '%s' "$response")"
  echo "Could not install '$APK': $detail" >&2
  exit 1
fi
echo "Installed $PACKAGE in instance '$INSTANCE'."

launch_body="$(python3 - "$PACKAGE" <<'PY'
import json, sys
print(json.dumps({"package": sys.argv[1]}))
PY
)"
response="$(curl -fsS -m 90 -H 'Content-Type: application/json' \
  -d "$launch_body" "$API/api/instances/$INSTANCE/launch")" || {
    echo "Launch request failed for package '$PACKAGE'." >&2
    exit 1
  }
if ! printf '%s' "$response" | python3 -c 'import json,sys; raise SystemExit(0 if json.load(sys.stdin).get("ok") else 1)' 2>/dev/null; then
  detail="$(printf '%s' "$response" | python3 -c 'import json,sys; d=json.load(sys.stdin); print(d.get("error", d.get("output", "")))' 2>/dev/null || printf '%s' "$response")"
  echo "Could not launch '$PACKAGE': $detail" >&2
  exit 1
fi
echo "Launched $PACKAGE in instance '$INSTANCE'."
