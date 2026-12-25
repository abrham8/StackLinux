#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ "${1:-}" != "--dry-run" ] || [ "$#" -ne 1 ]; then
  echo "Usage: bash scripts/test-decoder-limit.sh --dry-run" >&2
  exit 2
fi

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

g++ -std=c++17 -pthread -I"$ROOT/daemon/src" \
  -o "$TMP_DIR/decoder-budget-test" "$ROOT/daemon/test/decoder_budget_test.cpp"
"$TMP_DIR/decoder-budget-test"
