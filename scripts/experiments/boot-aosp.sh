#!/bin/bash
# Experimental boot of AOSP Android 11 x86_64 under upstream QEMU (TCG or KVM).
# Usage: boot-aosp.sh [image_dir] [run_dir]
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/.toolchain/env.sh"
IMG="${1:-/tmp/sl/aosp11/x86_64}"
RUN="${2:-/tmp/sl/run}"
mkdir -p "$RUN"; cd "$RUN" || exit 1
rm -f qmp.sock vm.pid "$ROOT/logs/vm-serial.log"
[ -f userdata.img ] || truncate -s 2G userdata.img
rm -f metadata.qcow2
qemu-img create -q -f qcow2 -b "$IMG/encryptionkey.img" -F raw metadata.qcow2
ACCEL="-accel tcg,thread=multi -cpu max"
[ -e /dev/kvm ] && ACCEL="-accel kvm -cpu host"
# shellcheck disable=SC2086
qemu-system-x86_64 -name stacklinux-test -L "$STACKLINUX_SYS/usr/share/qemu" \
  $ACCEL -smp 2 -m 1536 \
  -kernel "$IMG/kernel-ranchu" -initrd "${RAMDISK:-$IMG/ramdisk-sl.img}" \
  -append "console=ttyS0 androidboot.console=ttyS0 androidboot.hardware=ranchu androidboot.selinux=permissive qemu=1 qemu.gles=0 androidboot.vbmeta.size=0 androidboot.vbmeta.hash_alg=sha256 androidboot.vbmeta.invalidate_on_error=yes clocksource=pit no_timer_check" \
  -drive if=none,id=system,file="$IMG/system.img",format=raw,readonly=on -device virtio-blk-pci,drive=system,addr=0x3 \
  -drive if=none,id=vendor,file="$IMG/vendor.img",format=raw,readonly=on -device virtio-blk-pci,drive=vendor,addr=0x4 \
  -drive if=none,id=userdata,file="$RUN/userdata.img",format=raw -device virtio-blk-pci,drive=userdata,addr=0x5 \
  -drive if=none,id=metadata,file="$RUN/metadata.qcow2",format=qcow2 -device virtio-blk-pci,drive=metadata,addr=0x6 \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:15556-:5555 -device virtio-net-pci,netdev=net0,addr=0x7 \
  -device virtio-vga -display none \
  -qmp unix:"$RUN/qmp.sock",server=on,wait=off \
  -serial file:"$ROOT/logs/vm-serial.log" -monitor none -pidfile "$RUN/vm.pid" -daemonize 2>/tmp/sl/qemu-stderr.log
echo "qemu exit=$?"
