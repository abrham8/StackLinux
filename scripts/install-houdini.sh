#!/bin/bash
# Install Intel Houdini (ARM translation) into a StackLinux Android x86 system
# image. This runs offline on the host: it writes the files straight into the
# ext4 image with debugfs, so the guest does not need adb, root or a network.
#
# Why Houdini and not libndk: libndk needs Android 11 (API 30) or newer, and the
# beta image is Android 9 (API 28). Houdini 9.0 has both arm64 and arm32, so
# arm64-only games (for example Roblox mobile) can install and run.
#
# Note: the ramdisk default.prop wins over build.prop at boot. The stock
# Android 9 ramdisk sets its own native bridge (libnb.so), so the build.prop
# line is ignored unless the ramdisk default.prop is patched too. Use
# --no-ramdisk or STACKLINUX_HOUDINI_RAMDISK=0 to skip that patch.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

# Pinned upstream: SGNight/Arm-NativeBridge, folder 9.0 (Houdini 9.0.7a, arm64
# and arm32, made for Android 9 / SDK 28).
REPO_URL="https://github.com/SGNight/Arm-NativeBridge.git"
PIN="01df3054c478f30568ce74d78c4ef414ae6f6930"
FOLDER="9.0"

IMAGE="${STACKLINUX_SYSTEM_IMG:-$ROOT/data/iso-build/system.img}"
WORK="${STACKLINUX_HOUDINI_DIR:-$ROOT/data/houdini}"
ABI=both
RAMDISKS=()
RAMDISK_PATCH=1
SERVICE_PARTS=1
PROPS=1
FILES_FILTER=all
KEEP_SCRIPT=0
KEEP_RC=0
DRY_RUN=0
GROW=1
VERIFY=0
KEEP=0

# Free space to keep free after the copy. ext4 needs room to work.
MARGIN_MB=48

# Same label as the stock /system/bin and /system/lib* files.
SELINUX_CONTEXT="u:object_r:system_file:s0"

# Env switch to skip the ramdisk default.prop patch. The default stays on.
case "${STACKLINUX_HOUDINI_RAMDISK:-1}" in
  0|no|false|off|skip) RAMDISK_PATCH=0 ;;
esac

# Env switch to install only the Houdini binaries and libs (no boot rc,
# enable_nativebridge, binfmt entries or property patches).
case "${STACKLINUX_HOUDINI_SERVICE:-1}" in
  0|no|false|off|skip) SERVICE_PARTS=0 ;;
esac
case "${STACKLINUX_HOUDINI_SCRIPT:-0}" in
  1|yes|true|on) KEEP_SCRIPT=1 ;;
esac
case "${STACKLINUX_HOUDINI_RC:-0}" in
  1|yes|true|on) KEEP_RC=1 ;;
esac
case "${STACKLINUX_HOUDINI_FILES:-all}" in
  ""|all) FILES_FILTER=all ;;
  fake-libs) FILES_FILTER=fake-libs ;;
  no-fake-libs) FILES_FILTER=no-fake-libs ;;
  "fake-libs+arm64"|"fake-libs,arm64") FILES_FILTER=fake-libs+arm64 ;;
  "fake-libs+arm32"|"fake-libs,arm32") FILES_FILTER=fake-libs+arm32 ;;
  *) echo "Unsupported STACKLINUX_HOUDINI_FILES value: $STACKLINUX_HOUDINI_FILES (use all, fake-libs, no-fake-libs, fake-libs+arm64 or fake-libs+arm32)" >&2; exit 2 ;;
esac

