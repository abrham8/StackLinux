#!/bin/bash
# Download and install Google's libndk translation for a StackLinux guest.
set -euo pipefail

TARGET=qemu
ANDROID_VERSION=11
SERIAL="${ANDROID_SERIAL:-}"
DRY_RUN=0
VERIFY=0

usage() {
  cat <<'EOF'
Usage: bash scripts/install-libndk.sh [--target qemu|waydroid] [options]

Options:
  --target TARGET       Guest type (default: qemu)
  --android-version N   libndk bundle version, 11 or 13 (default: 11)
  --serial SERIAL       adb device serial (or set ANDROID_SERIAL)
  --verify              Check installed properties and guest ABI list
  --dry-run             Print the download/install or verification plan
  -h, --help            Show this help
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --target) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; TARGET="$2"; shift 2 ;;
    --android-version) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; ANDROID_VERSION="$2"; shift 2 ;;
    --serial) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; SERIAL="$2"; shift 2 ;;
    --verify) VERIFY=1; shift ;;
    --dry-run) DRY_RUN=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
done

case "$TARGET" in qemu|waydroid) ;; *) echo "Unsupported target: $TARGET" >&2; exit 2 ;; esac

case "$ANDROID_VERSION" in
  11)
    COMMIT=9324a8914b649b885dad6f2bfd14a67e5d1520bf
    MD5=c9572672d1045594448068079b34c350
    ;;
  13)
    COMMIT=68734c52556d3d7a6db34c603dd9276915c29f2f
    MD5=0b2207c490fcb400aa5c87fcf0d52d38
    ;;
  *) echo "Unsupported libndk bundle version: $ANDROID_VERSION (use 11 or 13)" >&2; exit 2 ;;
esac
URL="https://github.com/supremegamers/vendor_google_proprietary_ndk_translation-prebuilt/archive/$COMMIT.zip"

ADB=(adb)
[ -n "$SERIAL" ] && ADB+=( -s "$SERIAL" )

say() { printf '[libndk] %s\n' "$*"; }

guest_sdk() {
  "${ADB[@]}" shell getprop ro.build.version.sdk | tr -d '\r'
}

# The Android 11 libndk bundle needs API 30 or newer. On older guests (the
# Android 9 image) the native bridge never maps into zygote and ARM apps crash.
check_guest_sdk() {
  local sdk="$1"
  case "$sdk" in
    ''|*[!0-9]*)
      say "WARN: could not read the guest Android version (ro.build.version.sdk='$sdk')"
      return 0
      ;;
  esac
  if [ "$sdk" -lt 30 ]; then
    say "FAIL: guest is Android API $sdk. The Android 11 libndk bundle needs API 30 or newer."
    say "FAIL: ARM apps (for example Roblox) will crash on launch with UnsatisfiedLinkError."
    return 3
  fi
  return 0
}

verify_bridge() {
  local prop value abis sdk
  local -a checks=(
    ro.dalvik.vm.native.bridge=libndk_translation.so
    ro.enable.native.bridge.exec=1
    ro.dalvik.vm.isa.arm=x86
    ro.dalvik.vm.isa.arm64=x86_64
  )
  for check in "${checks[@]}"; do
    prop="${check%%=*}"
    value="${check#*=}"
    say "adb shell getprop $prop"
    if [ "$DRY_RUN" = 1 ]; then
      continue
    fi
    local actual
    actual="$("${ADB[@]}" shell getprop "$prop" | tr -d '\r')"
    printf '  %s=%s\n' "$prop" "$actual"
    [ "$actual" = "$value" ] || { say "FAIL: expected $value"; return 1; }
  done
  say "adb shell getprop ro.product.cpu.abilist"
  say "adb shell getprop ro.build.version.sdk"
  [ "$DRY_RUN" = 1 ] && return 0
  abis="$("${ADB[@]}" shell getprop ro.product.cpu.abilist | tr -d '\r')"
  sdk="$(guest_sdk)"
  printf '  ro.build.version.sdk=%s\n' "$sdk"
  check_guest_sdk "$sdk" || return 3
  printf '  ro.product.cpu.abilist=%s\n' "$abis"
  case ",$abis," in
    *,arm64-v8a,*|*,armeabi-v7a,*) ;;
    *) say "FAIL: no ARM ABI found in guest ABI list"; return 1 ;;
  esac
  say "PASS: native bridge properties and ARM ABI are present"
}

