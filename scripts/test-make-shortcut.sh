#!/bin/bash
# Tests for scripts/make-shortcut.sh.
# Every case runs against a temporary HOME, so no real desktop file is touched.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SCRIPT="$ROOT/scripts/make-shortcut.sh"

pass=0
fail=0

ok() { pass=$((pass + 1)); }
bad() { fail=$((fail + 1)); echo "FAIL: $*"; }

if [[ ! -f "$SCRIPT" ]]; then
  echo "SKIP: $SCRIPT not found"
  exit 0
fi

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# Run the script with a private HOME and a quiet desktop folder.
run() {
  HOME="$tmp/home" bash "$SCRIPT" "$@"
}

run_out=""
run_rc=0
call() {
  run_out="$(run "$@" 2>&1)"
  run_rc=$?
}

apps="$tmp/home/.local/share/applications"

# 1. No arguments: usage help and exit 2.
call
[[ $run_rc -eq 2 ]] && ok || bad "no args should exit 2, got $run_rc"
[[ "$run_out" == *Usage* ]] && ok || bad "no args should print usage"

# 2. Bad instance id.
call "bad id" com.example.app
[[ $run_rc -eq 2 ]] && ok || bad "bad instance should exit 2, got $run_rc"
[[ "$run_out" == *"Invalid instance"* ]] && ok || bad "bad instance should say Invalid instance"

# 3. Bad package id.
call beta "com/example/app"
[[ $run_rc -eq 2 ]] && ok || bad "bad package should exit 2, got $run_rc"
[[ "$run_out" == *"Invalid package"* ]] && ok || bad "bad package should say Invalid package"

# 4. --list with no desktop folder prints nothing and exits 0.
call --list
[[ $run_rc -eq 0 ]] && ok || bad "--list on empty HOME should exit 0, got $run_rc"
[[ -z "$run_out" ]] && ok || bad "--list on empty HOME should print nothing"

# 5. --list with an extra argument is refused.
call --list extra
[[ $run_rc -eq 2 ]] && ok || bad "--list with extra arg should exit 2, got $run_rc"

# 6. Create one shortcut.
file="$apps/stacklinux-beta-com.example.app.desktop"
call beta com.example.app
[[ $run_rc -eq 0 ]] && ok || bad "create should exit 0, got $run_rc"
[[ -f "$file" ]] && ok || bad "create should write $file"
[[ "$run_out" == *"Created"* ]] && ok || bad "create should say Created"

# 7. The file is a valid desktop entry with the expected fields.
if [[ -f "$file" ]]; then
  head -1 "$file" | grep -qx '\[Desktop Entry\]' && ok || bad "first line should be [Desktop Entry]"
  grep -qx 'Type=Application' "$file" && ok || bad "missing Type=Application"
  grep -qx 'Name=com.example.app' "$file" && ok || bad "default label should be the package"
  grep -qx 'Exec=bash scripts/own-window.sh beta com.example.app' "$file" && ok \
    || bad "Exec line is wrong: $(grep '^Exec=' "$file")"
  grep -Fqx "Path=$ROOT" "$file" && ok || bad "Path should be the repo root"
  grep -qx 'Terminal=false' "$file" && ok || bad "Terminal should be false"
else
  bad "no desktop file to inspect"
fi

# 8. A label with spaces and newlines is cleaned up on one Name line.
call beta com.example.app "My  App
Second line"
[[ $run_rc -eq 0 ]] && ok || bad "create with messy label should exit 0, got $run_rc"
grep -qx 'Name=My App Second line' "$file" && ok || bad "messy label should be one clean line, got: $(grep '^Name=' "$file")"

# 9. A label with a backslash is escaped.
call beta com.example.app 'a\b'
[[ $run_rc -eq 0 ]] && ok || bad "create with backslash label should exit 0, got $run_rc"
grep -qx 'Name=a\\\\b' "$file" && ok || bad "backslash should be doubled, got: $(grep '^Name=' "$file")"

# 10. --list shows the shortcuts, sorted.
call beta com.aaa.first
call stable com.example.app
call --list
[[ $run_rc -eq 0 ]] && ok || bad "--list should exit 0, got $run_rc"
first="$(printf '%s\n' "$run_out" | head -1)"
[[ "$first" == "$apps/stacklinux-beta-com.aaa.first.desktop" ]] && ok \
  || bad "--list should be sorted, first was $first"
[[ "$(printf '%s\n' "$run_out" | wc -l)" -eq 3 ]] && ok || bad "--list should show 3 files"

# 11. --remove deletes the file.
call --remove beta com.example.app
[[ $run_rc -eq 0 ]] && ok || bad "--remove should exit 0, got $run_rc"
[[ ! -e "$file" ]] && ok || bad "--remove should delete the file"
[[ "$run_out" == *"Removed"* ]] && ok || bad "--remove should say Removed"

# 12. --remove on a missing shortcut fails with exit 1.
call --remove beta com.example.app
[[ $run_rc -eq 1 ]] && ok || bad "--remove twice should exit 1, got $run_rc"
[[ "$run_out" == *"not found"* ]] && ok || bad "--remove twice should say not found"

# 13. --remove takes two names and no label.
call --remove beta com.example.app "a label"
[[ $run_rc -eq 2 ]] && ok || bad "--remove with a label should exit 2, got $run_rc"

echo "$pass passed, $fail failed"
[[ $fail -eq 0 ]]
