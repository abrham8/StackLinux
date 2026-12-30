#!/usr/bin/env bash
# Compile and run the renderer choice tests.
#
# These tests are pure: they feed the daemon a fake QEMU -device help list and
# check which renderer and which -display it picks. A virtio-vga-gl guest needs
# an EGL display to reach the host GPU, and that display takes QEMU's only
# display slot, so VNC must turn off for that instance. Nothing here starts
# QEMU, so it runs on a runner without a GPU.
set -eu
cd "$(dirname "$0")/.."

cxx="${CXX:-g++}"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT

"$cxx" -std=c++17 -O1 -o "$out/renderer_test" daemon/test/renderer_test.cpp
"$out/renderer_test"

# The guest size read decides where touch injection lands and whether a resized
# guest is recognised, so check its parser too.
"$cxx" -std=c++17 -O1 -o "$out/wm_size_test" daemon/test/wm_size_test.cpp
"$out/wm_size_test"

# The guest CPU decides whether Houdini starts and whether a stalled boot can
# recover on its retry, so check its choices too.
"$cxx" -std=c++17 -O1 -o "$out/guest_cpu_test" daemon/test/guest_cpu_test.cpp
"$out/guest_cpu_test"

# Each instance gets its own stable MAC address, so apps and the guest network
# see two instances as two devices.
"$cxx" -std=c++17 -O1 -o "$out/instance_mac_test" daemon/test/instance_mac_test.cpp
"$out/instance_mac_test"
echo "QEMU display tests passed"
