#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APPLICATIONS="${HOME:?HOME must be set}/.local/share/applications"

usage() {
  echo "Usage: bash scripts/make-shortcut.sh [--remove] <instance> <package> [label]" >&2
  echo "       bash scripts/make-shortcut.sh --list" >&2
  exit 2
}

valid_id() {
  [[ "$1" =~ ^[A-Za-z0-9._-]+$ ]]
}

if [[ "${1:-}" == "--list" ]]; then
  (($# == 1)) || usage
  if [[ -d "$APPLICATIONS" ]]; then
    find "$APPLICATIONS" -maxdepth 1 -type f -name 'stacklinux-*.desktop' -print | sort
  fi
  exit 0
fi

remove=0
if [[ "${1:-}" == "--remove" ]]; then
  remove=1
  shift
fi
(($# >= 2 && $# <= 3)) || usage
instance="$1"
package="$2"
label="${3:-$package}"
valid_id "$instance" || { echo "Invalid instance: $instance" >&2; exit 2; }
valid_id "$package" || { echo "Invalid package: $package" >&2; exit 2; }
shortcut="$APPLICATIONS/stacklinux-$instance-$package.desktop"

if (( remove )); then
  (($# == 2)) || usage
  if [[ -e "$shortcut" ]]; then
    rm -- "$shortcut"
    echo "Removed $shortcut"
  else
    echo "Shortcut not found: $shortcut" >&2
    exit 1
  fi
  exit 0
fi

mkdir -p "$APPLICATIONS"
python3 - "$shortcut" "$ROOT" "$instance" "$package" "$label" <<'PY'
import sys

path, root, instance, package, label = sys.argv[1:]
label = " ".join(label.replace("\r", " ").replace("\n", " ").split())

def escape(value):
    return value.replace("\\", "\\\\").replace("\n", "\\n").replace("\r", "\\r")

with open(path, "w", encoding="utf-8") as shortcut:
    shortcut.write("[Desktop Entry]\n")
    shortcut.write("Type=Application\n")
    shortcut.write(f"Name={escape(label or package)}\n")
    shortcut.write(f"Comment=Start an app with StackLinux ({escape(package)})\n")
    shortcut.write(f"Exec=bash scripts/own-window.sh {instance} {package}\n")
    shortcut.write("Path=" + root.replace("\\", "\\\\") + "\n")
    shortcut.write("Terminal=false\n")
    shortcut.write("StartupNotify=true\n")
PY
echo "Created $shortcut"
