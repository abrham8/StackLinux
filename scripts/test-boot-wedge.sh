#!/usr/bin/env bash
# Build and run the boot wedge test with a fake serial console (socketpair).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
CXX="${CXX:-g++}"
"$CXX" -std=c++17 -O2 -pthread -I "$ROOT/daemon/src" \
  "$ROOT/daemon/test/boot_wedge_test.cpp" -o "$TMP/boot-wedge-test"
"$TMP/boot-wedge-test"
