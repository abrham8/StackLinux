#!/bin/bash
# Check that every shell and Python script in this tree parses.
# A broken script is caught here before a beta is packed, instead of by a user.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1

pass() { printf 'PASS: %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; }
skip() { printf 'SKIP: %s\n' "$*"; }

if [ ! -d "$ROOT/scripts" ]; then
  skip "no scripts directory, nothing to check"
  exit 0
fi

checked=0
failed=0

while IFS= read -r file; do
  [ -n "$file" ] || continue
  checked=$((checked + 1))
  case "$file" in
    *.sh)
      if ! output="$(bash -n "$file" 2>&1)"; then
        fail "$file: shell syntax"
        [ -n "$output" ] && printf '%s\n' "$output" >&2
        failed=$((failed + 1))
      fi
      ;;
    *.py)
      if ! output="$(python3 -c 'import sys
source = open(sys.argv[1], encoding="utf-8").read()
compile(source, sys.argv[1], "exec")' "$file" 2>&1)"; then
        fail "$file: Python syntax"
        [ -n "$output" ] && printf '%s\n' "$output" >&2
        failed=$((failed + 1))
      fi
      ;;
  esac
done < <(find "$ROOT/scripts" -type f \( -name '*.sh' -o -name '*.py' \) | sort)

if [ "$checked" -eq 0 ]; then
  skip "no shell or Python scripts found"
  exit 0
fi

if [ "$failed" -ne 0 ]; then
  fail "$failed of $checked scripts do not parse"
  exit 1
fi

pass "$checked scripts parse (shell and Python)"