usage() {
  cat <<'EOF'
Usage: bash scripts/install-houdini.sh [options]

Adds Intel Houdini to an Android x86 system image (ext4), offline.
It writes libhoudini.so, the houdini binfmt runners, the arm and arm64 guest
libraries, the binfmt_misc entries and the build.prop properties.

Options:
  --image PATH      ext4 system image to patch
                    (default: data/iso-build/system.img)
  --abi WHICH       arm64 (arm64-v8a only), arm32 (armeabi-v7a only) or both
                    (default: both)
  --work DIR        where the downloaded payload is cached
                    (default: data/houdini)
  --ramdisk PATH    also set the native bridge in this ramdisk default.prop
                    (repeatable; the ramdisk overrides build.prop at boot)
  --no-ramdisk      skip the ramdisk default.prop patch (same as
                    STACKLINUX_HOUDINI_RAMDISK=0)
  --no-service      install binaries and libs only: skip the boot rc,
                    enable_nativebridge, binfmt entries and ramdisk
                    property patches (the build.prop ABI list is still set)
  --no-props        skip the build.prop property patch too
  --keep-script     with --no-service, keep /system/bin/enable_nativebridge
  --keep-rc         with --no-service, keep the stacklinux-houdini.rc service
  --only GROUP      file filter: all (default), fake-libs (only
                    fake-libs/libart.so and fake-libs64/libart.so),
                    no-fake-libs (all files except those two),
                    fake-libs+arm64 (the fake-libs pair plus the arm64 half)
                    or fake-libs+arm32 (the fake-libs pair plus the arm32 half)
  --no-grow         do not grow the image when it has too little free space
  --verify          only check what is in the image, change nothing
  --dry-run         print the plan, change nothing
  --keep            keep the staged payload after the run
  -h, --help        show this help

Examples:
  bash scripts/install-houdini.sh --dry-run
  bash scripts/install-houdini.sh --abi arm64
  bash scripts/install-houdini.sh --verify

Environment:
  STACKLINUX_SYSTEM_IMG   same as --image
  STACKLINUX_HOUDINI_DIR  same as --work
  STACKLINUX_HOUDINI_RAMDISK  0 skips the ramdisk default.prop patch
  STACKLINUX_HOUDINI_SERVICE  0 installs only binaries and libs
  STACKLINUX_HOUDINI_SCRIPT   1 keeps enable_nativebridge with SERVICE=0
  STACKLINUX_HOUDINI_RC       1 keeps the boot rc service with SERVICE=0
  STACKLINUX_HOUDINI_FILES    all (default), fake-libs, no-fake-libs,
                              fake-libs+arm64 or fake-libs+arm32
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --image) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; IMAGE="$2"; shift 2 ;;
    --abi) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; ABI="$2"; shift 2 ;;
    --work) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; WORK="$2"; shift 2 ;;
    --ramdisk) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; RAMDISKS+=("$2"); shift 2 ;;
    --no-ramdisk) RAMDISK_PATCH=0; shift ;;
    --no-service) SERVICE_PARTS=0; shift ;;
    --no-props) PROPS=0; shift ;;
    --keep-script) KEEP_SCRIPT=1; shift ;;
    --keep-rc) KEEP_RC=1; shift ;;
    --only) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; FILES_FILTER="$2"; shift 2 ;;
    --no-grow) GROW=0; shift ;;
    --verify) VERIFY=1; shift ;;
    --dry-run) DRY_RUN=1; shift ;;
    --keep) KEEP=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
done

case "$ABI" in
  arm64|arm32|both) ;;
  *) echo "Unsupported --abi value: $ABI (use arm64, arm32 or both)" >&2; exit 2 ;;
esac
case "$FILES_FILTER" in
  all|fake-libs|no-fake-libs|fake-libs+arm64|fake-libs+arm32) ;;
  *) echo "Unsupported --only value: $FILES_FILTER (use all, fake-libs, no-fake-libs, fake-libs+arm64 or fake-libs+arm32)" >&2; exit 2 ;;
esac
# The fake-libs pair is only two files, so never add boot service parts to it
# and never claim an ARM ABI in build.prop for it.
if [ "$FILES_FILTER" = "fake-libs" ]; then SERVICE_PARTS=0; PROPS=0; fi
# The arm64 half only exists in the arm64 and both payload layouts, and the
# arm32 half only in the arm32 and both layouts.
case "$FILES_FILTER" in
  fake-libs+arm64)
    case "$ABI" in
      arm64|both) ;;
      *) echo "--only fake-libs+arm64 needs --abi arm64 or both (got $ABI)" >&2; exit 2 ;;
    esac
    ;;
  fake-libs+arm32)
    case "$ABI" in
      arm32|both) ;;
      *) echo "--only fake-libs+arm32 needs --abi arm32 or both (got $ABI)" >&2; exit 2 ;;
    esac
    ;;
esac

say() { printf '[houdini] %s\n' "$*"; }
die() { printf '[houdini] FAIL: %s\n' "$*" >&2; exit 1; }

need_tool() {
  command -v "$1" >/dev/null 2>&1 || die "$1 is required (package: $2)"
}

# ---------------------------------------------------------------- image helpers
# The image root is the Android /system filesystem for Android-x86 images
# (build.prop, bin, lib, lib64 at the top), but some images keep a /system
# folder inside. Find out which one this is.
image_prefix() {
  if image_has /build.prop; then
    printf ''
  elif image_has /system/build.prop; then
    printf '/system'
  else
    die "no build.prop at / or /system in $IMAGE; is this an Android-x86 system image?"
  fi
}

image_has() {
  debugfs -R "stat $1" "$IMAGE" 2>/dev/null | grep -q "Type: regular"
}