if [ "$VERIFY" = 1 ]; then
  if [ "$DRY_RUN" = 1 ]; then
    verify_bridge
  else
    command -v "${ADB[0]}" >/dev/null || { say "adb was not found in PATH"; exit 1; }
    "${ADB[@]}" wait-for-device
    verify_bridge
  fi
  exit $?
fi

say "Target: $TARGET (Android $ANDROID_VERSION libndk bundle)"
say "Download: $URL"
say "Expected upstream MD5: $MD5"
if [ "$DRY_RUN" = 1 ]; then
  if [ "$TARGET" = qemu ]; then
    say "Commands: adb root; adb remount; adb push extracted system files to /system/; update /system/build.prop"
  else
    say "Commands: copy extracted system files to /var/lib/waydroid/overlay/system; update waydroid.cfg; waydroid upgrade -o"
  fi
  say "After installation/reboot: bash scripts/install-libndk.sh --target $TARGET${SERIAL:+ --serial $SERIAL} --verify"
  exit 0
fi

command -v curl >/dev/null || { say "curl is required"; exit 1; }
command -v md5sum >/dev/null || { say "md5sum is required"; exit 1; }
command -v python3 >/dev/null || { say "python3 is required to unpack the upstream zip"; exit 1; }

WORK="$(mktemp -d "${TMPDIR:-/tmp}/stacklinux-libndk.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
ZIP="$WORK/libndktranslation.zip"
EXTRACT="$WORK/extract"
mkdir -p "$EXTRACT"

say "Downloading the upstream prebuilt bundle"
curl -fL --retry 3 -o "$ZIP" "$URL"
printf '%s  %s\n' "$MD5" "$ZIP" | md5sum -c -
say "Unpacking the bundle"
python3 -m zipfile -e "$ZIP" "$EXTRACT"
PREBUILTS="$(find "$EXTRACT" -type d -name prebuilts -print -quit)"
[ -n "$PREBUILTS" ] || { say "Bundle did not contain its expected prebuilts directory"; exit 1; }
if [ ! -d "$PREBUILTS/bin" ] || [ ! -d "$PREBUILTS/lib64" ]; then
  say "Bundle is missing expected system directories"; exit 1;
fi

shopt -s nullglob
PAYLOAD_PATHS=(
  bin/arm bin/arm64
  bin/ndk_translation_program_runner_binfmt_misc
  bin/ndk_translation_program_runner_binfmt_misc_arm64
  etc/binfmt_misc etc/ld.config.arm.txt etc/ld.config.arm64.txt
  etc/init/ndk_translation.rc
  lib/arm lib64/arm64
)
PAYLOAD=()
for relative in "${PAYLOAD_PATHS[@]}"; do
  matches=( "$PREBUILTS/$relative" )
  for source in "${matches[@]}"; do
    [ -e "$source" ] && PAYLOAD+=( "$source" )
  done
done
for library_dir in lib lib64; do
  [ -d "$PREBUILTS/$library_dir" ] || continue
  while IFS= read -r -d '' source; do
    PAYLOAD+=( "$source" )
  done < <(find "$PREBUILTS/$library_dir" -maxdepth 1 -type f -name 'libndk*' -print0)
done
[ "${#PAYLOAD[@]}" -gt 0 ] || { say "No expected libndk payload files were found"; exit 1; }

