# Project StackLinux — Status

Last update: 2026-12-23 (session 1)

## Goal
Native Linux desktop Android gaming emulator and app player ("Project StackLinux"),
replicating the core of BlueStacks: Android x86_64 VM backend, ARM translation,
low-latency display, keymapping + overlay, and a launcher hub GUI.

## Host audit (2026-12-23)

| Item | Result |
|---|---|
| OS / kernel | Ubuntu 24.04.5 userland, kernel `4.19.0-gvisor` (gVisor sandbox) |
| CPU | 2 vCPU, VT-x visible in flags, **no `/dev/kvm`** |
| RAM | 4 GiB total, no swap |
| GPU | **no `/dev/dri`**, no render nodes, no DRI devices |
| Display | no `DISPLAY`, no `WAYLAND_DISPLAY`; no Xvfb/X11 libs preinstalled |
| Input | no `/dev/uinput` |
| Root | **no sudo / no apt install** (no_new_privs); user namespaces work (`unshare -Ur -m`) |
| Network | outbound HTTPS/HTTP works (archive.ubuntu.com, dl.google.com, github, crates) |
| Tools preinstalled | gcc/g++ 13, make, python3.12, pip, node, npm, git, dpkg-deb, debugfs, mkfs.ext4 |
| Tools missing | qemu, adb, cargo/rustc, cmake, Xvfb, Qt, SDL, ffmpeg, scrcpy, 7z |

Consequences for the design:
- No KVM: the VM backend runs QEMU **TCG** (software CPU emulation) here and switches to
  `-accel kvm -cpu host` automatically when `/dev/kvm` exists (bare metal).
- No GPU: display pipeline runs the **software path** here; the DRM/virgl zero-copy path
  is selected automatically when `/dev/dri/renderD128` exists.
- No root/apt: all third-party tools are fetched and extracted into `.toolchain/` by
  `scripts/bootstrap.sh` (userspace package fetch tool in `tools/bootstrap/fetch_debs.py`).
- No `/dev/uinput`: input uses direct Android injection (scrcpy control protocol / QMP
  input events); uinput device creation is used only when the node is writable.

## Phase progress

- [x] Phase 0: host audit, toolchain bootstrap (QEMU 8.2.2, adb 37.0.3, Xvfb, Qt6, ffmpeg) — see `logs/bootstrap-debs.log`
- [ ] Phase 1: backend daemon + Android x86_64 boot + ARM translation + ADB  (in progress)
- [ ] Phase 2: display pipeline + per-app windows
- [ ] Phase 3: input layer + keymaps + overlay
- [ ] Phase 4: launcher hub GUI
- [ ] Phase 5: benchmarks, fixes, packaging

## Current investigation notes (Phase 1)

- AOSP emulator image `x86_64-30_r10.zip` (Android 11, API 30, userdebug) was downloaded
  and boots the ranchu kernel under upstream QEMU + TCG (virtio-gpu, virtio-blk devices
  and modules all come up).
- First-stage init needs an fstab in the ramdisk; the image's vendor ramdisk archive
  contains `/first_stage_ramdisk/fstab.ranchu`. With only the generic ramdisk archive,
  init reaches "partition(s) not found" (no block devices). With both archives, init
  reboots right after fstab parsing — root cause still being investigated.
- Fallback paths being tried in parallel: Android-x86 9.0-r2 ISO live boot, and the
  official Android emulator binary (QEMU fork) in software (TCG) mode.
