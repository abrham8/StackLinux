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
check_has "snap source is the v0.1.20-beta .deb" '^    source: https://github\.com/abrham8/StackLinux/releases/download/v0\.1\.20-beta/StackLinux-v0\.1\.20-beta-amd64\.deb$'
check_has "snap source-type deb" '^    source-type: deb$'
check_has "snap source-checksum sha256" '^    source-checksum: sha256/[0-9a-f]{64}$'
if grep -Fq 'sha256/f1d389cdf97e91d2989717c80c14bea5c144b631e256bc43749f4fa8850af946' "$YAML"; then
  pass "snap sha256 matches the beta .deb"
else
  fail "snap sha256 does not match the beta .deb in README.md"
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
