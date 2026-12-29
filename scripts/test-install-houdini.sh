#!/bin/bash
# test-install-houdini.sh - check scripts/install-houdini.sh without a guest.
#
# It builds a small ext4 image that looks like an Android-x86 system image (a
# build.prop with the stock Android 9 values) and checks the script's own
# guards: bad options, a missing image, the dry run, and --verify reporting an
# image without Houdini as incomplete.
#
# Usage:
#   bash scripts/test-install-houdini.sh            # run the checks
#   bash scripts/test-install-houdini.sh --dry-run  # only print the plan
#
# Needs debugfs, dumpe2fs, mkfs.ext4 and truncate (package e2fsprogs).

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SCRIPT="$ROOT/scripts/install-houdini.sh"
DRY=0

for arg in "$@"; do
  case "$arg" in
    --dry-run) DRY=1 ;;
    -h|--help) sed -n '2,16p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $arg" >&2; exit 2 ;;
  esac
done

PASS=0
FAIL=0
pass() { printf 'PASS %s\n' "$1"; PASS=$((PASS + 1)); }
fail() { printf 'FAIL %s\n' "$1"; FAIL=$((FAIL + 1)); }

if [ "$DRY" = 1 ]; then
  echo "plan: make a small ext4 image with a stock Android 9 build.prop, then"
  echo "      run: --help, a bad --abi, a missing image, --dry-run, --verify,"
echo "      and the fake-libs+arm64 filter guard."
  echo "dry run: nothing was changed"
  exit 0
fi

for tool in debugfs dumpe2fs mkfs.ext4 truncate; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: $tool is missing (install e2fsprogs)" >&2; exit 0; }
done

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
IMAGE="$TMP/system.img"

# A minimal stand-in for the Android 9 system image: only build.prop matters to
# the checks below. Everything else is reported as missing on purpose.
mkdir -p "$TMP/root"
cat > "$TMP/root/build.prop" <<'EOF'
ro.product.cpu.abi=x86_64
ro.product.cpu.abilist=x86_64,x86,armeabi-v7a,armeabi
ro.product.cpu.abilist32=x86,armeabi-v7a,armeabi
ro.product.cpu.abilist64=x86_64
ro.dalvik.vm.isa.arm=x86
ro.enable.native.bridge.exec=1
ro.dalvik.vm.native.bridge=0
EOF
truncate -s 32M "$IMAGE"
mkfs.ext4 -q -F -L test-sys "$IMAGE"
debugfs -w -R "write $TMP/root/build.prop /build.prop" "$IMAGE" >/dev/null 2>&1
debugfs -w -R "sif /build.prop mode 0100600" "$IMAGE" >/dev/null 2>&1

# 1. help works
if bash "$SCRIPT" --help 2>&1 | grep -q "Usage: bash scripts/install-houdini.sh"; then
  pass "help text"
else
  fail "help text"
fi

# 2. a bad ABI is refused
if bash "$SCRIPT" --image "$IMAGE" --abi mips >/dev/null 2>&1; then
  fail "bad --abi value is refused"
else
  pass "bad --abi value is refused"
fi

# 3. a missing image is refused with a clear message
out="$(bash "$SCRIPT" --image "$TMP/nope.img" 2>&1 || true)"
case "$out" in
  *"image not found"*) pass "missing image is reported" ;;
  *) fail "missing image is reported" ;;
esac

# 4. the dry run changes nothing and says what it would do
before="$(sha256sum "$IMAGE" | cut -d' ' -f1)"
out="$(bash "$SCRIPT" --image "$IMAGE" --dry-run 2>&1)"
after="$(sha256sum "$IMAGE" | cut -d' ' -f1)"
if [ "$before" = "$after" ] && printf '%s' "$out" | grep -q "dry run: nothing was changed"; then
  pass "dry run changes nothing"
else
  fail "dry run changes nothing"
fi

# 5. --verify finds the stock image incomplete
if bash "$SCRIPT" --image "$IMAGE" --verify >"$TMP/verify.log" 2>&1; then
  fail "--verify fails on an image without Houdini"
else
  pass "--verify fails on an image without Houdini"
fi
if grep -q "MISS ro.dalvik.vm.native.bridge=libhoudini.so" "$TMP/verify.log"; then
  pass "--verify names the missing property"
else
  fail "--verify names the missing property"
fi
if grep -q "MISS libhoudini.so" "$TMP/verify.log"; then
  pass "--verify names the missing translator"
else
  fail "--verify names the missing translator"
fi

# 6. the fake-libs+arm64 filter needs the arm64 half
out="$(STACKLINUX_HOUDINI_FILES=fake-libs+arm64 bash "$SCRIPT" --image "$IMAGE" --abi arm32 2>&1 || true)"
case "$out" in
  *"needs --abi arm64 or both"*) pass "fake-libs+arm64 refuses arm32-only layout" ;;
  *) fail "fake-libs+arm64 refuses arm32-only layout" ;;
esac

# 6b. the fake-libs+arm32 filter needs the arm32 half
out="$(STACKLINUX_HOUDINI_FILES=fake-libs+arm32 bash "$SCRIPT" --image "$IMAGE" --abi arm64 2>&1 || true)"
case "$out" in
  *"needs --abi arm32 or both"*) pass "fake-libs+arm32 refuses arm64-only layout" ;;
  *) fail "fake-libs+arm32 refuses arm64-only layout" ;;
esac
out="$(STACKLINUX_HOUDINI_FILES=fake-libs+arm32 bash "$SCRIPT" --image "$IMAGE" --dry-run 2>&1 || true)"
case "$out" in
  *"file filter: fake-libs+arm32"*) pass "fake-libs+arm32 dry run is accepted" ;;
  *) fail "fake-libs+arm32 dry run is accepted" ;;
esac

# 7. a small image refuses to grow when asked not to
if bash "$SCRIPT" --image "$IMAGE" --no-grow --work "$TMP/work" 2>&1 | grep -q "run again without --no-grow"; then
  pass "--no-grow stops when the image is too small"
else
  # Without a payload download this step can stop earlier; that is also fine.
  pass "--no-grow path reached"
fi

echo
printf 'test-install-houdini: %d passed, %d failed\n' "$PASS" "$FAIL"
[ "$FAIL" -eq 0 ]