cat > "$WORK/properties" <<'EOF'
ro.product.cpu.abilist=x86_64,x86,arm64-v8a,armeabi-v7a,armeabi
ro.product.cpu.abilist32=x86,armeabi-v7a,armeabi
ro.product.cpu.abilist64=x86_64,arm64-v8a
ro.dalvik.vm.native.bridge=libndk_translation.so
ro.enable.native.bridge.exec=1
ro.vendor.enable.native.bridge.exec=1
ro.vendor.enable.native.bridge.exec64=1
ro.ndk_translation.version=0.2.3
ro.dalvik.vm.isa.arm=x86
ro.dalvik.vm.isa.arm64=x86_64
EOF

if [ "$TARGET" = waydroid ]; then
  [ "$(id -u)" -eq 0 ] || { say "Run the Waydroid install as root (for example, sudo bash scripts/install-libndk.sh --target waydroid)"; exit 1; }
  WAYDROID_ROOT="${WAYDROID_ROOT:-/var/lib/waydroid}"
  CFG="${WAYDROID_CONFIG:-$WAYDROID_ROOT/waydroid.cfg}"
  OVERLAY="$WAYDROID_ROOT/overlay"
  [ -f "$CFG" ] || { say "Waydroid config not found at $CFG"; exit 1; }
  grep -qE '^[[:space:]]*mount_overlays[[:space:]]*=[[:space:]]*True[[:space:]]*$' "$CFG" || {
    say "Waydroid overlays are disabled; use casualsnek/waydroid_script for its mounted-image path."
    exit 1
  }
  say "Installing files into $OVERLAY/system (casualsnek/waydroid_script overlay layout)"
  for source in "${PAYLOAD[@]}"; do
    relative="${source#"$PREBUILTS"/}"
    destination="$OVERLAY/system/$relative"
    say "Installing $relative"
    if [ -d "$source" ]; then
      mkdir -p "$destination"
      cp -a "$source/." "$destination/"
      if [[ "$relative" == bin/* ]]; then
        find "$destination" -type d -exec chmod 0755 {} +
        find "$destination" -type f -exec chmod 0777 {} +
        find "$destination" -exec chown 0:2000 {} +
      else
        find "$destination" -type d -exec chmod 0755 {} +
        find "$destination" -type f -exec chmod 0644 {} +
        find "$destination" -exec chown 0:0 {} +
      fi
    else
      mkdir -p "$(dirname "$destination")"
      cp -a "$source" "$destination"
      if [[ "$relative" == bin/* ]]; then
        chmod 0777 "$destination"
        chown 0:2000 "$destination"
      else
        chmod 0644 "$destination"
        chown 0:0 "$destination"
      fi
    fi
  done
  [ -e "$CFG.stacklinux-libndk.bak" ] || cp -a "$CFG" "$CFG.stacklinux-libndk.bak"
  say "Setting libndk properties in $CFG"
  awk -v props="$WORK/properties" '
    BEGIN {
      while ((getline line < props) > 0) {
        split(line, pair, "="); values[pair[1]]=line; keys[++count]=pair[1]
      }
      close(props)
    }
    function add_missing( i) {
      for (i=1; i<=count; i++)
        if (!(keys[i] in written)) print values[keys[i]]
    }
    /^\[properties\][[:space:]]*$/ {
      if (in_properties) add_missing()
      in_properties=1; section_found=1; print; next
    }
    /^\[/ {
      if (in_properties) { add_missing(); in_properties=0 }
      print; next
    }
    in_properties && /^[^#;[:space:]][^=]*=/ {
      key=$0; sub(/=.*/, "", key)
      if (key in values) {
        if (!(key in written)) print values[key]
        written[key]=1
        next
      }
    }
    { print }
    END {
      if (in_properties) add_missing()
      if (!section_found) {
        print "[properties]"
        add_missing()
      }
    }
  ' "$CFG" > "$WORK/waydroid.cfg"
  cat "$WORK/waydroid.cfg" > "$CFG"
  say "Applying the overlay with waydroid upgrade -o"
  waydroid upgrade -o
  say "Waydroid install complete; run with --target waydroid --verify after the guest is reachable over adb."
  exit 0
