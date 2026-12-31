// StackLinux daemon - input injection channel.
//
// Primary path: scrcpy-server control protocol over a persistent ADB
// connection (single TCP stream, binary control messages, ~sub-ms per event,
// supports multitouch, keycodes, text and scroll).
// Fallback path: `adb shell input ...` when the scrcpy server cannot start.
#pragma once
#include "adb.hpp"
#include "keymap.hpp"
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/un.h>

namespace sl {

inline pid_t spawn_bg(const std::vector<std::string>& argv, const std::string& log_path,
                      const std::map<std::string, std::string>& env = {}) {
  rotate_log_file(log_path);
  pid_t pid = fork();
  if (pid != 0) return pid;
  setsid();
  int fd = open(log_path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); }
  int nul = open("/dev/null", O_RDONLY);
  if (nul >= 0) dup2(nul, 0);
  for (auto& kv : env) setenv(kv.first.c_str(), kv.second.c_str(), 1);
  std::vector<char*> cargv;
  for (auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
  cargv.push_back(nullptr);
  execvp(cargv[0], cargv.data());
  _exit(127);
}

inline int android_keycode(const std::string& name) {
  static const std::map<std::string, int> m = {
      {"Home", 3}, {"Back", 4}, {"Call", 5}, {"Endcall", 6}, {"Up", 19}, {"Down", 20}, {"Left", 21},
      {"Right", 22}, {"DpadUp", 19}, {"DpadDown", 20}, {"DpadLeft", 21}, {"DpadRight", 22},
      {"DpadCenter", 23}, {"VolumeUp", 24}, {"VolumeDown", 25}, {"Power", 26}, {"Camera", 27},
      {"Tab", 61}, {"Space", 62}, {"Enter", 66}, {"Del", 67}, {"Menu", 82}, {"MediaPlayPause", 85},
      {"PageUp", 92}, {"PageDown", 93}, {"Escape", 111}, {"ForwardDel", 112}, {"MoveHome", 122},
      {"MoveEnd", 123}, {"F1", 131}, {"F2", 132}, {"F3", 133}, {"F4", 134}, {"F5", 135}, {"F6", 136},
      {"F7", 137}, {"F8", 138}, {"F9", 139}, {"F10", 140}, {"F11", 141}, {"F12", 142},
      {"AppSwitch", 187}, {"ShiftLeft", 59}, {"CtrlLeft", 113}, {"AltLeft", 57},
  };
  auto it = m.find(name);
  if (it != m.end()) return it->second;
  if (name.size() == 1) {
    char c = (char)toupper((unsigned char)name[0]);
    if (c >= 'A' && c <= 'Z') return 29 + (c - 'A');
    if (c >= '0' && c <= '9') return 7 + (c - '0');
  }
  return -1;
}

class InputChannel {
 public:
  std::string mode = "none";  // scrcpy | adb | none
  Adb adb;
  int w = 1024, h = 768;
  std::string last_error;

  ~InputChannel() { close_sock(); }
  bool ready() const { return mode != "none"; }

