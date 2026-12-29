#!/usr/bin/env bash
# Build and run the daemon-side adb recovery test with a fake adb server.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
CXX="${CXX:-g++}"
"$CXX" -std=c++17 -O2 -pthread -I "$ROOT/daemon/src" \
  "$ROOT/daemon/test/adb_recover_test.cpp" -o "$TMP/adb-recover-test"
"$TMP/adb-recover-test"
