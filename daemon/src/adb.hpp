// StackLinux daemon - ADB wrapper and unix-socket serial console client.
#pragma once
#include "util.hpp"
#include <sys/socket.h>
#include <sys/un.h>

namespace sl {

inline std::string adb_bin() {
  const char* p = getenv("SL_ADB");
  if (p && *p) return p;
  const char* root = getenv("SL_ROOT");
  if (root && *root) return std::string(root) + "/.toolchain/android-platform-tools/platform-tools/adb";
  return "adb";
}

struct Adb {
  std::string serial;

  ProcResult run(const std::vector<std::string>& args, int timeout_ms, const std::string& input = "") const {
    std::vector<std::string> argv{adb_bin()};
    if (!serial.empty()) { argv.push_back("-s"); argv.push_back(serial); }
    argv.insert(argv.end(), args.begin(), args.end());
    return sl::run(argv, timeout_ms, input);
  }
  ProcResult shell(const std::string& cmd, int timeout_ms = 20000) const {
    return run({"shell", cmd}, timeout_ms);
  }
  // Binary-safe stdout (e.g. screencap). ok=false if the command failed.
  std::string exec_out(const std::string& cmd, int timeout_ms, bool* ok = nullptr) const {
    auto r = run({"exec-out", cmd}, timeout_ms);
    if (ok) *ok = (!r.timed_out && r.exit_code == 0);
    return r.out;
  }
  bool push(const std::string& local, const std::string& remote, int timeout_ms = 60000,
            std::string* error = nullptr) const {
    auto r = run({"push", local, remote}, timeout_ms);
    const bool ok = r.exit_code == 0 && !r.timed_out;
    if (!ok && error) {
      std::string detail = trim(r.out);
      std::string more = trim(r.err);
      if (!more.empty()) detail += (detail.empty() ? "" : " ") + more;
      if (r.timed_out) detail += (detail.empty() ? "" : " ") + std::string("timed out after ") +
                                  std::to_string(timeout_ms / 1000) + "s";
      if (detail.empty()) detail = "exit " + std::to_string(r.exit_code);
      *error = detail;
    }
    return ok;
  }
  bool pull(const std::string& remote, const std::string& local, int timeout_ms = 120000) const {
    auto r = run({"pull", remote, local}, timeout_ms);
    return r.exit_code == 0 && !r.timed_out;
  }
  bool connect(const std::string& s, int timeout_ms = 20000) const {
    auto r = sl::run({adb_bin(), "connect", s}, timeout_ms);
    return r.out.find("connected") != std::string::npos && r.out.find("cannot") == std::string::npos &&
           r.out.find("failed") == std::string::npos;
  }
  void disconnect(const std::string& s) const { sl::run({adb_bin(), "disconnect", s}, 8000); }
  // Drop and restart the host adb server: a wedged server reports a transport it
  // never brings back online.
  void kill_server() const { sl::run({adb_bin(), "kill-server"}, 15000); }
  void start_server() const { sl::run({adb_bin(), "start-server"}, 30000); }
  std::string state(int timeout_ms = 10000) const {
    auto r = run({"get-state"}, timeout_ms);
    return trim(r.out);
  }
};

// QEMU unix-socket serial console.
struct SerialConsole {
  std::string path;
  int fd = -1;
  ~SerialConsole() { close_fd(); }
  void close_fd() { if (fd >= 0) { ::close(fd); fd = -1; } }
  bool open_conn(int timeout_ms = 5000) {
    close_fd();
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    strncpy(a.sun_path, path.c_str(), sizeof(a.sun_path) - 1);
    int64_t end = now_ms() + timeout_ms;
    while (now_ms() < end) {
      if (connect(fd, (sockaddr*)&a, sizeof(a)) == 0) return true;
      usleep(200 * 1000);
    }
    close_fd();
    return false;
  }
  std::string drain(int ms) {
    std::string out;
    int64_t end = now_ms() + ms;
    char buf[65536];
    while (now_ms() < end) {
      struct pollfd pf{fd, POLLIN, 0};
      int pr = poll(&pf, 1, 50);
      if (pr <= 0) continue;
      ssize_t k = recv(fd, buf, sizeof(buf), 0);
      if (k <= 0) break;
      out.append(buf, (size_t)k);
    }
    return out;
  }
  // Wait until the pattern shows up in output (drains until match or timeout).
  bool wait_for(const std::string& pattern, int timeout_ms, std::string* collected = nullptr) {
    std::string acc;
    int64_t end = now_ms() + timeout_ms;
    char buf[65536];
    while (now_ms() < end) {
      if (acc.find(pattern) != std::string::npos) { if (collected) *collected = acc; return true; }
      struct pollfd pf{fd, POLLIN, 0};
      int pr = poll(&pf, 1, 200);
      if (pr <= 0) continue;
      ssize_t k = recv(fd, buf, sizeof(buf), 0);
      if (k <= 0) break;
      acc.append(buf, (size_t)k);
      if (acc.size() > 4 << 20) acc = acc.substr(acc.size() - (1 << 20));
    }
    if (collected) *collected = acc;
    return acc.find(pattern) != std::string::npos;
  }
  void send_line(const std::string& s) {
    std::string d = s + "\r";
    size_t off = 0;
    while (off < d.size()) {
      ssize_t k = send(fd, d.data() + off, d.size() - off, MSG_NOSIGNAL);
      if (k <= 0) break;
      off += (size_t)k;
    }
  }
};

}  // namespace sl
