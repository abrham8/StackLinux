#!/bin/bash
# Read or set the size preset for windows that StackLinux opens.
#
# The launcher has the same three presets in its menu. This script does the same
# from a terminal, so a script or a shortcut can set the size before it opens a
# game in its own window.
#
# Usage:
#   bash scripts/window-size.sh                  show the current preset
#   bash scripts/window-size.sh small            set the preset to 640x480
#   bash scripts/window-size.sh medium           set the preset to 900x700
#   bash scripts/window-size.sh large            set the preset to 1280x800
#   bash scripts/window-size.sh 1024x768         set an exact size
#   bash scripts/window-size.sh --port 19401     use another daemon port
#
# The size is saved by the daemon in ~/.local/share/stacklinux/window-size.json,
# so it stays after a restart. A new window takes the size that is set when it
# opens. Windows that are already open keep their size. An exact size can be
# 320x240 up to 7680x4320.
#
# Exit code 0 on success, 1 when the daemon does not answer, 2 for bad input.

set -u

port="${SL_PORT:-19400}"
preset=""

usage() {
  sed -n '2,22p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
  case "$1" in
    --port)
      shift
      if [ -z "${1:-}" ]; then
        echo "window-size: --port needs a number" >&2
        exit 2
      fi
      port="$1"
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    -*)
      echo "window-size: unknown option $1" >&2
      exit 2
      ;;
    *)
      if [ -n "$preset" ]; then
        echo "window-size: only one preset is allowed" >&2
        exit 2
      fi
      preset="$1"
      ;;
  esac
  shift
done

if ! printf '%s' "$port" | grep -Eq '^[0-9]+$' || [ "$port" -lt 1 ] || [ "$port" -gt 65535 ]; then
  echo "window-size: invalid port $port" >&2
  exit 2
fi

custom=""
if [ -n "$preset" ]; then
  case "$preset" in
    small|medium|large) ;;
    *)
      # An exact size: WxH, both numbers, in the range the daemon accepts.
      if printf '%s' "$preset" | grep -Eq '^[0-9]{1,4}x[0-9]{1,4}$'; then
        w="${preset%x*}"
        h="${preset#*x}"
        if [ "$w" -lt 320 ] || [ "$w" -gt 7680 ] || [ "$h" -lt 240 ] || [ "$h" -gt 4320 ]; then
          echo "window-size: size must be 320x240 up to 7680x4320 (got $preset)" >&2
          exit 2
        fi
        custom="$preset"
      else
        echo "window-size: give small, medium, large or a size like 1024x768 (got $preset)" >&2
        exit 2
      fi
      ;;
  esac
fi

api="http://127.0.0.1:$port"
reply=""

if [ -z "$preset" ]; then
  if ! reply="$(curl -s -m 5 "$api/api/window-size" 2>/dev/null)" || [ -z "$reply" ]; then
    echo "window-size: the StackLinux daemon is not answering on port $port" >&2
    exit 1
  fi
  current="$(printf '%s' "$reply" | sed -n 's/.*"preset"[[:space:]]*:[[:space:]]*"\([a-z]*\)".*/\1/p')"
  if [ -z "$current" ]; then
    echo "window-size: the daemon sent no preset" >&2
    exit 1
  fi
  current_size="$(printf '%s' "$reply" | sed -n 's/.*"size"[[:space:]]*:[[:space:]]*"\([0-9]*x[0-9]*\)".*/\1/p')"
  case "$current" in
    small) echo "small (640x480)" ;;
    medium) echo "medium (900x700)" ;;
    large) echo "large (1280x800)" ;;
    custom) echo "custom ($current_size)" ;;
    *) echo "$current" ;;
  esac
  exit 0
fi

body="{\"preset\":\"$preset\"}"
if [ -n "$custom" ]; then
  body="{\"size\":\"$custom\"}"
fi

if ! reply="$(curl -s -m 5 -X POST -H 'Content-Type: application/json' \
    -d "$body" "$api/api/window-size" 2>/dev/null)" || [ -z "$reply" ]; then
  echo "window-size: the StackLinux daemon is not answering on port $port" >&2
  exit 1
fi

if [ "$(printf '%s' "$reply" | sed -n 's/.*"ok"[[:space:]]*:[[:space:]]*\(true\|false\).*/\1/p')" != "true" ]; then
  echo "window-size: the daemon refused the preset: $reply" >&2
  exit 1
fi

if [ -n "$custom" ]; then
  echo "window size set to $custom"
  exit 0
fi
case "$preset" in
  small) echo "window size set to small (640x480)" ;;
  medium) echo "window size set to medium (900x700)" ;;
  large) echo "window size set to large (1280x800)" ;;
esac
exit 0
