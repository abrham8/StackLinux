#!/bin/bash
# Boot Android-x86 9 from a StackLinux system disk (ext4 with ramdisk.img + system.img).
# Usage: boot-ax86-sysdisk.sh <rundir> <host_adb_port> [sysdisk.img] [kernel] [initrd]
# Serial output goes to <rundir>/serial.log (use -serial file:...).
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/.toolchain/env.sh"
RUN="${1:-/tmp/sl/run-ax86}"
PORT="${2:-15557}"
SYSDISK="${3:-$ROOT/data/system/sysdisk.img}"
KERNEL="${4:-$ROOT/data/system/kernel}"
INITRD="${5:-$ROOT/data/system/initrd.img}"
MEM="${SL_MEM:-2048}"
CPUS="${SL_CPUS:-2}"
mkdir -p "$RUN"; cd "$RUN" || exit 1
[ -f data.img ] || { truncate -s 3G data.img; mkfs.ext4 -q -F -L data data.img; }
rm -f qmp.sock vm.pid serial.log qemu-stderr.log
ACCEL="-accel tcg,thread=multi -cpu max"
[ -e /dev/kvm ] && ACCEL="-accel kvm -cpu host"
GPU="-device vmware-svga"
[ -e /dev/dri/renderD128 ] && GPU="-device virtio-vga-gl"
# shellcheck disable=SC2086
qemu-system-x86_64 -name stacklinux-ax86 -L "$STACKLINUX_SYS/usr/share/qemu" \
  $ACCEL -smp "$CPUS" -m "$MEM" \
  -kernel "$KERNEL" -initrd "$INITRD" \
  -append "root=/dev/ram0 androidboot.hardware=android_x86_64 SRC= DATA=vda SETUPWIZARD=0 console=ttyS0 loglevel=6 qemu=1 GRALLOC=gbm HWC=drm androidboot.selinux=permissive ${SL_EXTRA_APPEND:-}" \
  -drive if=none,id=data,file="$RUN/data.img",format=raw,cache=unsafe -device virtio-blk-pci,drive=data,addr=0x3 \
  -drive if=none,id=sys,file="$SYSDISK",format=raw,readonly=on,cache=unsafe -device virtio-blk-pci,drive=sys,addr=0x4 \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:"$PORT"-10.0.2.15:5555 -device virtio-net-pci,netdev=net0,addr=0x5 \
  $GPU -display none \
  -device qemu-xhci,id=xhci -device usb-tablet,bus=xhci.0 -device usb-kbd,bus=xhci.0 \
  -qmp unix:"$RUN/qmp.sock",server=on,wait=off \
  -serial file:"$RUN/serial.log" -monitor none -pidfile "$RUN/vm.pid" -daemonize 2>"$RUN/qemu-stderr.log"
echo "qemu exit=$?"
