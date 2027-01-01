#!/bin/bash
# test-snap.sh - check the snap recipe on the host. It does not need snapcraft.
#
# Usage: bash scripts/test-snap.sh [--dry-run]
# Exits 1 when a check fails.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
YAML="$ROOT/snap/snapcraft.yaml"
FAILED=0

pass() { printf 'PASS: %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; FAILED=1; }

[ "$#" -eq 0 ] || [ "$1" = "--dry-run" ] || { echo "usage: $0 [--dry-run]" >&2; exit 2; }

if [ ! -d "$ROOT/snap" ]; then
  printf 'SKIP: no snap recipe on this branch\n'
  exit 0
fi
[ -f "$YAML" ] || { fail "snap recipe missing: $YAML"; exit 1; }

check_has() {
  local label="$1" pattern="$2"
  if grep -Eq -- "$pattern" "$YAML"; then
    pass "$label"
  else
    fail "$label"
  fi
}

check_has "snap name" '^name: stacklinux$'
check_has "snap base core24" '^base: core24$'
check_has "snap confinement classic" '^confinement: classic$'
check_has "snap grade devel" '^grade: devel$'
check_has "snap summary" '^summary: .+'
check_has "snap description" '^description: .+'
check_has "snap app entry" '^  stacklinux:$'
check_has "snap app command" '^    command: bin/stacklinux$'
check_has "snap part stacklinux" '^  stacklinux:$'
check_has "snap dump plugin" '^    plugin: dump$'
check_has "snap source is a released beta .deb" '^    source: https://github\.com/abrham8/StackLinux/releases/download/v[0-9.]+-beta/StackLinux-v[0-9.]+-beta-amd64\.deb$'
check_has "snap source-type deb" '^    source-type: deb$'
check_has "snap source-checksum sha256" '^    source-checksum: sha256/[0-9a-f]{64}$'
DEB_URL="$(sed -n 's/^    source: \(.*\.deb\)$/\1/p' "$YAML" | head -1)"
if [ -n "$DEB_URL" ] && grep -Fq "$(basename "$DEB_URL")" "$ROOT/README.md"; then
  pass "snap .deb is the one README lists"
else
  fail "snap .deb is not the one README lists"
fi
SHA="$(sed -n 's|^    source-checksum: sha256/\([0-9a-f]\{64\}\)$|\1|p' "$YAML" | head -1)"
if [ -n "$SHA" ] && grep -Fq "$SHA" "$ROOT/README.md"; then
  pass "snap sha256 matches the .deb in README.md"
else
  fail "snap sha256 does not match the .deb in README.md"
fi
if grep -Fq 'APP="$SNAP/stacklinux"' "$YAML"; then
  pass "snap wrapper uses \$SNAP for the launcher path"
else
  fail "snap wrapper does not use \$SNAP for the launcher path"
fi

if [ "$FAILED" -eq 0 ]; then
  printf 'PASS\n'
else
  printf 'FAIL\n'
  exit 1
fi