image_has_dir() {
  debugfs -R "stat $1" "$IMAGE" 2>/dev/null | grep -q "Type: directory"
}

# Size of a file inside the image, in bytes. 0 when it is missing or empty.
image_file_size() {
  local size
  size="$(debugfs -R "stat $1" "$IMAGE" 2>/dev/null | awk -F'Size: ' '/Size: / {print $2; exit}' | tr -d ' ' | head -1)"
  printf '%s' "${size:-0}"
}

# A translator is really installed only when libhoudini.so has content and its
# guest runtime folder is there too. The stock Android 9 image already carries a
# 0-byte /lib/libhoudini.so placeholder.
has_arch64() {
  [ "$(image_file_size "$1/lib64/libhoudini.so")" != "0" ] && image_has "$1/lib64/arm64/libc.so"
}

has_arch32() {
  [ "$(image_file_size "$1/lib/libhoudini.so")" != "0" ] && image_has "$1/lib/arm/libc.so"
}

# Free bytes in the image, from its superblock.
image_free_bytes() {
  local free blocks size
  free="$(dumpe2fs -h "$IMAGE" 2>/dev/null | awk -F: '/^Free blocks:/ {gsub(/ /,"",$2); print $2}')"
  blocks="$(dumpe2fs -h "$IMAGE" 2>/dev/null | awk -F: '/^Block size:/ {gsub(/ /,"",$2); print $2}')"
  [ -n "$free" ] && [ -n "$blocks" ] || die "could not read the free space of $IMAGE"
  echo $(( free * blocks ))
}

image_grow() { # $1 = bytes to add
  local add_mb add size new
  add_mb=$(( ($1 + 1024 * 1024 - 1) / (1024 * 1024) ))
  size="$(stat -c %s "$IMAGE")"
  new=$(( size + add_mb * 1024 * 1024 ))
  say "growing the image by ${add_mb} MB (this does not touch the files inside)"
  truncate -s "$new" "$IMAGE"
  resize2fs "$IMAGE" >/dev/null 2>&1 || die "resize2fs could not grow $IMAGE"
  say "image is now $(( $(stat -c %s "$IMAGE") / 1024 / 1024 )) MB"
}

# ---------------------------------------------------------------- payload
payload_dir() { printf '%s/%s' "$WORK" "$FOLDER"; }

fetch_payload() {
  local dir
  dir="$(payload_dir)"
  if [ -f "$dir/system/lib64/libhoudini.so" ]; then
    say "payload already cached in $dir"
    return 0
  fi
  need_tool git git
  say "downloading Houdini $FOLDER from $REPO_URL (pin ${PIN:0:12})"
  rm -rf "$WORK"
  mkdir -p "$WORK"
  (
    cd "$WORK"
    git init -q .
    git remote add origin "$REPO_URL"
    git config core.sparseCheckout false
    git sparse-checkout init --cone >/dev/null 2>&1 || true
    git sparse-checkout set "$FOLDER" >/dev/null 2>&1 || true
    git -c advice.detachedHead=false fetch -q --depth 1 --filter=blob:none origin "$PIN"
    git checkout -q FETCH_HEAD
  ) || die "could not download the Houdini payload"
  [ -f "$dir/system/lib64/libhoudini.so" ] || die "the payload has no lib64/libhoudini.so"
}