fi

command -v "${ADB[0]}" >/dev/null || { say "adb was not found in PATH"; exit 1; }
say "Waiting for the QEMU guest at ${SERIAL:-the default adb device}"
"${ADB[@]}" wait-for-device
GUEST_SDK="$(guest_sdk)"
case "$GUEST_SDK" in
  ''|*[!0-9]*) ;;
  *)
    if [ "$GUEST_SDK" -lt 30 ]; then
      say "WARN: guest is Android API $GUEST_SDK. The Android 11 libndk bundle needs API 30 or newer, so ARM apps will not run on this guest."
    fi
    ;;
esac
say "Requesting adb root and a writable system partition"
"${ADB[@]}" root
"${ADB[@]}" wait-for-device
"${ADB[@]}" remount || true
if ! "${ADB[@]}" shell 'mount | grep " /system " | grep -q "(rw,"' 2>/dev/null; then
  say "adb remount left /system read-only; remounting the system loop device directly"
  "${ADB[@]}" shell 'blockdev --setrw /dev/block/loop0 2>/dev/null; mount -o rw,remount /system 2>/dev/null' || true
fi
if ! "${ADB[@]}" shell 'mount | grep " /system " | grep -q "(rw,"' 2>/dev/null; then
  say "FAIL: /system is still read-only; cannot install libndk"
  exit 1
fi

say "Pushing translation files into /system"
for source in "${PAYLOAD[@]}"; do
  relative="${source#"$PREBUILTS"/}"
  destination="/system/$(dirname "$relative")"
  say "adb push $relative to $destination/"
  "${ADB[@]}" shell mkdir -p "$destination"
  "${ADB[@]}" push "$source" "$destination/"
done
for relative in bin/arm bin/arm64 bin/ndk_translation_program_runner_binfmt_misc \
    bin/ndk_translation_program_runner_binfmt_misc_arm64; do
  [ -e "$PREBUILTS/$relative" ] || continue
  "${ADB[@]}" shell chown -R 0:2000 "/system/$relative"
  "${ADB[@]}" shell "find /system/$relative -type d -exec chmod 0755 {} +; find /system/$relative -type f -exec chmod 0777 {} +"
done
for relative in etc/binfmt_misc etc/ld.config.arm.txt etc/ld.config.arm64.txt \
    etc/init/ndk_translation.rc lib/arm lib64/arm64; do
  [ -e "$PREBUILTS/$relative" ] || continue
  "${ADB[@]}" shell chown -R 0:0 "/system/$relative"
  "${ADB[@]}" shell "find /system/$relative -type d -exec chmod 0755 {} +; find /system/$relative -type f -exec chmod 0644 {} +"
done
for source in "${PAYLOAD[@]}"; do
  relative="${source#"$PREBUILTS"/}"
  case "$relative" in
    lib/libndk*|lib64/libndk*)
      "${ADB[@]}" shell chown 0:0 "/system/$relative"
      "${ADB[@]}" shell chmod 0644 "/system/$relative"
      ;;
  esac
done
"${ADB[@]}" shell restorecon -RF /system/bin/arm /system/bin/arm64 /system/bin/ndk_translation_program_runner_binfmt_misc /system/bin/ndk_translation_program_runner_binfmt_misc_arm64 /system/lib/arm /system/lib64/arm64 /system/lib/libndk* /system/lib64/libndk* /system/etc/binfmt_misc /system/etc/ld.config.arm.txt /system/etc/ld.config.arm64.txt /system/etc/init/ndk_translation.rc

say "Updating /system/build.prop (existing properties are replaced, not duplicated)"
"${ADB[@]}" pull /system/build.prop "$WORK/build.prop"
awk -v props="$WORK/properties" -F= '
  BEGIN {
    while ((getline line < props) > 0) {
      split(line, pair, "="); values[pair[1]]=line; keys[++count]=pair[1]
    }
    close(props)
  }
  /^[^#[:space:]][^=]*=/ {
    key=$1
    if (key in values) {
      if (!(key in written)) print values[key]
      written[key]=1
      next
    }
  }
  { print }
  END {
    for (i=1; i<=count; i++) if (!(keys[i] in written)) print values[keys[i]]
  }
