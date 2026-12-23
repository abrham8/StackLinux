#!/bin/bash
# Experimental boot of Android-x86 9.0-r2 (live, read-only system.sfs) under upstream QEMU.
# Usage: boot-androidx86.sh [iso_path] [run_dir] [host_adb_port]
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/.toolchain/env.sh"
ISO="${1:-$ROOT/data/downloads/android-x86_64-9.0-r2.iso}"
RUN="${2:-/tmp/sl/run-ax86}"
PORT="${3:-15557}"
ISODIR="$RUN/iso"
mkdir -p "$ISODIR" "$RUN"; cd "$RUN" || exit 1
[ -f "$ISODIR/kernel" ] || "$STACKLINUX_SYS/usr/lib/7zip/7z" x -y -o"$ISODIR" "$ISO" kernel initrd.img >/dev/null
[ -f data.img ] || { truncate -s 3G data.img; mkfs.ext4 -q -F -L data data.img; }
ACCEL="-accel tcg,thread=multi -cpu max"; CPU="max"
[ -e /dev/kvm ] && { ACCEL="-accel kvm -cpu host"; CPU="host"; }
rm -f qmp.sock vm.pid "$ROOT/logs/ax86-serial.log"
# shellcheck disable=SC2086
qemu-system-x86_64 -name stacklinux-ax86 -L "$STACKLINUX_SYS/usr/share/qemu" \
  $ACCEL -smp 2 -m 2048 \
  -kernel "$ISODIR/kernel" -initrd "$ISODIR/initrd.img" \
  -append "root=/dev/ram0 androidboot.hardware=android_x86_64 SRC= DATA=vda SETUPWIZARD=0 console=ttyS0 loglevel=6" \
  -drive file="$ISO",media=cdrom,readonly=on,index=2 \
  -drive if=none,id=data,file="$RUN/data.img",format=raw,cache=unsafe -device virtio-blk-pci,drive=data,addr=0x3 \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:"$PORT"-:5555 -device virtio-net-pci,netdev=net0,addr=0x4 \
  -device virtio-vga -display none \
  -device qemu-xhci,id=xhci -device usb-tablet,bus=xhci.0 -device usb-kbd,bus=xhci.0 \
  -qmp unix:"$RUN/qmp.sock",server=on,wait=off \
  -serial unix:"$RUN/serial.sock",server=on,wait=off -monitor none -pidfile "$RUN/vm.pid" -daemonize 2>"$RUN/qemu-stderr.log"
echo "qemu exit=$?"