# ---------------------------------------------------------------- staging
# Copy the payload parts we need into a staging tree and list them as
# "mode relative-path" lines, so the debugfs batch stays simple.
stage_payload() {
  local dir stage
  dir="$(payload_dir)"
  stage="$WORK/stage"
  rm -rf "$stage"
  mkdir -p "$stage"

  case "$ABI" in
    arm64)
      mkdir -p "$stage/lib64" "$stage/bin" "$stage/etc" "$stage/fake-libs64" "$stage/fake-libs"
      cp -a "$dir/system/lib64/libhoudini.so" "$stage/lib64/"
      cp -a "$dir/system/lib64/arm64" "$stage/lib64/"
      cp -a "$dir/system/bin/houdini64" "$stage/bin/"
      cp -a "$dir/system/bin/enable_nativebridge" "$stage/bin/"
      cp -a "$dir/system/etc/binfmt_misc" "$stage/etc/"
      cp -a "$dir/system/fake-libs/." "$stage/fake-libs/"
      cp -a "$dir/system/fake-libs64/." "$stage/fake-libs64/"
      ;;
    arm32)
      mkdir -p "$stage/lib" "$stage/bin" "$stage/etc" "$stage/fake-libs"
      cp -a "$dir/system/lib/libhoudini.so" "$stage/lib/"
      cp -a "$dir/system/lib/arm" "$stage/lib/"
      cp -a "$dir/system/bin/houdini" "$stage/bin/"
      cp -a "$dir/system/bin/enable_nativebridge" "$stage/bin/"
      cp -a "$dir/system/etc/binfmt_misc" "$stage/etc/"
      cp -a "$dir/system/fake-libs/." "$stage/fake-libs/"
      ;;
    both)
      mkdir -p "$stage"
      cp -a "$dir/system/." "$stage/"
      ;;
  esac

  case "$FILES_FILTER" in
    fake-libs)
      find "$stage" -type f ! -path "$stage/fake-libs/libart.so" ! -path "$stage/fake-libs64/libart.so" -delete
      find "$stage" -depth -mindepth 1 -type d -empty -delete
      [ -f "$stage/fake-libs/libart.so" ] && [ -f "$stage/fake-libs64/libart.so" ] ||
        die "the payload has no fake-libs/libart.so and fake-libs64/libart.so pair"
      ;;
    no-fake-libs)
      rm -f "$stage/fake-libs/libart.so" "$stage/fake-libs64/libart.so"
      find "$stage" -depth -mindepth 1 -type d -empty -delete
      ;;
    fake-libs+arm64)
      # Keep the stock fake-libs stubs and the arm64 half: bin/houdini64,
      # lib64/libhoudini.so and lib64/arm64/. Drop every arm32 file.
      find "$stage" -type f \
        ! -path "$stage/fake-libs/libart.so" \
        ! -path "$stage/fake-libs64/libart.so" \
        ! -path "$stage/lib64/libhoudini.so" \
        ! -path "$stage/lib64/arm64/*" \
        ! -path "$stage/bin/houdini64" -delete
      find "$stage" -depth -mindepth 1 -type d -empty -delete
      [ -f "$stage/fake-libs/libart.so" ] && [ -f "$stage/fake-libs64/libart.so" ] ||
        die "the payload has no fake-libs/libart.so and fake-libs64/libart.so pair"
      [ -f "$stage/bin/houdini64" ] || die "the payload has no bin/houdini64"
      [ -f "$stage/lib64/libhoudini.so" ] || die "the payload has no lib64/libhoudini.so"
      ;;
    fake-libs+arm32)
      # Keep the stock fake-libs stubs and the arm32 half: bin/houdini,
      # lib/libhoudini.so and lib/arm/. Drop every arm64 file.
      find "$stage" -type f \
        ! -path "$stage/fake-libs/libart.so" \
        ! -path "$stage/fake-libs64/libart.so" \
        ! -path "$stage/lib/libhoudini.so" \
        ! -path "$stage/lib/arm/*" \
        ! -path "$stage/bin/houdini" -delete
      find "$stage" -depth -mindepth 1 -type d -empty -delete
      [ -f "$stage/fake-libs/libart.so" ] ||
        die "the payload has no fake-libs/libart.so"
      [ -f "$stage/bin/houdini" ] || die "the payload has no bin/houdini"
      [ -f "$stage/lib/libhoudini.so" ] || die "the payload has no lib/libhoudini.so"
      ;;
  esac

  # No /proc/cpuinfo mount: Houdini wants to see x86 host information there, and
  # it tries to put its own x86 cpuinfo in place itself. The old StackLinux
  # script mounted an ARM cpuinfo instead, which is the opposite of what it
  # needs. The start failure (0x00010002) comes from the ChromeOS CPUID check
  # for a GenuineIntel CPU, not from cpuinfo.
  printf '%s\n' "$stage"
}

payload_bytes() { du -sb --apparent-size "$1" | cut -f1; }

# debugfs has no sif field for extended attributes, so write the
# security.selinux xattr with ea_set. The value ends in a NUL byte, like the
# label that libselinux writes.
selinux_value_file() {
  local f
  f="$(mktemp)"
  printf '%s\0' "$SELINUX_CONTEXT" > "$f"
  printf '%s' "$f"
}

# Relative paths of the staged files, one per line.
staged_files() { (cd "$1" && find . -type f | sed 's|^\./||' | sort); }
staged_dirs() { (cd "$1" && find . -mindepth 1 -type d | sed 's|^\./||' | sort); }

# 0755 for the two binfmt runners and the enable script, 0644 for everything
# else, which is what upstream fix_permissions.sh does.
staged_mode() {
  case "$1" in
    bin/houdini|bin/houdini64|bin/enable_nativebridge) printf '0100755' ;;
    *) printf '0100644' ;;
  esac
}

