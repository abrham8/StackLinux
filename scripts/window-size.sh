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
#   bash scripts/window-size.sh --port 19401     use another daemon port
#
# The preset is saved by the daemon in ~/.local/share/stacklinux/window-size.json,
# so it stays after a restart. A new window takes the preset that is set when it
# opens. Windows that are already open keep their size.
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

if [ -n "$preset" ]; then
  case "$preset" in
    small|medium|large) ;;
    *)
      echo "window-size: preset must be small, medium or large (got $preset)" >&2
      exit 2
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
  case "$current" in
    small) echo "small (640x480)" ;;
    medium) echo "medium (900x700)" ;;
    large) echo "large (1280x800)" ;;
    *) echo "$current" ;;
  esac
  exit 0
fi

if ! reply="$(curl -s -m 5 -X POST -H 'Content-Type: application/json' \
    -d "{\"preset\":\"$preset\"}" "$api/api/window-size" 2>/dev/null)" || [ -z "$reply" ]; then
  echo "window-size: the StackLinux daemon is not answering on port $port" >&2
  exit 1
fi

if [ "$(printf '%s' "$reply" | sed -n 's/.*"ok"[[:space:]]*:[[:space:]]*\(true\|false\).*/\1/p')" != "true" ]; then
  echo "window-size: the daemon refused the preset: $reply" >&2
  exit 1
fi

case "$preset" in
  small) echo "window size set to small (640x480)" ;;
  medium) echo "window size set to medium (900x700)" ;;
  large) echo "window size set to large (1280x800)" ;;
esac
exit 0
