// StackLinux daemon - ADB wrapper and unix-socket serial console client.
#pragma once
#include "util.hpp"
#include <arpa/inet.h>
#include <functional>
#include <netinet/in.h>
#include <sys/file.h>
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

// Daemon-side adb health check and recovery shared by the health timer and the
// app-install path. When a writable guest console is available, recovery first
// restarts adbd inside the guest. The host adb server, transport, and scrcpy
// forward restart stays as the fallback.
struct AdbRecovery {
  using LogFn = std::function<void(const std::string&)>;
  struct Report {
    bool ok = false;
    bool server_restarted = false;
    bool forward_restarted = false;
    bool console_attempted = false;
    bool console_ok = false;
    std::string path = "host";
  };

  static bool healthy(const Adb& adb, int state_timeout_ms = 5000, int shell_timeout_ms = 5000) {
    auto st = adb.run({"get-state"}, state_timeout_ms);
    if (st.timed_out || st.exit_code != 0 || trim(st.out) != "device") return false;
    auto sh = adb.run({"shell", "true"}, shell_timeout_ms);
    return !sh.timed_out && sh.exit_code == 0;
  }

  static bool tcp_probe(const std::string& host, int port, int timeout_ms = 1500) {
    if (port <= 0) return false;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host.c_str(), &sa.sin_addr) != 1) {
      ::close(fd);
      return false;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = ::connect(fd, (sockaddr*)&sa, sizeof(sa));
    bool ok = rc == 0;
    if (!ok && errno == EINPROGRESS) {
      pollfd p{fd, POLLOUT, 0};
      if (poll(&p, 1, timeout_ms) > 0) {
        int err = 0;
        socklen_t len = sizeof(err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0) ok = true;
      }
    }
    ::close(fd);
    return ok;
  }

  static std::string describe(const ProcResult& r) {
    std::string s = "exit=" + std::to_string(r.exit_code);
    if (r.timed_out) s += " timed out";
    std::string out = trim(r.out + (r.err.empty() ? "" : " " + r.err));
    for (char& c : out) if (c == '\n' || c == '\r') c = ' ';
    if (out.size() > 240) out = out.substr(0, 240);
    if (!out.empty()) s += " out='" + out + "'";
    return s;
  }

  // Console path first when a writable guest console is available. Host steps
  // run only when the console path is unavailable or did not restore the link:
  // 1. adb -s <serial> reconnect offline
  // 2. adb kill-server, adb start-server, adb connect <serial> (under lock)
  // 3. check the host adb port and restart the daemon-owned forward if present
  static Report recover(const Adb& adb, const std::string& serial, const std::string& lock_path,
                        const LogFn& log, const std::function<bool()>& repair_owned_forward = {},
                        int cmd_timeout_ms = 15000,
                        const std::function<bool()>& console_restart = {}) {
    Report rep;
    auto note = [&](const std::string& s) {
      if (log) log("adb-recover: " + s);
    };
    auto restart_forward = [&](bool present) {
      if (!present) {
        note("step 3: daemon owns no port forward to restart");
        return;
      }
      rep.forward_restarted = repair_owned_forward();
      note("step 3 daemon port forward: " + std::string(rep.forward_restarted ? "restarted" : "failed"));
    };
    note("starting recovery for " + serial);
    if (console_restart) {
      rep.console_attempted = true;
      note("console path: restart guest adbd through the serial console");
      rep.console_ok = console_restart();
      if (rep.console_ok) {
        note("console path: guest adbd restart done; waiting for host adb get-state=device");
        sl::run({adb_bin(), "connect", serial}, 20000);
        bool up = false;
        for (int i = 1; i <= 4; ++i) {
          if (healthy(adb, 5000, 5000)) { up = true; break; }
          note("console verify " + std::to_string(i) + "/4: adb link is not healthy yet");
          if (i < 4) usleep(1500 * 1000);
        }
        if (up) {
          rep.ok = true;
          rep.path = "console";
          restart_forward((bool)repair_owned_forward);
          note("recovery path=console result=healthy");
          return rep;
        }
        note("console path did not restore the link; falling back to host path");
      } else {
        note("console path failed; falling back to host path");
      }
    } else {
      note("console path unavailable; using host path");
    }
    // Step 1: ask adb to reconnect the offline transport.
    note("step 1: adb -s " + serial + " reconnect offline");
    auto r1 = adb.run({"reconnect", "offline"}, cmd_timeout_ms);
    note("step 1 result: " + describe(r1));
    // Step 2: restart the host adb server and re-add the serial.
    note("step 2: restart host adb server (kill-server, start-server, connect " + serial + ")");
    int fd = lock_path.empty() ? -1 : open(lock_path.c_str(), O_CREAT | O_RDWR, 0644);
    if (fd >= 0) flock(fd, LOCK_EX);
    auto kr = sl::run({adb_bin(), "kill-server"}, cmd_timeout_ms);
    note("step 2 kill-server: " + describe(kr));
    usleep(300 * 1000);
    auto sr = sl::run({adb_bin(), "start-server"}, 30000);
    note("step 2 start-server: " + describe(sr));
    auto cr = sl::run({adb_bin(), "connect", serial}, 20000);
    note("step 2 connect " + serial + ": " + describe(cr));
    if (fd >= 0) { flock(fd, LOCK_UN); ::close(fd); }
    rep.server_restarted = (!kr.timed_out && kr.exit_code == 0 && !sr.timed_out && sr.exit_code == 0);
    // Step 3: reopen/probe the host endpoint and repair the forward the daemon owns.
    int port = 0;
    auto colon = serial.find_last_of(':');
    if (colon != std::string::npos) port = atoi(serial.substr(colon + 1).c_str());
    bool tcp_ok = tcp_probe("127.0.0.1", port, 1500);
    note("step 3: host adb endpoint 127.0.0.1:" + std::to_string(port) + " " +
         (tcp_ok ? "reachable" : "not reachable") +
         " (QEMU hostfwd is not restarted; the guest VM stays running)");
    restart_forward((bool)repair_owned_forward);
    // Verify the restored link, with a short grace period for the new server.
    for (int i = 1; i <= 3; ++i) {
      if (healthy(adb, 5000, 5000)) {
        rep.ok = true;
        break;
      }
      note("verify " + std::to_string(i) + "/3: adb link is not healthy yet");
      if (i < 3) usleep(1500 * 1000);
    }
    rep.path = "host";
    note(rep.ok ? "done: adb link is healthy" : "done: adb link is still unhealthy");
    note(std::string("recovery path=host result=") + (rep.ok ? "healthy" : "unhealthy"));
    return rep;
  }
};

}  // namespace sl
