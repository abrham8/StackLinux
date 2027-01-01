#pragma once

#include <string>

namespace sl {

// The CPU QEMU gives the guest.
//
// Under KVM the guest gets the real host CPU, on Intel and on AMD.
// A named Intel model with ",vendor=GenuineIntel" on an AMD host was the
// suspected cause of a boot that stalls early with QEMU at half a core, and on
// 2027-01-01 it was proven to break the boot outright: an AMD host got
// "Skylake-Client,vendor=GenuineIntel", the guest kernel then took Intel-only
// paths, and every 32-bit process died with Fatal signal 7 (SIGBUS) in a loop
// (boot checks 209 and 210). The same image on an Intel host with "host"
// booted in about 30 s (boot check 208).
//
// Under TCG the guest gets the named model, because Houdini (the ARM
// translator) refuses to start unless the guest reports GenuineIntel.
inline std::string select_guest_cpu(bool kvm, const std::string& cpu_model) {
  if (!kvm) return cpu_model;
  return "host";
}

}  // namespace sl
