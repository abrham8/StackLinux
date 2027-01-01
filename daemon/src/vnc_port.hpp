// VNC display numbers for QEMU instances.
//
// QEMU's -vnc host:d takes a display number d and listens on 127.0.0.1:5900+d.
// Farm start brings several instances up at the same moment, so a plain bind
// probe is not enough: two threads probe the same free port, both pick it, and
// the second QEMU cannot bind, which fails that instance (boot check 212 on
// 6417f2c: farm-1 and farm-2 both used 127.0.0.1:5901).
//
// A pick therefore reserves the display until its QEMU owns the port.
#pragma once

#include <arpa/inet.h>
#include <cstring>
#include <mutex>
#include <netinet/in.h>
#include <set>
#include <sys/socket.h>
#include <unistd.h>

namespace sl {

inline std::mutex& vnc_mu() {
  static std::mutex m;
  return m;
}

inline std::set<int>& vnc_reserved() {
  static std::set<int> s;
  return s;
}

inline void release_vnc_port(int port) {
  if (port <= 0) return;
  std::lock_guard<std::mutex> lk(vnc_mu());
  vnc_reserved().erase(port);
}

// Returns the display number (0..99) and writes its TCP port to out_port, or
// returns -1 when no display is free. The port comes back reserved: release it
// with release_vnc_port() once QEMU listens on it, or when the boot gives up.
inline int pick_free_vnc_display(int avoid_a, int avoid_b, int* out_port) {
  std::lock_guard<std::mutex> lk(vnc_mu());
  auto& taken = vnc_reserved();
  for (int d = 0; d < 100; ++d) {
    int port = 5900 + d;
    if (port == avoid_a || port == avoid_b) continue;
    if (taken.count(port)) continue;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((uint16_t)port);
    bool ok = bind(fd, (struct sockaddr*)&sa, sizeof(sa)) == 0;
    close(fd);
    if (ok) {
      taken.insert(port);
      if (out_port) *out_port = port;
      return d;
    }
  }
  return -1;
}

}  // namespace sl
