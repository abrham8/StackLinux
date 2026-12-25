#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ "${1:-}" != "--dry-run" ] || [ "$#" -ne 1 ]; then
  echo "Usage: bash scripts/test-collect-logs.sh --dry-run" >&2
  exit 2
fi

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

if ! output="$(bash "$ROOT/scripts/collect-logs.sh" --dry-run --out "$TMP_DIR/report.tar.gz" 2>&1)"; then
  printf '%s\n' "$output" >&2
  exit 1
fi
[[ "$output" == *"Archive: $TMP_DIR/report.tar.gz ("*" bytes)"* ]] || {
  echo "collector did not print the archive path and size" >&2
  exit 1
}

contents="$(tar -tzf "$TMP_DIR/report.tar.gz")"
for entry in daemon.log instances.json instances/dry-run/qemu.log \
  api-status.json check-host.txt uname.txt os-release stacklinux-version.txt; do
  [[ "$contents" == *"$entry"* ]] || {
    echo "archive is missing $entry" >&2
    exit 1
  }
done
echo "PASS: collect-logs dry-run archived temporary home and diagnostics"
