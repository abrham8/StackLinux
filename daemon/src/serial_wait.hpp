// Serial console wait and boot wedge detection.
// Split out of main.cpp so the two pieces that decide a silent guest is wedged
// can be tested without a whole boot.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <poll.h>
#include <string>
#include <sys/socket.h>

#include "adb.hpp"
#include "util.hpp"

namespace sl {

// Wait until a pattern shows up on the guest serial console. The bytes read are
// kept in `tail` and written to `log_path`. `wedged` is polled between reads: when
// it says the guest is wedged the wait gives up early and returns false.
inline bool serial_wait(SerialConsole& sc, const std::string& pat, int timeout_ms, std::atomic<bool>& run,
                        const std::function<void(size_t)>& progress = nullptr, std::string* tail = nullptr,
                        const std::string& log_path = "",
                        const std::function<bool()>& wedged = nullptr) {
  std::string acc;
  FILE* logf = log_path.empty() ? nullptr : fopen(log_path.c_str(), "ab");
  int64_t end = now_ms() + timeout_ms;
  int64_t next_note = now_ms() + 60000;
  char buf[65536];
  while (run && now_ms() < end) {
    if (acc.find(pat) != std::string::npos) break;
    // A guest that has stopped printing and stopped using CPU will not recover,
    // so leave the wait early and let the caller retry the boot.
    if (wedged && wedged()) {
      if (logf) fclose(logf);
      logf = nullptr;
      if (tail) *tail = acc.size() > 2000 ? acc.substr(acc.size() - 2000) : acc;
      return false;
    }
    struct pollfd pf{sc.fd, POLLIN, 0};
    int pr = poll(&pf, 1, 300);
    if (now_ms() >= next_note) {
      next_note = now_ms() + 60000;
      if (progress) progress(acc.size());
    }
    if (pr <= 0) continue;
    ssize_t k = recv(sc.fd, buf, sizeof(buf), 0);
    if (k <= 0) break;
    acc.append(buf, (size_t)k);
    if (logf) { fwrite(buf, 1, (size_t)k, logf); fflush(logf); }
    if (acc.size() > (4u << 20)) acc = acc.substr(acc.size() - (1u << 20));
  }
  if (logf) fclose(logf);
  if (tail) *tail = acc.size() > 2000 ? acc.substr(acc.size() - 2000) : acc;
  return acc.find(pat) != std::string::npos;
}

// A guest sometimes stops for no clear reason. Two forms are known: QEMU alive
// but idle (no CPU, no output), and QEMU busy (about half a vCPU) with the
// console silent after a few early kernel lines (runs 124 and 128). CPU use is
// no sign of life, so silence on the console is what counts: no new bytes in
// serial.log for quiet_ms (3 minutes by default) marks the boot wedged.
struct BootWedge {
  std::string log_path;
  int64_t quiet_ms = 180000;
  int64_t bytes = 0;
  int64_t since = 0;
  bool fired = false;  // the check saw the guest wedge at least once

  void start() {
    bytes = file_size(log_path);
    since = now_ms();
    fired = false;
  }
  // True once the log has not grown for quiet_ms. A live qemu is required, so a
  // qemu that exited is left to the process check.
  bool check(bool qemu_alive) {
    if (!qemu_alive) return false;
    int64_t b = file_size(log_path);
    if (b != bytes) {
      bytes = b;
      since = now_ms();
      return false;
    }
    if (now_ms() - since >= quiet_ms) {
      fired = true;
      return true;
    }
    return false;
  }
};

}  // namespace sl