# ---------------------------------------------------------------- build.prop
# Houdini needs the native bridge property and the ARM ABIs in the ABI lists.
# The Android 9 image already has the isa and enable.native.bridge lines.
patch_build_prop() {
  local prefix="$1"
  local bp; bp="$(mktemp)"
  debugfs -R "dump $prefix/build.prop $bp" "$IMAGE" >/dev/null 2>&1 || die "could not read build.prop"
  sed -i \
    -e 's|^ro\.dalvik\.vm\.native\.bridge=.*|ro.dalvik.vm.native.bridge=libhoudini.so|' \
    -e 's|^ro\.enable\.native\.bridge\.exec=.*|ro.enable.native.bridge.exec=1|' \
    -e 's|^ro\.product\.cpu\.abilist=.*|ro.product.cpu.abilist=x86_64,x86,arm64-v8a,armeabi-v7a,armeabi|' \
    -e 's|^ro\.product\.cpu\.abilist64=.*|ro.product.cpu.abilist64=x86_64,arm64-v8a|' \
    "$bp"
  grep -q '^ro\.dalvik\.vm\.native\.bridge=' "$bp" ||
    printf 'ro.dalvik.vm.native.bridge=libhoudini.so\n' >> "$bp"
  grep -q '^ro\.enable\.native\.bridge\.exec=1' "$bp" ||
    printf 'ro.enable.native.bridge.exec=1\n' >> "$bp"
  grep -q '^ro\.dalvik\.vm\.isa\.arm=' "$bp" ||
    printf 'ro.dalvik.vm.isa.arm=x86\n' >> "$bp"
  grep -q '^ro\.dalvik\.vm\.isa\.arm64=' "$bp" ||
    printf 'ro.dalvik.vm.isa.arm64=x86_64\n' >> "$bp"
  grep -q '^ro\.product\.cpu\.abilist=' "$bp" ||
    printf 'ro.product.cpu.abilist=x86_64,x86,arm64-v8a,armeabi-v7a,armeabi\n' >> "$bp"
  grep -q '^ro\.product\.cpu\.abilist64=' "$bp" ||
    printf 'ro.product.cpu.abilist64=x86_64,arm64-v8a\n' >> "$bp"
  if ! grep -q '^# StackLinux ARM translation (Houdini)' "$bp"; then
    printf '\n# StackLinux ARM translation (Houdini, added by scripts/install-houdini.sh)\n' >> "$bp"
  fi
  debugfs -w -R "rm $prefix/build.prop" "$IMAGE" >/dev/null 2>&1
  debugfs -w -R "write $bp $prefix/build.prop" "$IMAGE" >/dev/null 2>&1
  debugfs -w -R "sif $prefix/build.prop mode 0100600" "$IMAGE" >/dev/null 2>&1
  debugfs -w -R "sif $prefix/build.prop uid 0" "$IMAGE" >/dev/null 2>&1
  debugfs -w -R "sif $prefix/build.prop gid 0" "$IMAGE" >/dev/null 2>&1
  local sel; sel="$(selinux_value_file)"
  debugfs -w -R "ea_set -f $sel $prefix/build.prop security.selinux" "$IMAGE" >/dev/null 2>&1
  rm -f "$bp" "$sel"
}

# ---------------------------------------------------------------- init service
# The binfmt_misc entries are kernel state, so they must be registered on every
# boot. enable_nativebridge does that; this init service runs it once Android
# starts, before any app is launched.
write_binfmt_init() {
  local prefix="$1" rc sel
  rc="$(mktemp)"
  sel="$(selinux_value_file)"
  cat > "$rc" <<'EOF'
# StackLinux ARM translation (added by scripts/install-houdini.sh).
# Registers the Houdini binfmt_misc entries on every boot. They are kernel
# state, so they do not survive a reboot.
on post-fs-data
    exec - root root -- /system/bin/enable_nativebridge
EOF
  if image_has_dir "$prefix/etc/init"; then
    debugfs -w -R "rm $prefix/etc/init/stacklinux-houdini.rc" "$IMAGE" >/dev/null 2>&1
    debugfs -w -R "write $rc $prefix/etc/init/stacklinux-houdini.rc" "$IMAGE" >/dev/null 2>&1
    debugfs -w -R "sif $prefix/etc/init/stacklinux-houdini.rc mode 0100644" "$IMAGE" >/dev/null 2>&1
    debugfs -w -R "ea_set -f $sel $prefix/etc/init/stacklinux-houdini.rc security.selinux" "$IMAGE" >/dev/null 2>&1
    say "added the boot service $prefix/etc/init/stacklinux-houdini.rc"
  else
    say "WARN: no $prefix/etc/init folder, so binfmt is not registered at boot"
  fi
  rm -f "$rc" "$sel"
}

