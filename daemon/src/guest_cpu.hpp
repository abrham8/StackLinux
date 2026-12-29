#pragma once

#include <string>

namespace sl {

// The CPU QEMU gives the guest.
// Houdini (the ARM translator) refuses to start unless the guest reports an
// Intel CPU, so on an AMD host under KVM the guest gets a named Intel model
// with the vendor string forced to GenuineIntel. That override makes the guest
// take Intel-only paths on an AMD host, which is one suspected cause of a boot
// that stalls early with QEMU at half a core. A retry after a stalled boot
// therefore goes back to the plain host CPU.
inline std::string select_guest_cpu(bool kvm, bool host_is_intel,
                                    const std::string& cpu_model,
                                    bool plain_host_cpu) {
  if (!kvm) return cpu_model;
  if (plain_host_cpu) return "host";
  if (host_is_intel) return "host";
  return cpu_model + ",vendor=GenuineIntel";
}

}  // namespace sl
