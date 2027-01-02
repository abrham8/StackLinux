#!/bin/bash
# Run the three checks that must pass before a beta release, in order.
#
# docs/RELEASING.md names these steps: build the daemon, run the smoke test,
# then run the release check. Running them by hand is easy to get wrong, so
# this script runs all three and stops at the first one that fails.
#
# Usage:
#   bash scripts/pre-release.sh               run every step
#   bash scripts/pre-release.sh --dry-run      print the steps, run none
#   bash scripts/pre-release.sh --skip-build   skip the daemon build
#   bash scripts/pre-release.sh --skip-smoke   skip the smoke test
#   bash scripts/pre-release.sh --skip-release skip the release check
#   bash scripts/pre-release.sh --help         show this text
#
# Each step can be pointed at another program for a test or a package:
#   SL_MAKE, SL_SMOKE_TEST, SL_CHECK_RELEASE
#
# Exit code 0 when every step passed, 1 when a step failed (the script stops
# there) or a step file is missing, 2 for bad input.

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DRY_RUN=0
SKIP_BUILD=0
SKIP_SMOKE=0
SKIP_RELEASE=0

usage() {
  sed -n '2,23p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
  case "$1" in
    --dry-run) DRY_RUN=1 ;;
    --skip-build) SKIP_BUILD=1 ;;
    --skip-smoke) SKIP_SMOKE=1 ;;
    --skip-release) SKIP_RELEASE=1 ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "pre-release: unknown option $1" >&2
      exit 2
      ;;
  esac
  shift
done

MAKE_BIN="${SL_MAKE:-make}"
SMOKE_TEST="${SL_SMOKE_TEST:-$ROOT/scripts/smoke-test.sh}"
CHECK_RELEASE="${SL_CHECK_RELEASE:-$ROOT/scripts/check-release.sh}"

steps=()
commands=()

if [ "$SKIP_BUILD" -eq 0 ]; then
  steps+=("daemon build")
  commands+=("$MAKE_BIN -C $ROOT/daemon")
fi
if [ "$SKIP_SMOKE" -eq 0 ]; then
  steps+=("smoke test")
  commands+=("bash $SMOKE_TEST")
fi
if [ "$SKIP_RELEASE" -eq 0 ]; then
  steps+=("release check")
  commands+=("bash $CHECK_RELEASE")
fi

if [ "${#steps[@]}" -eq 0 ]; then
  echo "pre-release: every step is skipped, so there is nothing to do" >&2
  exit 2
fi

# A step file that is not here is a mistake in the setup, not a failed check.
if [ "$SKIP_SMOKE" -eq 0 ] && [ ! -f "$SMOKE_TEST" ]; then
  echo "pre-release: $SMOKE_TEST is not here" >&2
  exit 1
fi
if [ "$SKIP_RELEASE" -eq 0 ] && [ ! -f "$CHECK_RELEASE" ]; then
  echo "pre-release: $CHECK_RELEASE is not here" >&2
  exit 1
fi
if [ "$SKIP_BUILD" -eq 0 ] && ! command -v "$MAKE_BIN" >/dev/null 2>&1; then
  echo "pre-release: $MAKE_BIN is not installed" >&2
  exit 1
fi

if [ "$DRY_RUN" -eq 1 ]; then
  echo "pre-release: dry run, no step will run"
  index=0
  while [ "$index" -lt "${#steps[@]}" ]; do
    echo "$((index + 1)). ${steps[$index]}: ${commands[$index]}"
    index=$((index + 1))
  done
  exit 0
fi

run_step() {
  local name="$1"
  shift
  echo "== $name =="
  "$@"
  local code=$?
  if [ "$code" -ne 0 ]; then
    echo "pre-release: the $name step failed, stop here" >&2
    exit "$code"
  fi
  echo "== $name: pass =="
}

if [ "$SKIP_BUILD" -eq 0 ]; then
  run_step "daemon build" "$MAKE_BIN" -C "$ROOT/daemon"
fi
if [ "$SKIP_SMOKE" -eq 0 ]; then
  run_step "smoke test" bash "$SMOKE_TEST"
fi
if [ "$SKIP_RELEASE" -eq 0 ]; then
  run_step "release check" bash "$CHECK_RELEASE"
fi

echo "pre-release: all ${#steps[@]} steps passed"
exit 0