# ---------------------------------------------------------------- verify
verify_image() {
  local prefix; prefix="$(image_prefix)"
  local bad=0
  if [ "$FILES_FILTER" = "fake-libs" ]; then
    say "file filter: fake-libs"
    local f
    for f in fake-libs/libart.so fake-libs64/libart.so; do
      if image_has "$prefix/$f" && [ "$(image_file_size "$prefix/$f")" != "0" ]; then
        printf '  OK   %s\n' "/$f"
      else
        printf '  MISS %s\n' "/$f"
        bad=1
      fi
    done
    if [ "$bad" = 0 ]; then
      say "PASS: the Houdini fake-libs files are in the image"
    else
      say "FAIL: the image is not complete. Run the installer without --verify."
    fi
    return "$bad"
  fi
  local bp; bp="$(mktemp)"
  debugfs -R "dump $prefix/build.prop $bp" "$IMAGE" >/dev/null 2>&1
  if [ "$SERVICE_PARTS" = 1 ]; then
    say "build.prop at $prefix/build.prop"
    while IFS= read -r prop; do
      if grep -qxF "$prop" "$bp"; then
        printf '  OK   %s\n' "$prop"
      else
        printf '  MISS %s\n' "$prop"
        bad=1
      fi
    done <<'EOF'
ro.dalvik.vm.native.bridge=libhoudini.so
ro.enable.native.bridge.exec=1
ro.dalvik.vm.isa.arm=x86
ro.dalvik.vm.isa.arm64=x86_64
EOF
    # A second, older line with 0 would be read after the good one by some
    # loaders, so refuse it instead of hoping.
    if grep -qx 'ro\.enable\.native\.bridge\.exec=0' "$bp"; then
      printf '  MISS ro.enable.native.bridge.exec=0 is still in build.prop\n'
      bad=1
    fi
    local abis; abis="$(grep '^ro\.product\.cpu\.abilist=' "$bp" | head -1)"
    case "$abis" in
      *arm64-v8a*|*armeabi-v7a*) printf '  OK   %s\n' "$abis" ;;
      *) printf '  MISS an ARM ABI in: %s\n' "${abis:-<none>}"; bad=1 ;;
    esac
  else
    printf '  SKIP build.prop property patch (service parts disabled)\n'
  fi
  rm -f "$bp"

  # Check only the parts that this image has: the arm64 half, the arm32 half,
  # or both.
  local f arch64=0 arch32=0
  local -a want=()
  has_arch64 "$prefix" && { arch64=1; want+=(/lib64/libhoudini.so /bin/houdini64 /lib64/arm64/libc.so); }
  has_arch32 "$prefix" && { arch32=1; want+=(/lib/libhoudini.so /bin/houdini /lib/arm/libc.so); }
  if [ "$SERVICE_PARTS" = 1 ]; then
    [ "$arch64" = 1 ] && want+=(/etc/binfmt_misc/arm64_dyn)
    [ "$arch32" = 1 ] && want+=(/etc/binfmt_misc/arm_dyn)
  fi
  if [ "$arch64" = 0 ] && [ "$arch32" = 0 ]; then
    printf '  MISS libhoudini.so in /lib and /lib64\n'
    bad=1
  elif [ "$arch64" = 1 ]; then
    printf '  OK   arm64 (arm64-v8a) half is in the image\n'
  elif [ "$arch32" = 1 ]; then
    printf '  OK   arm32 (armeabi-v7a) half is in the image\n'
  fi
  [ "$arch64" = 1 ] && [ "$arch32" = 1 ] && printf '  OK   both ARM halves are in the image\n'
  for f in "${want[@]}"; do
    if image_has "$prefix$f"; then printf '  OK   %s\n' "$f"; else printf '  MISS %s\n' "$f"; bad=1; fi
  done

  # A ramdisk default.prop that still names another bridge beats the build.prop.
  if [ "$SERVICE_PARTS" = 0 ]; then
    printf '  SKIP ramdisk default.prop patch was not applied (service parts disabled)\n'
  elif [ "$RAMDISK_PATCH" = 0 ]; then
    printf '  SKIP ramdisk default.prop patch was not applied (--no-ramdisk / STACKLINUX_HOUDINI_RAMDISK=0)\n'
  elif [ "${#RAMDISKS[@]}" = 0 ]; then
    printf '  SKIP ramdisk default.prop patch was not applied (no --ramdisk given)\n'
  else
    printf '  INFO ramdisk default.prop patch was applied to the ramdisk(s)\n'
    for rd in "${RAMDISKS[@]}"; do
      if [ ! -s "$rd" ]; then
        printf '  MISS ramdisk %s (not found)\n' "$rd"
        bad=1
        continue
      fi
      python3 "$ROOT/scripts/patch-default-prop.py" "$rd" --check \
        ro.dalvik.vm.native.bridge=libhoudini.so >/dev/null 2>&1
      case $? in
        0) printf '  OK   ramdisk %s sets libhoudini.so\n' "$rd" ;;
        1) printf '  MISS ramdisk %s does not set libhoudini.so\n' "$rd"; bad=1 ;;
        *) printf '  OK   ramdisk %s has no default.prop (nothing overrides build.prop)\n' "$rd" ;;
      esac
    done
  fi
  if [ "$bad" = 0 ]; then
    say "PASS: Houdini and the ARM properties are in the image"
  else
    say "FAIL: the image is not complete. Run the installer without --verify."
  fi
  return "$bad"
}