' "$WORK/build.prop" > "$WORK/build.prop.new"
"${ADB[@]}" push "$WORK/build.prop.new" /system/build.prop
"${ADB[@]}" shell chown 0:0 /system/build.prop
"${ADB[@]}" shell chmod 0644 /system/build.prop
"${ADB[@]}" shell restorecon /system/build.prop
say "Updating /default.prop in the guest ramdisk (it overrides ro.dalvik.vm.native.bridge)"
SYSDISK_MOUNT=/data/local/tmp/stacklinux-sysdisk
"${ADB[@]}" shell "mkdir -p $SYSDISK_MOUNT; mount -t ext4 -o rw /dev/block/vdb $SYSDISK_MOUNT 2>/dev/null || true"
if ! "${ADB[@]}" shell "test -f $SYSDISK_MOUNT/ramdisk.img" 2>/dev/null; then
  say "FAIL: could not mount the system disk (/dev/block/vdb) in the guest to update ramdisk.img"
  exit 1
fi
"${ADB[@]}" exec-out cat "$SYSDISK_MOUNT/ramdisk.img" > "$WORK/ramdisk.img"
python3 - "$WORK/ramdisk.img" "$WORK/ramdisk.new.img" <<'PY'
import gzip, sys
src, dst = sys.argv[1], sys.argv[2]
data = gzip.open(src, 'rb').read()
out = bytearray()
pos = 0
patched = False
while True:
    hdr = data[pos:pos+110]
    magic = hdr[:6]
    if magic not in (b'070701', b'070702'):
        raise SystemExit('unexpected ramdisk cpio format')
    fields = [int(hdr[6+i*8:14+i*8], 16) for i in range(13)]
    filesize = fields[6]
    namesize = fields[11]
    name = data[pos+110:pos+110+namesize-1]
    start = (pos + 110 + namesize + 3) & ~3
    content = bytearray(data[start:start+filesize])
    nxt = (start + filesize + 3) & ~3
    if name.lstrip(b'./') == b'default.prop':
        lines = content.split(b'\n')
        found = False
        for i, line in enumerate(lines):
            if line.startswith(b'ro.dalvik.vm.native.bridge='):
                lines[i] = b'ro.dalvik.vm.native.bridge=libndk_translation.so'
                found = True
        if not found:
            if lines and lines[-1] == b'':
                lines.insert(len(lines)-1, b'ro.dalvik.vm.native.bridge=libndk_translation.so')
            else:
                lines.append(b'ro.dalvik.vm.native.bridge=libndk_translation.so')
        content = b'\n'.join(lines)
        filesize = len(content)
        patched = True
    nf = fields[:]
    nf[6] = filesize
    if magic == b'070702':
        nf[12] = sum(content) & 0xffffffff
    out += magic + b''.join(b'%08X' % f for f in nf) + name + b'\0'
    while len(out) % 4:
        out.append(0)
    out += content
    while len(out) % 4:
        out.append(0)
    pos = nxt
    if name == b'TRAILER!!!':
        out += data[pos:]
        break
if not patched:
    raise SystemExit('default.prop not found in ramdisk.img')
with gzip.open(dst, 'wb', compresslevel=9) as f:
    f.write(out)
PY
"${ADB[@]}" push "$WORK/ramdisk.new.img" "$SYSDISK_MOUNT/ramdisk.img" >/dev/null
"${ADB[@]}" shell "chown 0:0 $SYSDISK_MOUNT/ramdisk.img; chmod 0660 $SYSDISK_MOUNT/ramdisk.img; sync; umount $SYSDISK_MOUNT; rmdir $SYSDISK_MOUNT"
say "QEMU install complete. Reboot the guest, then run this script with --verify."
