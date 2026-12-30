#pragma once

#include <cstdio>
#include <string>

namespace sl {

// The MAC address of an instance's virtual network card.
// QEMU gives every virtio-net-pci card the same default address
// (52:54:00:12:34:56) unless one is set, so every StackLinux instance looked
// like the same device to Android and to apps that key on the MAC. Derive the
// address from the instance id instead: stable across restarts of the same
// instance, different between instances, and inside QEMU's own 52:54:00 prefix
// (a unicast, locally administered address).
inline std::string instance_mac(const std::string& id) {
  unsigned long long h = 1469598103934665603ULL;
  for (unsigned char c : id) {
    h ^= c;
    h *= 1099511628211ULL;
  }
  char buf[24];
  std::snprintf(buf, sizeof buf, "52:54:00:%02x:%02x:%02x",
                (unsigned)((h >> 24) & 0xff), (unsigned)((h >> 16) & 0xff),
                (unsigned)((h >> 8) & 0xff));
  return std::string(buf);
}

}  // namespace sl