# ---------------------------------------------------------------- main
need_tool debugfs e2fsprogs
need_tool dumpe2fs e2fsprogs
need_tool resize2fs e2fsprogs

if [ "$VERIFY" = 1 ]; then
  [ -f "$IMAGE" ] || die "image not found: $IMAGE"
  verify_image
  exit $?
fi

[ -f "$IMAGE" ] || die "image not found: $IMAGE (run scripts/setup.sh first, or pass --image)"

say "image: $IMAGE"
say "ABI: $ABI"
say "file filter: $FILES_FILTER"
if [ "$DRY_RUN" = 1 ]; then
  say "plan: download Houdini $FOLDER (pin ${PIN:0:12}), stage the $ABI files,"
  say "      write them into the image with debugfs,"
  if [ "$PROPS" = 1 ]; then
    say "      patch build.prop,"
  else
    say "      skip the build.prop patch,"
  fi
  if [ "$SERVICE_PARTS" = 0 ]; then
    say "      skip the boot rc and binfmt entries (--no-service),"
  else
    if [ "$RAMDISK_PATCH" = 1 ]; then
      say "      patch the ramdisk default.prop ($(( ${#RAMDISKS[@]} )) file(s)),"
    else
      say "      skip the ramdisk default.prop patch,"
    fi
    say "      add the binfmt boot service,"
  fi
  say "      then print what changed."
  say "dry run: nothing was changed"
  exit 0
fi

fetch_payload
STAGE="$(stage_payload)"
if [ "$FILES_FILTER" = "fake-libs" ]; then
  say "file filter: installing only fake-libs/libart.so and fake-libs64/libart.so"
elif [ "$FILES_FILTER" = "no-fake-libs" ]; then
  say "file filter: installing all files except the fake-libs pair"
elif [ "$FILES_FILTER" = "fake-libs+arm64" ]; then
  say "file filter: installing only the fake-libs pair and the arm64 half"
elif [ "$FILES_FILTER" = "fake-libs+arm32" ]; then
  say "file filter: installing only the fake-libs pair and the arm32 half"
fi
if [ "$SERVICE_PARTS" = 0 ]; then
  if [ "$KEEP_SCRIPT" = 1 ]; then
    say "boot parts disabled: keeping /system/bin/enable_nativebridge only"
  else
    rm -f "$STAGE/bin/enable_nativebridge"
    say "boot parts disabled: installing binaries and libs only"
  fi
  rm -rf "$STAGE/etc/binfmt_misc"
  say "no rc service, binfmt entries, build.prop or ramdisk changes"
fi
DIRS="$(staged_dirs "$STAGE")"
BYTES="$(payload_bytes "$STAGE")"

PREFIX="$(image_prefix)"

# The image may already carry /fake-libs and /fake-libs64 stubs for its own
# native bridge. Report what was there, then overwrite it with the payload's
# stubs: Houdini loads its own shadow libart.so, and a stub from another bridge
# makes its init fail with failed(0x00010002).
report_existing() {
  local f size
  for f in fake-libs/libart.so fake-libs64/libart.so; do
    image_has "$PREFIX/$f" || continue
    size="$(image_file_size "$PREFIX/$f")"
    say "image already has /$f ($size bytes), replacing it with the Houdini stub"
  done
}

report_existing

FILES=""
while IFS= read -r f; do
  [ -n "$f" ] || continue
  FILES="$FILES$f
"
done <<EOF
$(staged_files "$STAGE")
EOF
COUNT="$(printf '%s\n' "$FILES" | grep -c . || true)"
say "payload: $COUNT files, $(( BYTES / 1024 / 1024 )) MB"
FREE="$(image_free_bytes)"
say "free space in the image: $(( FREE / 1024 / 1024 )) MB"
NEED=$(( BYTES + MARGIN_MB * 1024 * 1024 ))
if [ "$FREE" -lt "$NEED" ]; then
  if [ "$GROW" = 1 ]; then
    image_grow $(( NEED - FREE + 16 * 1024 * 1024 ))
  else
    die "the image has $(( FREE / 1024 / 1024 )) MB free but the payload needs $(( NEED / 1024 / 1024 )) MB; run again without --no-grow"
  fi
