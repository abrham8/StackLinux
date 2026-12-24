#!/bin/bash
set -euo pipefail

if ! command -v waydroid >/dev/null 2>&1; then
  echo "waydroid is not installed; install it with your distribution's package manager first." >&2
  exit 1
fi
if ! command -v git >/dev/null 2>&1 || ! command -v python3 >/dev/null 2>&1; then
  echo "git and python3 are required." >&2
  exit 1
fi

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
git clone --depth 1 https://github.com/casualsnek/waydroid_script "$TMP/waydroid_script"
cd "$TMP/waydroid_script"
python3 -m venv venv
venv/bin/pip install -r requirements.txt
sudo venv/bin/python3 main.py install libndk
waydroid prop set persist.waydroid.multi_windows true
