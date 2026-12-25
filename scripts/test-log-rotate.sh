#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ "${1:-}" != "--dry-run" ] || [ "$#" -ne 1 ]; then
  echo "Usage: bash scripts/test-log-rotate.sh --dry-run" >&2
  exit 2
fi

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

g++ -std=c++17 -pthread -I"$ROOT/daemon/src" \
  -o "$TMP_DIR/log-rotate-test" "$ROOT/daemon/test/log_rotate_test.cpp"
SL_LOG_MAX_MB=1 "$TMP_DIR/log-rotate-test" "$TMP_DIR"