fi

# Make sure the target folders exist.
MKDIRS=""
while IFS= read -r d; do
  [ -n "$d" ] || continue
  if ! image_has_dir "$PREFIX/$d"; then MKDIRS="$MKDIRS $d"; fi
done <<EOF
$DIRS
EOF
for d in $MKDIRS; do
  say "mkdir $PREFIX/$d"
  debugfs -w -R "mkdir $PREFIX/$d" "$IMAGE" >/dev/null 2>&1 || true
  debugfs -w -R "sif $PREFIX/$d mode 040755" "$IMAGE" >/dev/null 2>&1 || true
done

# One debugfs run for all the files: remove any older copy, write the new one,
# then set owner and mode to what upstream asks for.
CMDS="$(mktemp)"
SELCTX="$(selinux_value_file)"
{
  printf '%s\n' "$FILES" | while IFS= read -r f; do
    [ -n "$f" ] || continue
    printf 'rm %s/%s\n' "$PREFIX" "$f"
    printf 'write %s/%s %s/%s\n' "$STAGE" "$f" "$PREFIX" "$f"
    printf 'sif %s/%s mode %s\n' "$PREFIX" "$f" "$(staged_mode "$f")"
    printf 'sif %s/%s uid 0\n' "$PREFIX" "$f"
    printf 'sif %s/%s gid 0\n' "$PREFIX" "$f"
    printf 'ea_set -f %s %s/%s security.selinux\n' "$SELCTX" "$PREFIX" "$f"
  done
} > "$CMDS"
say "writing $COUNT files into the image (this takes a moment)"
debugfs -w -f "$CMDS" "$IMAGE" >/dev/null 2>&1 || die "debugfs could not write the files"
rm -f "$CMDS" "$SELCTX"

# The ABI list in build.prop is what PackageManager reads when it decides
# whether an APK fits the device. Houdini runs ARM code, but without
# arm64-v8a in ro.product.cpu.abilist Android still refuses an arm64-only
# APK with INSTALL_FAILED_NO_MATCHING_ABIS (run 118). That list is not a
# boot service, so it is patched even with --no-service.
if [ "$PROPS" = 1 ]; then
  patch_build_prop "$PREFIX"
else
  say "skipped build.prop properties (--no-props)"
fi
if [ "$SERVICE_PARTS" = 1 ] || [ "$KEEP_RC" = 1 ]; then
  write_binfmt_init "$PREFIX"
elif [ "$SERVICE_PARTS" = 0 ]; then
  say "skipped the binfmt boot service (--no-service)"
fi

# The ramdisk default.prop wins over build.prop, so the bridge has to be set
# in both places. The stock Android 9 ramdisk says libnb.so and that silently
# wins, even with the build.prop line in place.
if [ "$SERVICE_PARTS" = 0 ]; then
  say "skipped the ramdisk default.prop patch (--no-service)"
elif [ "$RAMDISK_PATCH" = 0 ]; then
  say "skipped the ramdisk default.prop patch (--no-ramdisk / STACKLINUX_HOUDINI_RAMDISK=0)"
else
  for rd in ${RAMDISKS[@]+${RAMDISKS[@]}}; do
    [ -s "$rd" ] || { say "note: ramdisk $rd is missing, so its default.prop was not patched"; continue; }
    if python3 "$ROOT/scripts/patch-default-prop.py" "$rd" \
         ro.dalvik.vm.native.bridge=libhoudini.so ro.enable.native.bridge.exec=1; then
      say "patched the ramdisk default.prop in $rd"
    else
      say "WARN: could not patch the ramdisk default.prop in $rd (the build.prop line is set)"
    fi
  done
fi

if [ "$ABI" = arm64 ] && [ "$(image_file_size "$PREFIX/lib/libhoudini.so")" = "0" ]; then
  say "note: the image still has the empty 32-bit placeholder, so 32-bit ARM apps will not run."
  say "note: use --abi both to add the arm32 half too (needs about 110 MB more)."
fi

[ "$KEEP" = 1 ] || rm -rf "$STAGE"

say "done"
say "after the guest boots, check it with: adb shell logcat -d | grep -i nativebridge"
say "and: adb shell getprop ro.dalvik.vm.native.bridge"
say "check the image any time with: bash scripts/install-houdini.sh --image $IMAGE --verify"
