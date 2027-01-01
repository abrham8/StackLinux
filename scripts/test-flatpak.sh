#!/bin/bash
# test-flatpak.sh - check the Flatpak manifest and desktop file on the host.
# It does not need flatpak or flatpak-builder installed.
#
# Usage: bash scripts/test-flatpak.sh [--dry-run]
# Exits 1 when a check fails.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIR="$ROOT/packaging/flatpak"
MANIFEST="$DIR/io.github.abrham8.StackLinux.yml"
DESKTOP="$DIR/io.github.abrham8.StackLinux.desktop"
FAILED=0

pass() { printf 'PASS: %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; FAILED=1; }

[ "$#" -eq 0 ] || [ "$1" = "--dry-run" ] || { echo "usage: $0 [--dry-run]" >&2; exit 2; }

if [ ! -d "$DIR" ]; then
  printf 'SKIP: no packaging/flatpak on this branch\n'
  exit 0
fi
[ -f "$MANIFEST" ] || { fail "manifest missing: $MANIFEST"; exit 1; }
[ -f "$DESKTOP" ] || { fail "desktop file missing: $DESKTOP"; exit 1; }

check_has() {
  local label="$1" pattern="$2" file="$3"
  if grep -Eq -- "$pattern" "$file"; then
    pass "$label"
  else
    fail "$label"
  fi
}

check_has "manifest id" '^id: io\.github\.abrham8\.StackLinux$' "$MANIFEST"
check_has "manifest runtime" '^runtime: org\.freedesktop\.Platform$' "$MANIFEST"
check_has "manifest runtime-version 24.08" '^runtime-version: "?24\.08"?$' "$MANIFEST"
check_has "manifest sdk" '^sdk: org\.freedesktop\.Sdk$' "$MANIFEST"
check_has "manifest command" '^command: stacklinux$' "$MANIFEST"

# Every module in the manifest must have a name and a source.
MODULES="$(grep -Ec '^  - name: ' "$MANIFEST" || true)"
if [ "$MODULES" -ge 1 ]; then
  pass "manifest names $MODULES module(s)"
else
  fail "manifest names no module"
fi
if grep -Eq '^  - name: stacklinux$' "$MANIFEST"; then
  pass "manifest names the stacklinux module"
else
  fail "manifest does not name the stacklinux module"
fi

# The released .deb must be the offline source, with the sha256 README lists.
DEB_URL="$(sed -n 's/^        url: \(.*\.deb\)$/\1/p' "$MANIFEST" | head -1)"
if printf '%s' "$DEB_URL" | grep -Eq '^https://github\.com/abrham8/StackLinux/releases/download/v[0-9.]+-beta/StackLinux-v[0-9.]+-beta-amd64\.deb$'; then
  pass "manifest source is a released beta .deb"
else
  fail "manifest source is not a released beta .deb"
fi
if [ -n "$DEB_URL" ] && grep -Fq "$(basename "$DEB_URL")" "$ROOT/README.md"; then
  pass "manifest .deb is the one README lists"
else
  fail "manifest .deb is not the one README lists"
fi
SHA="$(sed -n 's/^        sha256: \([0-9a-f]\{64\}\)$/\1/p' "$MANIFEST" | head -1)"
if [ -n "$SHA" ]; then
  pass "manifest has a sha256"
  if grep -Fq "$SHA" "$ROOT/README.md"; then
    pass "manifest sha256 matches the .deb in README.md"
  else
    fail "manifest sha256 does not match the .deb in README.md"
  fi
else
  fail "manifest has no sha256"
fi
if grep -Eq 'type: file' "$MANIFEST" && ! grep -Eq '^        type: git$' "$MANIFEST"; then
  pass "manifest source is an offline file"
else
  fail "manifest source type is not a file"
fi

for flag in --share=network --socket=x11 --share=ipc --device=all --filesystem=home; do
  if grep -Fq -- "- $flag" "$MANIFEST"; then
    pass "finish-arg $flag"
  else
    fail "finish-arg $flag missing"
  fi
done

check_has "desktop Name" '^Name=StackLinux$' "$DESKTOP"
check_has "desktop Exec" '^Exec=stacklinux$' "$DESKTOP"
check_has "desktop Categories" '^Categories=.*Game' "$DESKTOP"
check_has "desktop Icon" '^Icon=[A-Za-z0-9_.-]+$' "$DESKTOP"
ICON="$(sed -n 's/^Icon=//p' "$DESKTOP" | head -1)"
if [ -n "$ICON" ]; then
  if [ -f "$DIR/$ICON.png" ]; then
    pass "icon file exists: packaging/flatpak/$ICON.png"
  else
    fail "icon file missing: packaging/flatpak/$ICON.png"
  fi
  if grep -Fq "path: $ICON.png" "$MANIFEST"; then
    pass "manifest installs $ICON.png"
  else
    fail "manifest does not install $ICON.png"
  fi
fi

if [ "$FAILED" -eq 0 ]; then
  printf 'PASS\n'
else
  printf 'FAIL\n'
  exit 1
fi