  void init(const Adb& a, const std::string& scrcpy_jar, int local_port, int width, int height, const std::string& log_path) {
    std::lock_guard<std::mutex> lk(mu_);
    adb = a; w = width; h = height; port_ = local_port;
    close_sock();
    mode = "none";
    {
      std::lock_guard<std::mutex> rlk(read_mu_);
      prebuf_.clear();
    }
    const std::string jar_path = "/data/local/tmp/scrcpy-server.jar";
    auto note = [&](const std::string& s) {
      if (!log_path.empty()) append_file(log_path, "[input] " + s + "\n");
    };
    if (exists(scrcpy_jar)) {
      // A software-emulated guest can drop the adb link while it finishes
      // booting ("device offline"), so make the link healthy again first.
      note("init: waiting for the adb link");
      std::string online_error;
      if (!ensure_online(90000, &online_error, log_path)) {
        last_error = "scrcpy input needs the device online (" + online_error + ")";
        mode = "adb";
        return;
      }
      note("init: adb link is online");
      // A software-emulated guest can be slow to take the push right after boot,
      // but a long timeout on a guest whose adb link is already unhealthy loads
      // the link for minutes and loses it for the rest of the run. Keep every
      // attempt short, so a dead link is detected in about a minute and the
      // display falls back to screencap instead of stalling the whole session.
      const int kPushTimeoutMs = 90000;
      const int64_t push_t0 = now_ms();
      std::string push_error;
      bool pushed = adb.push(scrcpy_jar, jar_path, kPushTimeoutMs, &push_error);
      if (!pushed) {
        sl::run({adb_bin(), "-s", adb.serial, "shell", "mkdir -p /data/local/tmp"}, 20000);
        pushed = adb.push(scrcpy_jar, jar_path, kPushTimeoutMs, &push_error);
      }
      if (!pushed) {
        // Some guests refuse a direct write into /data/local/tmp. Stage the jar on
        // the shared storage and copy it in from there.
        std::string stage_error;
        if (adb.push(scrcpy_jar, "/sdcard/scrcpy-server.jar", kPushTimeoutMs, &stage_error)) {
          adb.shell("cp /sdcard/scrcpy-server.jar /data/local/tmp/scrcpy-server.jar || "
                    "su 0 cp /sdcard/scrcpy-server.jar /data/local/tmp/scrcpy-server.jar");
          auto probe = [&]() {
            auto r = adb.shell("ls -l " + jar_path + " 2>&1");
            return r.out.find("No such file") == std::string::npos &&
                   r.out.find("scrcpy-server.jar") != std::string::npos;
          };
          if (!probe()) adb.shell("chmod 644 " + jar_path);
          pushed = probe();
          if (!pushed) push_error += " | staged on /sdcard but the copy failed";
        } else {
          push_error += " | sdcard push: " + stage_error;
        }
      }
      if (!pushed) push_error += " | " + trim(adb.shell("ls -ld /data/local/tmp; id").out);
      if (pushed) {
        note("init: jar pushed in " + std::to_string((now_ms() - push_t0) / 1000) + "s");
        // Video tuning is opt-in. The server keeps its own defaults (8 Mbps,
        // no frame cap) unless the host sets one of these two variables.
        std::string scrcpy_extra;
        if (const char* br = getenv("SL_SCRCPY_BIT_RATE"); br && *br)
          scrcpy_extra += " video_bit_rate=" + std::string(br);
        if (const char* mf = getenv("SL_SCRCPY_MAX_FPS"); mf && *mf)
          scrcpy_extra += " max_fps=" + std::string(mf);
        note("server args: control=true tunnel_forward=true" + scrcpy_extra);
        const std::string cmd =
            "CLASSPATH=/data/local/tmp/scrcpy-server.jar app_process / com.genymobile.scrcpy.Server 1.25 "
            "log_level=info control=true tunnel_forward=true" + scrcpy_extra;
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_port = htons((uint16_t)port_);
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        // The server start can lose the adb shell on a slow guest ("error:
        // closed"), so forward and start it again a few times before falling
        // back to the adb input path.
        for (int attempt = 1; attempt <= 3; ++attempt) {
          const int64_t fw_t0 = now_ms();
          auto fw = sl::run({adb_bin(), "-s", adb.serial, "forward", "tcp:" + std::to_string(port_),
                             "localabstract:scrcpy"}, 20000);
          note("attempt " + std::to_string(attempt) + ": forward exit " + std::to_string(fw.exit_code) +
               " '" + trim(fw.out + " " + fw.err) + "' in " + std::to_string((now_ms() - fw_t0) / 1000) + "s");
          spawn_bg({adb_bin(), "-s", adb.serial, "shell", cmd}, log_path);
          int64_t end = now_ms() + 30000;
          while (now_ms() < end) {
            // scrcpy with control enabled uses two connections: the first is the
            // video socket (starts with one dummy byte), the second is control.
            int sv = socket(AF_INET, SOCK_STREAM, 0);
            if (connect(sv, (sockaddr*)&sa, sizeof(sa)) != 0) {
              ::close(sv);
              usleep(300 * 1000);
              continue;
            }
            int one = 1;
            setsockopt(sv, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            struct timeval tv{0, 400000};
            setsockopt(sv, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            char buf[256];
            ssize_t k = recv(sv, buf, sizeof(buf), 0);
            if (k <= 0) {
              ::close(sv);
              usleep(300 * 1000);
              continue;
            }
            int sc = socket(AF_INET, SOCK_STREAM, 0);
            if (connect(sc, (sockaddr*)&sa, sizeof(sa)) != 0) {
              ::close(sc);
              ::close(sv);
              usleep(300 * 1000);
              continue;
            }
            setsockopt(sc, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            tv = {0, 500000};
            setsockopt(sc, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            tv = {2, 0};
            setsockopt(sv, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            {
              std::lock_guard<std::mutex> rlk(read_mu_);
              prebuf_.assign(buf, (size_t)k);
            }
            video_sock_ = sv;
            sock_ = sc;
            mode = "scrcpy";
            last_error.clear();
            note("attempt " + std::to_string(attempt) + ": control socket open after " +
                 std::to_string((now_ms() - fw_t0) / 1000) + "s");
            return;
          }
          note("attempt " + std::to_string(attempt) + ": no control socket after 30s, adb state '" +
               adb.state() + "'");
          if (attempt < 3) {
            note("attempt " + std::to_string(attempt) + ": reconnecting the adb link before the next try");
            ensure_online(45000, nullptr, log_path);
          }
        }
        last_error = "scrcpy server did not open its control socket";
      } else {
        last_error = "could not push scrcpy-server.jar (" + push_error + ")";
      }
    } else {
      last_error = "scrcpy-server.jar missing";
    }
    mode = "adb";
  }

  // Send one action. Returns the host-side injection time in microseconds.
  double send(const Action& a) {
    std::lock_guard<std::mutex> lk(mu_);
    double t0 = now_us();
    if (mode == "scrcpy" && sock_ >= 0) {
      if (!send_scrcpy(a)) {
        close_sock();
        mode = "adb";  // server died; degrade gracefully
      }
    }
    if (mode == "adb") send_adb(a);
    return now_us() - t0;
  }

  // Read bytes from the scrcpy video stream on the same persistent connection.
  // The input channel only writes control messages; the server sends video
  // frames on the reverse direction. Returns >0 bytes, 0 on EOF, -1 on timeout.
  ssize_t read_video(char* buf, size_t n) {
    {
      std::lock_guard<std::mutex> lk(read_mu_);
      if (!prebuf_.empty()) {
        size_t k = std::min(n, prebuf_.size());
        memcpy(buf, prebuf_.data(), k);
        prebuf_.erase(0, k);
        return (ssize_t)k;
      }
    }
    if (video_sock_ < 0) return 0;
    return recv(video_sock_, buf, n, 0);
  }

  // Direct touch helpers (used by API "tap" and by tests).
  void touch(int action, int pointer, int px, int py, int pressure = 0xFFFF) {
    std::lock_guard<std::mutex> lk(mu_);
    if (mode == "scrcpy" && sock_ >= 0) sc_touch(action, pointer, px, py, pressure);
    else if (mode == "adb" && action == 0) {
      adb.shell("input tap " + std::to_string(px) + " " + std::to_string(py), 15000);
    }
  }

 private:
  // Wait until "adb get-state" reports "device", reconnecting the tcp link when
  // the guest went offline. A tcg boot often leaves the link in that state.
  bool ensure_online(int timeout_ms, std::string* error, const std::string& log_path = "") {
    const int64_t end = now_ms() + timeout_ms;
    int tries = 0;
    auto note = [&](const std::string& s) {
      if (!log_path.empty()) append_file(log_path, "[input] " + s + "\n");
    };
    while (true) {
      const std::string st = adb.state();
      if (st == "device") {
        if (tries > 0) note("adb online after " + std::to_string(tries) + " tries");
        return true;
      }
      if (now_ms() >= end) {
        note("adb still not online: state '" + st + "' after " + std::to_string(tries) + " tries");
        if (error) *error = "device state is '" + (st.empty() ? std::string("unknown") : st) + "'";
        return false;
      }
      ++tries;
      if (tries == 1 || tries % 3 == 0) {
        bool ok = false;
        if (!adb.serial.empty()) {
          adb.disconnect(adb.serial);
          ok = adb.connect(adb.serial);
        }
        note("try " + std::to_string(tries) + ": state '" + st + "', reconnect " + (ok ? "ok" : "failed"));
      }
      usleep(2000 * 1000);
    }
  }

  std::mutex mu_;
  std::mutex read_mu_;
  std::string prebuf_;
  int sock_ = -1;         // control connection
  int video_sock_ = -1;   // video connection
  int port_ = 27183;
  std::map<std::string, int> pointer_ids_ = {{"0", 0}, {"aim", 1}, {"cast", 2}, {"dpad", 3}, {"Mouse1", 4}};

  void close_sock() {
    if (sock_ >= 0) { ::close(sock_); sock_ = -1; }
    if (video_sock_ >= 0) { ::close(video_sock_); video_sock_ = -1; }
  }
  int pointer_for(const std::string& cursor) {
    auto it = pointer_ids_.find(cursor);
    return it == pointer_ids_.end() ? 0 : it->second;
  }
  // scrcpy control messages use network byte order (big-endian).
  static void put_u16(std::string& s, uint16_t v) { s.push_back(char(v >> 8)); s.push_back(char(v & 0xFF)); }
  static void put_u32(std::string& s, uint32_t v) { put_u16(s, (v >> 16) & 0xFFFF); put_u16(s, v & 0xFFFF); }
  static void put_u64(std::string& s, uint64_t v) { put_u32(s, (v >> 32) & 0xFFFFFFFFu); put_u32(s, v & 0xFFFFFFFFu); }
  static void put_f32(std::string& s, float f) { uint32_t v; memcpy(&v, &f, 4); put_u32(s, v); }

  bool write_all(const std::string& d) {
    size_t off = 0;
    while (off < d.size()) {
      ssize_t k = ::send(sock_, d.data() + off, d.size() - off, MSG_NOSIGNAL);
      if (k <= 0) return false;
      off += (size_t)k;
    }
    return true;
  }
  bool sc_touch(int action, int pointer, int px, int py, int pressure) {
    std::string m;
    m.push_back(char(2));       // TYPE_INJECT_TOUCH_EVENT
    m.push_back(char(action));  // 0 down, 1 up, 2 move
    // -2 tells scrcpy to inject a generic finger (touchscreen) event.
    // Other values are treated as mouse events, which need a mouse button.
    put_u64(m, (uint64_t)(int64_t)-2);
    put_u32(m, (uint32_t)px);
    put_u32(m, (uint32_t)py);
    put_u16(m, (uint16_t)w);
    put_u16(m, (uint16_t)h);
    put_u16(m, (uint16_t)(action == 1 ? 0 : pressure));
    put_u32(m, 0);  // buttons (scrcpy 1.25 touch message is 28 bytes, no actionButton)
    return write_all(m);
  }
  bool sc_keycode(int action, int keycode, int meta = 0) {
    std::string m;
    m.push_back(char(0));
    m.push_back(char(action));
    put_u32(m, (uint32_t)keycode);
    put_u32(m, 0);  // repeat
    put_u32(m, (uint32_t)meta);
    return write_all(m);
  }
  bool send_scrcpy(const Action& a) {
    auto px = [&](double nx) { return (int)(nx * (w - 1) + 0.5); };
    auto py = [&](double ny) { return (int)(ny * (h - 1) + 0.5); };
    if (a.kind == "tap") {
      int pid = pointer_for(a.cursor);
      int x = px(a.x), y = py(a.y);
      if (!sc_touch(0, pid, x, y, 0xFFFF)) return false;
      usleep((useconds_t)std::max(1, a.duration_ms) * 1000);
      return sc_touch(1, pid, x, y, 0);
    }
    if (a.kind == "swipe") {
      int pid = pointer_for(a.cursor);
      int x1 = px(a.x), y1 = py(a.y), x2 = px(a.x2), y2 = py(a.y2);
      if (!sc_touch(0, pid, x1, y1, 0xFFFF)) return false;
      int steps = 8;
      int dur = std::max(10, a.duration_ms);
      for (int i = 1; i <= steps; i++) {
        usleep((useconds_t)(dur * 1000 / (steps + 1)));
        int x = x1 + (x2 - x1) * i / steps, y = y1 + (y2 - y1) * i / steps;
        if (!sc_touch(2, pid, x, y, 0xFFFF)) return false;
      }
      usleep((useconds_t)(dur * 1000 / (steps + 1)));
      return sc_touch(1, pid, x2, y2, 0);
    }
    if (a.kind == "hold") return sc_touch(0, pointer_for(a.cursor), px(a.x), py(a.y), 0xFFFF);
    if (a.kind == "release") {
      int pid = pointer_for(a.cursor);
      if (!sc_touch(2, pid, px(a.x), py(a.y), 0xFFFF)) return false;
      return sc_touch(1, pid, px(a.x), py(a.y), 0);
    }
    if (a.kind == "key") {
      int kc = android_keycode(a.key);
      if (kc < 0) return true;
      if (!sc_keycode(0, kc)) return false;
      usleep(15000);
      return sc_keycode(1, kc);
    }
    if (a.kind == "text") {
      std::string m;
      m.push_back(char(1));
      put_u32(m, (uint32_t)a.text.size());
      m.append(a.text);
      return write_all(m);
    }
    return true;
  }
  void send_adb(const Action& a) {
    auto px = [&](double nx) { return (int)(nx * (w - 1) + 0.5); };
    auto py = [&](double ny) { return (int)(ny * (h - 1) + 0.5); };
    if (a.kind == "tap") adb.shell("input tap " + std::to_string(px(a.x)) + " " + std::to_string(py(a.y)), 15000);
    else if (a.kind == "swipe")
      adb.shell("input swipe " + std::to_string(px(a.x)) + " " + std::to_string(py(a.y)) + " " +
                    std::to_string(px(a.x2)) + " " + std::to_string(py(a.y2)) + " " +
                    std::to_string(std::max(10, a.duration_ms)),
                15000);
    else if (a.kind == "key" && android_keycode(a.key) >= 0)
      adb.shell("input keyevent " + std::to_string(android_keycode(a.key)), 15000);
    else if (a.kind == "text") adb.shell("input text " + a.text, 15000);
  }
};

}  // namespace sl
