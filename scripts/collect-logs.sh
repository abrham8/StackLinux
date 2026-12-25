#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
INSTANCE=""
OUT=""
DRY_RUN=0

usage() {
  echo "Usage: bash scripts/collect-logs.sh [--instance <id>] [--out <file>] [--dry-run]"
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --instance)
      [ "$#" -ge 2 ] || { usage >&2; exit 2; }
      INSTANCE="$2"; shift 2 ;;
    --out)
      [ "$#" -ge 2 ] || { usage >&2; exit 2; }
      OUT="$2"; shift 2 ;;
    --dry-run) DRY_RUN=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; exit 2 ;;
  esac
done

if [ -n "$INSTANCE" ] &&
   { ! [[ "$INSTANCE" =~ ^[A-Za-z0-9._-]+$ ]] || [ "$INSTANCE" = "." ] || [ "$INSTANCE" = ".." ]; }; then
  echo "Invalid instance id: $INSTANCE" >&2
  exit 2
fi

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

if [ "$DRY_RUN" -eq 1 ]; then
  HOME_DIR="$WORK/home"
  mkdir -p "$HOME_DIR/instances/dry-run"
  printf 'daemon dry-run log\n' > "$HOME_DIR/daemon.log"
  printf '{"instances":[{"id":"dry-run"}]}\n' > "$HOME_DIR/instances.json"
  printf 'qemu dry-run log\n' > "$HOME_DIR/instances/dry-run/qemu.log"
  printf '{"ok":true,"instances":[]}\n' > "$WORK/api-status.json"
  printf 'Dry-run host check\n' > "$WORK/check-host.txt"
else
  HOME_DIR="${SL_HOME:-$ROOT/data}"
  if [ ! -d "$HOME_DIR" ]; then
    echo "StackLinux home directory not found: $HOME_DIR (set SL_HOME or run StackLinux first)" >&2
    exit 1
  fi
  if ! curl -fsS -m 5 "http://127.0.0.1:${SL_PORT:-19400}/api/status" \
    > "$WORK/api-status.json" 2>/dev/null; then
    printf '{"error":"GET /api/status failed; is the StackLinux daemon running?"}\n' > "$WORK/api-status.json"
  fi
  bash "$ROOT/scripts/check-host.sh" --quiet > "$WORK/check-host.txt" 2>&1 || true
fi

if [ -n "$INSTANCE" ] && [ ! -d "$HOME_DIR/instances/$INSTANCE" ]; then
  echo "Instance directory not found: $HOME_DIR/instances/$INSTANCE" >&2
  exit 1
fi

if [ -z "$OUT" ]; then
  OUT="stacklinux-logs-$(date -u +%Y%m%dT%H%M%SZ).tar.gz"
fi
case "$OUT" in
  /*) ARCHIVE="$OUT" ;;
  *) ARCHIVE="$PWD/$OUT" ;;
esac
OUT_DIR="${ARCHIVE%/*}"
mkdir -p "$OUT_DIR"

if [ ! -f "$HOME_DIR/instances.json" ]; then
  printf '{}\n' > "$WORK/instances.json"
  INSTANCE_JSON_FROM_WORK=1
else
  INSTANCE_JSON_FROM_WORK=0
fi

FILES=()
shopt -s nullglob
for log in "$HOME_DIR"/daemon.log*; do
  [ -f "$log" ] && FILES+=("${log#"$HOME_DIR"/}")
done
if [ -n "$INSTANCE" ]; then
  instance_dirs=("$HOME_DIR/instances/$INSTANCE")
else
  instance_dirs=("$HOME_DIR"/instances/*)
fi
for dir in "${instance_dirs[@]}"; do
  [ -d "$dir" ] || continue
  for log in "$dir"/*.log*; do
    [ -f "$log" ] && FILES+=("${log#"$HOME_DIR"/}")
  done
done
shopt -u nullglob

VERSION_FILE=""
for candidate in "$ROOT/VERSION" "$ROOT/version.txt" "$HOME_DIR/version.txt"; do
  if [ -f "$candidate" ]; then VERSION_FILE="$candidate"; break; fi
done
{
  if [ -n "$VERSION_FILE" ]; then
    printf 'version: %s\n' "$(head -n 1 "$VERSION_FILE")"
  else
    for candidate in "$ROOT/build/stacklinuxd" "$ROOT/bin/stacklinuxd"; do
      if [ -x "$candidate" ]; then
        if version="$("$candidate" --version 2>/dev/null)"; then
          printf 'version: %s\n' "$version"
          break
        fi
      fi
    done
  fi
  if commit="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null)"; then
    printf 'commit: %s\n' "$commit"
  fi
} > "$WORK/stacklinux-version.txt"

uname -a > "$WORK/uname.txt"
if [ -r /etc/os-release ]; then
  cp /etc/os-release "$WORK/os-release"
else
  printf 'os-release unavailable\n' > "$WORK/os-release"
fi

TAR_ARGS=(-czf "$ARCHIVE")
TAR_ARGS+=( -C "$HOME_DIR" )
TAR_ARGS+=( "${FILES[@]}" )
if [ "$INSTANCE_JSON_FROM_WORK" -eq 0 ]; then
  TAR_ARGS+=( -C "$HOME_DIR" instances.json )
else
  TAR_ARGS+=( -C "$WORK" instances.json )
fi
TAR_ARGS+=( -C "$WORK" api-status.json check-host.txt uname.txt os-release stacklinux-version.txt )
tar "${TAR_ARGS[@]}"

SIZE="$(wc -c < "$ARCHIVE" | tr -d '[:space:]')"
printf 'Archive: %s (%s bytes)\n' "$ARCHIVE" "$SIZE"
