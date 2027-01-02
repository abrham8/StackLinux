// StackLinux daemon (stacklinuxd): Android x86_64 instance manager + HTTP JSON API.
#include <arpa/inet.h>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <fcntl.h>
#include <functional>
#include <limits>
#include <netinet/in.h>
#include <poll.h>
#include <set>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/sysinfo.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>

#include "adb.hpp"
#include "decoder_budget.hpp"
#include "frame_shm.hpp"
#include "http.hpp"
#include "input.hpp"
#include "json.hpp"
#include "keymap.hpp"
#include "png.hpp"
#include "renderer.hpp"
#include "wm_size.hpp"
#include "guest_cpu.hpp"
#include "vnc_port.hpp"
#include "instance_mac.hpp"
#include "serial_wait.hpp"
#include "util.hpp"

using namespace sl;
using json = nlohmann::json;

static std::string g_root;   // project root (SL_ROOT)
static std::string g_home;   // data home (SL_HOME)
static std::string g_sys;    // toolchain sys root (SL_SYS)
static int g_daemon_port = 19400;
static int64_t g_started_ms = wall_ms();
static constexpr int64_t kDefaultBootTimeoutMs = 1800000;

static int decoder_budget_max() {
  const char* value = getenv("SL_MAX_DECODERS");
  if (value && *value) {
    char* end = nullptr;
    long parsed = strtol(value, &end, 10);
    if (end != value && *end == '\0' && parsed > 0)
      return (int)std::min<long>(parsed, std::numeric_limits<int>::max());
  }
  long cpus = sysconf(_SC_NPROCESSORS_ONLN);
  return (int)std::max<long>(1, std::min<long>(8, cpus > 0 ? cpus / 2 : 1));
}

static sl::DecoderBudget g_decoder_budget(decoder_budget_max());

// A custom window size is "WxH" with both numbers in a sane range, so a typo
// cannot ask for a window bigger than any screen.
static bool parse_window_size(const std::string& value, int& width, int& height) {
  const size_t x = value.find('x');
  if (x == std::string::npos || x == 0 || x + 1 >= value.size()) return false;
  const std::string w = value.substr(0, x);
  const std::string h = value.substr(x + 1);
  if (w.size() > 4 || h.size() > 4) return false;
  for (char c : w) if (!std::isdigit(static_cast<unsigned char>(c))) return false;
  for (char c : h) if (!std::isdigit(static_cast<unsigned char>(c))) return false;
  width = std::stoi(w);
  height = std::stoi(h);
  return width >= 320 && width <= 7680 && height >= 240 && height <= 4320;
}

// A saved custom size wins over the preset. An empty result means no custom
// size is saved, or the saved one is not usable.
static std::string own_window_size_custom() {
  std::ifstream input(g_home + "/window-size.json");
  if (!input) return "";
  try {
    json value;
    input >> value;
    const std::string size = value.value("size", "");
    int width = 0;
    int height = 0;
    if (parse_window_size(size, width, height)) return size;
  } catch (...) {
  }
  return "";
}

static std::string own_window_size_preset() {
  if (!own_window_size_custom().empty()) return "custom";
  std::ifstream input(g_home + "/window-size.json");
  if (input) {
    try {
      json value;
      input >> value;
      const std::string preset = value.value("preset", "medium");
      if (preset == "small" || preset == "large") return preset;
    } catch (...) {
    }
  }
  return "medium";
}

static std::string own_window_size() {
  const std::string custom = own_window_size_custom();
  if (!custom.empty()) return custom;
  const std::string preset = own_window_size_preset();
  if (preset == "small") return "640x480";
  if (preset == "large") return "1280x800";
  return "900x700";
}

static int64_t boot_timeout_ms() {
  const char* value = getenv("SL_BOOT_TIMEOUT_MS");
  if (value) {
    long long parsed = atoll(value);
    if (parsed > 0) return parsed;
  }
  return kDefaultBootTimeoutMs;
}

// A boot window shorter than this is a diagnosis or test run (the boot timeout
// test uses 5 s), so it never spends its time on a second guest attempt.
static const int64_t kBootRetryMinTimeoutMs = 600000;

static std::string boot_timeout_error(int64_t timeout_ms, bool adb_connected = false) {
  std::string duration;
  if (timeout_ms % 60000 == 0) {
    duration = std::to_string(timeout_ms / 60000) + " min";
  } else {
    duration = std::to_string(timeout_ms / 1000 + (timeout_ms % 1000 != 0)) + " sec";
  }
  return "boot timed out after " + duration +
         (adb_connected ? ": Android did not finish booting" : ": adb never came up");
}

static bool start_own_window_viewer(const std::string& instance, const std::string& package,
                                   const std::string& title, int port, std::string& error) {
  // scripts/install.sh puts the viewer in bin/, while a source build and
  // package-beta.sh put it in build/. Look in both before giving up.
  std::string executable;
  for (const std::string& candidate : {g_root + "/bin/stacklinux-viewer",
                                       g_root + "/build/stacklinux-viewer"}) {
    if (access(candidate.c_str(), X_OK) == 0) {
      executable = candidate;
      break;
    }
  }
  if (executable.empty()) {
    error = "viewer executable not found (looked in bin/ and build/) build it with scripts/install.sh first";
    return false;
  }
  std::string port_text = std::to_string(port);
  const std::string window_size = own_window_size();
  std::vector<std::string> arguments = {
      executable, "--instance", instance, "--package", package, "--own-window",
      "--window-size", window_size, "--title", title, "--host", "127.0.0.1", "--port", port_text};
  std::vector<char*> argv;
  for (auto& argument : arguments) argv.push_back(argument.data());
  argv.push_back(nullptr);
  int status_pipe[2];
  if (pipe(status_pipe) != 0) {
    error = "could not create viewer process";
    return false;
  }
  if (fcntl(status_pipe[1], F_SETFD, FD_CLOEXEC) != 0) {
    close(status_pipe[0]);
    close(status_pipe[1]);
    error = "could not prepare viewer process";
    return false;
  }
  pid_t child = fork();
  if (child < 0) {
    close(status_pipe[0]);
    close(status_pipe[1]);
    error = "could not start viewer process";
    return false;
  }
  if (child == 0) {
    close(status_pipe[0]);
    pid_t viewer = fork();
    if (viewer < 0) {
      int failure = errno;
      const ssize_t written = write(status_pipe[1], &failure, sizeof(failure));
      (void)written;
      _exit(127);
    }
    if (viewer > 0) _exit(0);
    setsid();
    execv(executable.c_str(), argv.data());
    int failure = errno;
    const ssize_t written = write(status_pipe[1], &failure, sizeof(failure));
    (void)written;
    _exit(127);
  }

  close(status_pipe[1]);
  while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
  int failure = 0;
  ssize_t received;
  do {
    received = read(status_pipe[0], &failure, sizeof(failure));
  } while (received < 0 && errno == EINTR);
  close(status_pipe[0]);
  if (received == 0) return true;
  error = received == static_cast<ssize_t>(sizeof(failure))
              ? "could not execute viewer: " + std::string(strerror(failure))
              : "could not start viewer process";
  return false;
}

static std::mutex g_log_mu;
static void logmsg(const std::string& s) {
  std::lock_guard<std::mutex> lk(g_log_mu);
  std::string line = "[" + std::to_string(wall_ms() % 1000000) + "] " + s + "\n";
  append_file(g_home + "/daemon.log", line);
  fputs(line.c_str(), stderr);
  // daemon.out is a plain file when a run starts the daemon with nohup, so the
  // default buffering would lose the last lines when the job ends or the run
  // times out in the middle of a boot.
  fflush(stderr);
}
static std::string sh_quote(const std::string& s) {
  std::string o = "'";
  for (char c : s) { if (c == '\'') o += "'\\''"; else o += c; }
  return o + "'";
}

static bool executable_in_path(const std::string& name) {
  const char* path = getenv("PATH");
  if (!path || !*path) return false;
  for (const auto& dir : split(path, ':')) {
    std::string candidate = (dir.empty() ? "." : dir) + "/" + name;
    if (access(candidate.c_str(), X_OK) == 0) return true;
  }
  return false;
}

// Cheap checks first; the slow part (waydroid status) runs at most once per
// daemon because host_caps() is rebuilt on every /api/status request.
static std::string probe_android_backend() {
  bool desktop = (getenv("DISPLAY") && *getenv("DISPLAY")) ||
                 (getenv("WAYLAND_DISPLAY") && *getenv("WAYLAND_DISPLAY"));
  bool gpu = false;
  for (const auto& node : list_dir("/dev/dri"))
    if (starts_with(node, "renderD")) gpu = true;
  // A loaded binder_linux module is not enough: without a binder device node
  // Waydroid cannot start and an instance would hang at "starting".
  bool binder = exists("/dev/binder") || exists("/dev/vndbinder") ||
                exists("/dev/binderfs/binder");
  bool lxc = executable_in_path("lxc-start");
  if (!(desktop && gpu && binder && lxc && executable_in_path("waydroid"))) return "qemu";
  static std::once_flag once;
  static std::string cached = "qemu";
  std::call_once(once, [] {
    ProcResult r = run({"waydroid", "status"}, 4000);
    if (r.out.find("Session: RUNNING") != std::string::npos) cached = "waydroid";
  });
  return cached;
}

// ---------------------------------------------------------------- host caps
// /dev/kvm existing is not enough: the device may exist but not be openable.
static bool kvm_usable() {
  if (!exists("/dev/kvm")) return false;
  return access("/dev/kvm", R_OK | W_OK) == 0;
}

static json host_caps() {
  json j;
  j["kvm"] = kvm_usable();
  j["gpu_render_node"] = exists("/dev/dri/renderD128");
  j["uinput"] = exists("/dev/uinput");
  j["x11"] = getenv("DISPLAY") && *getenv("DISPLAY");
  j["wayland"] = getenv("WAYLAND_DISPLAY") && *getenv("WAYLAND_DISPLAY");
  j["cpus"] = (int)sysconf(_SC_NPROCESSORS_ONLN);
  struct sysinfo si{};
  if (sysinfo(&si) == 0) j["mem_total_mb"] = (int64_t)si.totalram * si.mem_unit / (1024 * 1024);
  j["sys"] = g_sys;
  j["android_backend"] = probe_android_backend();
  auto r = run({g_sys + "/usr/bin/qemu-system-x86_64", "--version"}, 5000);
  j["qemu"] = trim(split(r.out, '\n').empty() ? "" : split(r.out, '\n')[0]);
  return j;
}

// True only for a live process (a zombie or missing /proc entry counts as dead).
static bool proc_alive(pid_t pid) {
  if (pid <= 0) return false;
  std::string st = read_file("/proc/" + std::to_string((int)pid) + "/stat");
  if (st.empty()) return false;
  auto rp = st.rfind(')');
  if (rp == std::string::npos || rp + 2 >= st.size()) return false;
  char state = st[rp + 2];
  return state != 'Z' && state != 'X' && state != 'x';
}

// CPU time the process has used, in clock ticks. Two reads of the same value
// mean the process is alive but has done no work (a wedged guest).
static int64_t proc_cpu_ticks(pid_t pid) {
  if (pid <= 0) return -1;
  std::string st = read_file("/proc/" + std::to_string((int)pid) + "/stat");
  if (st.empty()) return -1;
  auto rp = st.rfind(')');
  if (rp == std::string::npos) return -1;
  std::string rest = st.substr(rp + 2);
  auto f = split(rest, ' ');
  // From field 3 (state): utime is field 14 and stime is field 15, so
  // they sit at index 11 and 12 of the fields after "state".
  if (f.size() < 13) return -1;
  int64_t ut = atoll(f[11].c_str());
  int64_t stt = atoll(f[12].c_str());
  return ut + stt;
}

static std::string proc_exe_basename(pid_t pid) {
  char path[4096];
  ssize_t length = readlink(("/proc/" + std::to_string((int)pid) + "/exe").c_str(),
                            path, sizeof(path) - 1);
  if (length <= 0) return "";
  path[length] = '\0';
  std::string exe(path);
  size_t slash = exe.find_last_of('/');
  return exe.substr(slash == std::string::npos ? 0 : slash + 1);
}

static bool process_mentions_instance_dir(pid_t pid, const std::string& run_dir) {
  return read_file("/proc/" + std::to_string((int)pid) + "/cmdline")
      .find(run_dir + "/") != std::string::npos;
}

static bool stop_stale_process(pid_t pid) {
  if (!proc_alive(pid) || kill(pid, SIGTERM) != 0) return false;
  for (int i = 0; i < 40 && proc_alive(pid); ++i) usleep(50000);
  if (proc_alive(pid)) {
    kill(pid, SIGKILL);
    for (int i = 0; i < 40 && proc_alive(pid); ++i) usleep(50000);
  }
  return true;
}

static int64_t proc_rss_kb(pid_t pid) {
  std::string s = read_file("/proc/" + std::to_string(pid) + "/status");
  auto p = s.find("VmRSS:");
  if (p == std::string::npos) return -1;
  return strtoll(s.c_str() + p + 6, nullptr, 10);
}

// ---------------------------------------------------------------- keymap json
static Action action_from_json(const json& j) {
  Action a;
  a.kind = j.value("kind", "tap");
  a.x = j.value("x", 0.5); a.y = j.value("y", 0.5);
  a.x2 = j.value("x2", a.x); a.y2 = j.value("y2", a.y);
  a.duration_ms = j.value("duration_ms", 30);
  a.key = j.value("key", "");
  a.text = j.value("text", "");
  a.cursor = j.value("cursor", "0");
  return a;
}
static json action_to_json(const Action& a) {
  return json{{"kind", a.kind}, {"x", a.x}, {"y", a.y}, {"x2", a.x2}, {"y2", a.y2},
              {"duration_ms", a.duration_ms}, {"key", a.key}, {"text", a.text}, {"cursor", a.cursor}};
}
static Binding binding_from_json(const json& j) {
  Binding b;
  b.key = j.value("key", "");
  b.mode = j.value("mode", "tap");
  b.x = j.value("x", 0.5); b.y = j.value("y", 0.5);
  b.radius = j.value("radius", 0.07);
  b.interval_ms = j.value("interval_ms", 60);
  b.duration_ms = j.value("duration_ms", 30);
  b.sensitivity = j.value("sensitivity", 0.0025);
  b.max_offset = j.value("max_offset", 0.35);
  if (j.contains("steps") && j["steps"].is_array())
    for (auto& s : j["steps"]) b.steps.push_back(action_from_json(s));
  return b;
}
static json binding_to_json(const Binding& b) {
  json j{{"key", b.key}, {"mode", b.mode}, {"x", b.x}, {"y", b.y}, {"radius", b.radius},
         {"interval_ms", b.interval_ms}, {"duration_ms", b.duration_ms}, {"sensitivity", b.sensitivity},
         {"max_offset", b.max_offset}};
  if (!b.steps.empty()) {
    json s = json::array();
    for (auto& a : b.steps) s.push_back(action_to_json(a));
    j["steps"] = s;
  }
  return j;
}
static Keymap keymap_from_json(const json& j) {
  Keymap km;
  km.name = j.value("name", "default");
  km.game = j.value("game", "");
  if (j.contains("bindings") && j["bindings"].is_array())
    for (auto& b : j["bindings"]) km.bindings.push_back(binding_from_json(b));
  return km;
}
static json keymap_to_json(const Keymap& km) {
  json j{{"name", km.name}, {"game", km.game}, {"bindings", json::array()}};
  for (auto& b : km.bindings) j["bindings"].push_back(binding_to_json(b));
  return j;
}

static void seed_default_keymaps() {
  std::string dir = g_home + "/keymaps";
  mkdirs(dir);
  if (!exists(dir + "/default.json")) {
    json j = {{"name", "default"}, {"game", "Desktop / general"},
              {"bindings",
               json::array({
                   {{"key", "Up"}, {"mode", "dpad"}, {"x", 0.18}, {"y", 0.60}, {"radius", 0.07}, {"interval_ms", 60}, {"duration_ms", 30}},
                   {{"key", "Down"}, {"mode", "dpad"}, {"x", 0.18}, {"y", 0.60}, {"radius", 0.07}, {"interval_ms", 60}, {"duration_ms", 30}},
                   {{"key", "Left"}, {"mode", "dpad"}, {"x", 0.18}, {"y", 0.60}, {"radius", 0.07}, {"interval_ms", 60}, {"duration_ms", 30}},
                   {{"key", "Right"}, {"mode", "dpad"}, {"x", 0.18}, {"y", 0.60}, {"radius", 0.07}, {"interval_ms", 60}, {"duration_ms", 30}},
                   {{"key", "Space"}, {"mode", "tap"}, {"x", 0.80}, {"y", 0.82}, {"duration_ms", 50}},
                   {{"key", "Enter"}, {"mode", "tap"}, {"x", 0.50}, {"y", 0.55}, {"duration_ms", 50}},
                   {{"key", "Backspace"}, {"mode", "repeat_tap"}, {"x", 0.70}, {"y", 0.90}, {"interval_ms", 80}, {"duration_ms", 30}},
                   {{"key", "Mouse1"}, {"mode", "tap"}, {"x", 0.50}, {"y", 0.50}, {"duration_ms", 30}},
                   {{"key", "Esc"}, {"mode", "macro"}, {"steps", json::array({{{"kind", "key"}, {"key", "Back"}}})}},
               })}};
    write_file(dir + "/default.json", j.dump(2));
  }
  if (!exists(dir + "/fps.json")) {
    json j = {{"name", "fps"}, {"game", "FPS shooter"},
              {"bindings",
               json::array({
                   {{"key", "Up"}, {"mode", "dpad"}, {"x", 0.14}, {"y", 0.62}, {"radius", 0.065}, {"interval_ms", 50}, {"duration_ms", 30}},
                   {{"key", "Down"}, {"mode", "dpad"}, {"x", 0.14}, {"y", 0.62}, {"radius", 0.065}, {"interval_ms", 50}, {"duration_ms", 30}},
                   {{"key", "Left"}, {"mode", "dpad"}, {"x", 0.14}, {"y", 0.62}, {"radius", 0.065}, {"interval_ms", 50}, {"duration_ms", 30}},
                   {{"key", "Right"}, {"mode", "dpad"}, {"x", 0.14}, {"y", 0.62}, {"radius", 0.065}, {"interval_ms", 50}, {"duration_ms", 30}},
                   {{"key", "Space"}, {"mode", "tap"}, {"x", 0.78}, {"y", 0.80}, {"duration_ms", 50}},
                   {{"key", "R"}, {"mode", "tap"}, {"x", 0.70}, {"y", 0.70}, {"duration_ms", 50}},
                   {{"key", "F"}, {"mode", "tap"}, {"x", 0.86}, {"y", 0.62}, {"duration_ms", 50}},
                   {{"key", "Q"}, {"mode", "aim"}, {"x", 0.5}, {"y", 0.5}, {"sensitivity", 0.0022}, {"interval_ms", 0}},
                   {{"key", "Mouse1"}, {"mode", "tap"}, {"x", 0.88}, {"y", 0.82}, {"duration_ms", 30}},
                   {{"key", "GpA"}, {"mode", "gamepad"}, {"x", 0.80}, {"y", 0.82}, {"duration_ms", 30}},
                   {{"key", "GpB"}, {"mode", "gamepad"}, {"x", 0.86}, {"y", 0.72}, {"duration_ms", 30}},
                   {{"key", "GpX"}, {"mode", "gamepad"}, {"x", 0.70}, {"y", 0.70}, {"duration_ms", 30}},
                   {{"key", "GpY"}, {"mode", "gamepad"}, {"x", 0.86}, {"y", 0.62}, {"duration_ms", 30}},
               })}};
    write_file(dir + "/fps.json", j.dump(2));
  }
  if (!exists(dir + "/moba.json")) {
    json j = {{"name", "moba"}, {"game", "MOBA"},
              {"bindings",
               json::array({
                   {{"key", "Up"}, {"mode", "dpad"}, {"x", 0.15}, {"y", 0.68}, {"radius", 0.075}, {"interval_ms", 50}, {"duration_ms", 30}},
                   {{"key", "Down"}, {"mode", "dpad"}, {"x", 0.15}, {"y", 0.68}, {"radius", 0.075}, {"interval_ms", 50}, {"duration_ms", 30}},
                   {{"key", "Left"}, {"mode", "dpad"}, {"x", 0.15}, {"y", 0.68}, {"radius", 0.075}, {"interval_ms", 50}, {"duration_ms", 30}},
                   {{"key", "Right"}, {"mode", "dpad"}, {"x", 0.15}, {"y", 0.68}, {"radius", 0.075}, {"interval_ms", 50}, {"duration_ms", 30}},
                   {{"key", "Q"}, {"mode", "cast"}, {"x", 0.80}, {"y", 0.80}, {"sensitivity", 0.0030}, {"max_offset", 0.30}},
                   {{"key", "E"}, {"mode", "cast"}, {"x", 0.88}, {"y", 0.76}, {"sensitivity", 0.0030}, {"max_offset", 0.30}},
                   {{"key", "R"}, {"mode", "cast"}, {"x", 0.80}, {"y", 0.70}, {"sensitivity", 0.0030}, {"max_offset", 0.30}},
                   {{"key", "W"}, {"mode", "tap"}, {"x", 0.90}, {"y", 0.66}, {"duration_ms", 50}},
                   {{"key", "Space"}, {"mode", "tap"}, {"x", 0.66}, {"y", 0.90}, {"duration_ms", 50}},
                   {{"key", "Mouse1"}, {"mode", "tap"}, {"x", 0.80}, {"y", 0.86}, {"duration_ms", 30}},
               })}};
    write_file(dir + "/moba.json", j.dump(2));
  }
  if (!exists(dir + "/macro_demo.json")) {
    json j = {{"name", "macro_demo"}, {"game", "Macro demo"},
              {"bindings",
               json::array({
                   {{"key", "F5"}, {"mode", "macro"},
                    {"steps", json::array({
                        {{"kind", "tap"}, {"x", 0.5}, {"y", 0.5}, {"duration_ms", 40}},
                        {{"kind", "wait"}, {"duration_ms", 200}},
                        {{"kind", "swipe"}, {"x", 0.3}, {"y", 0.8}, {"x2", 0.7}, {"y2", 0.2}, {"duration_ms", 250}},
                        {{"kind", "wait"}, {"duration_ms", 150}},
                        {{"kind", "key"}, {"key", "Home"}}
                    })}},
                   {{"key", "F6"}, {"mode", "repeat_tap"}, {"x", 0.84}, {"y", 0.86}, {"interval_ms", 100}, {"duration_ms", 30}},
               })}};
    write_file(dir + "/macro_demo.json", j.dump(2));
  }
}

// ---------------------------------------------------------------- Instance
struct Instance {
  // config (persisted)
  std::string id, name, backend = "qemu";
  int cpus = 2, mem_mb = 2048, width = 1024, height = 768, dpi = 160;
  std::string renderer = "auto";  // auto | software | virgl
  int adb_port = 15557;
  int scrcpy_port = 27183;
  std::string keymap = "default";
  bool autostart = false;
  json gps = json{{"lat", 0.0}, {"lon", 0.0}, {"alt", 0.0}, {"accuracy", 5.0}, {"enabled", false}, {"package", ""}};

  // runtime
  std::mutex mu;
  std::thread boot_thr, disp_thr, tick_thr, adb_thr;
  std::atomic<bool> running{false};
  std::atomic<bool> stopping{false};
  std::atomic<bool> display_on{false};
  std::atomic<long> disp_tid{0};  // thread id of the display thread, for the watchdog
  std::atomic<bool> adb_link_seen{false};
  int adb_recoveries = 0;
  int64_t adb_last_recovery_ms = 0;
  bool adb_last_recovery_ok = false;
  std::string adb_last_recovery_path;
  SerialConsole serial;
  std::atomic<bool> serial_ready{false};
  // Set when the guest console itself answers sys.boot_completed=1. A boot that
  // finished while adb stayed down is still a finished boot, and the console can
  // restart adbd (run 144: the guest reached boot_completed at 5 min and the
  // daemon called it a timeout because adb never answered).
  std::atomic<bool> probe_booted{false};
  std::atomic<int64_t> probe_booted_ms{0};
  std::mutex serial_mu;
  std::mutex adb_recover_mu;
  std::string state = "stopped";  // stopped|starting|booting|online|error
  std::string last_error;
  std::string boot_error;
  std::string renderer_used;
  bool software_fallback = false, renderer_fallback_attempted = false;
  bool accel_fallback_attempted = false;
  bool plain_host_cpu = false;  // a boot retry goes back to the plain host CPU
  bool boot_retry_attempted = false;
  pid_t qemu_pid = 0;
  int64_t start_ms = 0, boot_ms = 0, boot_deadline_ms = 0;
  bool boot_completed = false;
  std::string gpu_used, accel_used;
  int vnc_port = 0;  // loopback TCP port of the QEMU VNC server (software display source)
  std::string display_path = "none";  // stream | vnc | screencap | none
  std::string decode_mode = "none";   // software | vaapi | none
  std::string display_error;
  uint64_t display_restarts = 0;
  Adb adb;
  InputChannel input;
  KeymapEngine km;
  std::mutex km_mu;
  // frame buffer
  std::mutex frame_mu;
  std::vector<uint8_t> rgba;
  void* frame_shm = nullptr;
  size_t frame_shm_size = 0;
  int frame_shm_fd = -1;
  uint32_t frame_shm_slot = 0;
  std::string frame_shm_name;
  int fw = 0, fh = 0;
  uint64_t fseq = 0;
  std::vector<double> frame_ms;
  double fps = 0, avg_frame_ms = 0, p95_frame_ms = 0;
  int64_t last_frame_wall = 0;
  std::atomic<int> boot_progress{0};  // 0..100 for farm view
  mutable int64_t cpu_last_ticks = -1;
  mutable int64_t cpu_last_wall = 0;
  // input stats
  std::atomic<uint64_t> input_events{0};
  std::atomic<uint64_t> input_proc_ns{0};
  std::atomic<uint64_t> input_inject_ns{0};
  std::mutex input_mu;
  // recording
  pid_t rec_pid = 0;
  std::string rec_file;
  int64_t rec_started = 0;

  std::string run_dir() const { return g_home + "/instances/" + id; }
  std::string serial_name() const { return "127.0.0.1:" + std::to_string(adb_port); }

  json summary() {
    std::lock_guard<std::mutex> lk(mu);
    json j{{"id", id}, {"name", name}, {"state", state}, {"error", last_error},
           {"backend", backend},
           {"cpus", cpus}, {"mem_mb", mem_mb}, {"width", width}, {"height", height}, {"dpi", dpi},
           {"renderer", (renderer_used.empty() || state == "stopped") ? renderer : renderer_used},
           {"gpu", gpu_used}, {"accel", accel_used}, {"display_path", display_path},
           {"decode_mode", decode_mode}, {"display_error", display_error},
           {"display_restarts", display_restarts}, {"adb_port", adb_port},
           {"serial", serial_name()}, {"boot_completed", boot_completed}, {"boot_ms", boot_ms},
           {"boot_error", boot_error},
           {"adb_recoveries", adb_recoveries}, {"adb_last_recovery_ms", adb_last_recovery_ms},
           {"adb_last_recovery_ok", adb_last_recovery_ok}, {"adb_last_recovery_path", adb_last_recovery_path},
           {"start_ms", start_ms}, {"pid", (int64_t)qemu_pid}, {"keymap", keymap},
           {"input_mode", input.mode}, {"fps", fps}, {"avg_frame_ms", avg_frame_ms}, {"p95_frame_ms", p95_frame_ms},
           {"frame_seq", fseq}, {"input_events", (uint64_t)input_events},
           {"gps", gps}, {"recording", rec_pid > 0}, {"autostart", autostart}};
    // Farm fields: identity, progress, process load and last frame time.
    j["mac"] = sl::instance_mac(id);
    int progress = boot_progress.load();
    if (state == "online") progress = 100;
    else if (state == "stopped" || state == "offline") progress = 0;
    j["boot_progress"] = progress;
    const int64_t rss = (state == "stopped" || qemu_pid <= 0) ? -1 : proc_rss_kb(qemu_pid);
    j["rss_kb"] = rss;
    double cpu_pct = 0.0;
    const int64_t ticks = (qemu_pid > 0) ? proc_cpu_ticks(qemu_pid) : -1;
    if (ticks >= 0) {
      const int64_t now = wall_ms();
      if (cpu_last_ticks >= 0 && now > cpu_last_wall)
        cpu_pct = (double)(ticks - cpu_last_ticks) * 1000.0 / (double)(now - cpu_last_wall) /
                  (double)sysconf(_SC_CLK_TCK) * 100.0;
      cpu_last_ticks = ticks;
      cpu_last_wall = now;
    } else {
      cpu_last_ticks = -1;
      cpu_last_wall = 0;
    }
    j["cpu_pct"] = cpu_pct > 0.0 ? cpu_pct : 0.0;
    j["last_frame_ms"] = last_frame_wall;
    j["last_frame_age_ms"] = last_frame_wall > 0 ? wall_ms() - last_frame_wall : -1;
    return j;
  }
  json config_json() const {
    return json{{"id", id}, {"name", name}, {"backend", backend}, {"cpus", cpus}, {"mem_mb", mem_mb}, {"width", width},
                {"height", height}, {"dpi", dpi}, {"renderer", renderer}, {"adb_port", adb_port},
                {"scrcpy_port", scrcpy_port}, {"keymap", keymap}, {"autostart", autostart}, {"gps", gps}};
  }
  void load_keymap() {
    std::string p = g_home + "/keymaps/" + keymap + ".json";
    bool ok = false;
    std::string s = read_file(p, &ok);
    Keymap k;
    if (ok) {
      try { k = keymap_from_json(json::parse(s)); } catch (...) {}
    }
    if (k.name.empty()) k.name = keymap;
    std::lock_guard<std::mutex> lk(km_mu);
    km.set_screen(width, height);
    km.set_keymap(k);
  }
};

// A marker echo and the marker itself are the same bytes, so the first match can
// be the typed command (run 145 read BOOTCOMPLETED=$(g out of the echo). The
// guest prints the marker as its own line, so only a marker at the start of a
// line counts.
static size_t marker_line(const std::string& out, const std::string& marker) {
  if (marker.empty()) return std::string::npos;
  size_t at = 0;
  while (at <= out.size()) {
    if (at == 0 || out[at - 1] == '\n' || out[at - 1] == '\r') {
      if (out.compare(at, marker.size(), marker) == 0) return at;
    }
    const size_t nl = out.find('\n', at);
    if (nl == std::string::npos) break;
    at = nl + 1;
  }
  return std::string::npos;
}

// The guest kernel says so itself when the framework comes up, and that line
// needs no property read: run 145 attempt 2 booted at 306 s of guest uptime
// while every probe answer after 64 s was empty.
static bool console_says_booted(const std::string& text) {
  return text.find("processing action (sys.boot_completed=1)") != std::string::npos;
}

static bool console_restart_adbd(Instance* I, const std::function<void(const std::string&)>& log) {
  std::lock_guard<std::mutex> lk(I->serial_mu);
  if (!I->serial_ready.load() || I->serial.fd < 0) {
    log("adb-recover: console path unavailable: no writable guest console");
    return false;
  }
  // The guest serial console is a root shell (console:/ #). Use a marker that
  // is built by the shell, so the typed command echo cannot satisfy wait_for.
  static std::atomic<int> seq{0};
  const std::string base = "SLREC" + std::to_string(wall_ms()) + "_" +
                           std::to_string(++seq);
  const std::string begin = base + "BEGIN";
  const std::string end = base + "END";
  const std::string cmd =
      "stty -echo 2>/dev/null; M=" + base +
      "; echo ${M}BEGIN; setprop ctl.stop adbd; sleep 2; setprop ctl.start adbd; "
      "sleep 2; echo SVC=$(getprop init.svc.adbd); "
      "echo PS=$(ps -A 2>/dev/null | grep -c '[a]dbd'); echo ${M}END";
  log("adb-recover: console path: stop then start adbd via guest console");
  I->serial.drain(150);
  I->serial.send_line(cmd);
  std::string out;
  const bool got_end = I->serial.wait_for(end, 25000, &out);
  append_file(I->run_dir() + "/serial.log", out);
  std::string section = out;
  const size_t bp = marker_line(out, begin);
  if (bp != std::string::npos) section = out.substr(bp + begin.size());
  auto read_value = [&](const std::string& key) {
    const size_t p = section.find(key);
    if (p == std::string::npos) return std::string();
    const size_t s = p + key.size();
    const size_t e = section.find_first_of("\r\n", s);
    return trim(section.substr(s, e == std::string::npos ? std::string::npos : e - s));
  };
  const std::string svc = read_value("SVC=");
  const std::string ps = read_value("PS=");
  if (!got_end) log("adb-recover: console command timed out or guest console did not answer");
  log("adb-recover: console output: init.svc.adbd=" + (svc.empty() ? "<none>" : svc) +
      " ps_adbd=" + (ps.empty() ? "<none>" : ps));
  const bool ok = got_end && svc == "running" && !ps.empty() && ps != "0";
  if (!ok) log("adb-recover: console path: guest adbd did not restart");
  return ok;
}

// A guest that reaches the console prompt but never finishes booting leaves
// almost nothing to read: Android's own init writes to logd, not to the kernel
// log, so serial.log ends at the prompt. Ask the guest itself, through the root
// console shell, which init services are running and what logcat says, and keep
// the answer in boot-probe.log next to serial.log.
static void console_boot_probe(Instance* I, const std::string& when) {
  std::lock_guard<std::mutex> lk(I->serial_mu);
  if (!I->serial_ready.load() || I->serial.fd < 0) return;
  static std::atomic<int> seq{0};
  const std::string base = "SLPROBE" + std::to_string(wall_ms()) + "_" +
                           std::to_string(++seq);
  const std::string begin = base + "BEGIN";
  const std::string end = base + "END";
  // The command echo comes back on the console too, so every value is read
  // from the answer after BEGIN, never from the whole output.
  const std::string cmd =
      "stty -echo 2>/dev/null; echo " + begin + "; "
      "for s in zygote surfaceflinger bootanim adbd netd vold installd; do "
      "echo SVC_$s=$(getprop init.svc.$s); done; "
      "echo BOOTCOMPLETED=$(getprop sys.boot_completed); "
      "echo UPTIME=$(cut -d' ' -f1 /proc/uptime); "
      "echo PSSTART; ps -A 2>/dev/null | grep -E 'zygote|system_server|surfaceflinger|bootanim|adbd'; "
      "echo PSEND; "
      "echo CRASHSTART; logcat -b crash -d 2>&1 | tail -25; echo CRASHEND; "
      "echo LOGSTART; logcat -d -t 40 2>&1 | tail -40; echo LOGEND; "
      "echo " + end;
  logmsg("[" + I->id + "] boot probe (" + when + "): asking the guest console what its init has started");
  // The console echoes the typed command, and the echo is long enough to wrap
  // and jam the guest shell, so read what waits before the probe too: it can
  // hold the kernel's own boot-completed line.
  const std::string waiting = I->serial.drain(150);
  append_file(I->run_dir() + "/serial.log", waiting);
  I->serial.send_line(cmd);
  std::string out;
  const bool got_end = I->serial.wait_for(end, 60000, &out);
  append_file(I->run_dir() + "/serial.log", out);
  append_file(I->run_dir() + "/boot-probe.log", "\n==== probe " + when + " ====\n" + out + "\n");
  std::string section = out;
  const size_t bp = marker_line(out, begin);
  if (bp != std::string::npos) section = out.substr(bp + begin.size());
  auto value = [&](const std::string& key) {
    const size_t p = section.find(key);
    if (p == std::string::npos) return std::string();
    const size_t s = p + key.size();
    const size_t e = section.find_first_of("\r\n", s);
    return trim(section.substr(s, e == std::string::npos ? std::string::npos : e - s));
  };
  if (value("BOOTCOMPLETED=") == "1" || console_says_booted(out) || console_says_booted(waiting)) {
    I->probe_booted = true;
    I->probe_booted_ms = wall_ms();
  }
  std::string svc;
  for (const char* s : {"zygote", "surfaceflinger", "bootanim", "adbd"}) {
    const std::string v = value(std::string("SVC_") + s + "=");
    svc += std::string(s) + "=" + (v.empty() ? "<none>" : v) + " ";
  }
  if (!got_end) logmsg("[" + I->id + "] boot probe (" + when + "): the guest console did not answer in time");
  logmsg("[" + I->id + "] boot probe (" + when + "): " + trim(svc) +
         "boot_completed=" + (value("BOOTCOMPLETED=").empty() ? "<none>" : value("BOOTCOMPLETED=")) +
         " uptime=" + (value("UPTIME=").empty() ? "<none>" : value("UPTIME=")) +
         " (full answer in boot-probe.log)");
}

// One answer right after the console prompt shows the guest at about 2 s of
// uptime, when zygote has only just started and bootanim has not started yet,
// so it cannot say where a boot really stops (run 143). Sample again while the
// boot runs: the uptime and the boot_completed value of each answer show
// whether the guest still moves, and the crash buffer names a dying service.
static void console_boot_probe_series(Instance* I) {
  console_boot_probe(I, "at the console prompt");
  std::thread([I]() {
    int64_t at = 0;
    for (int step : {20, 40, 60, 120, 180}) {
      for (int waited = 0; waited < step; waited += 5) {
        if (!I->running || I->stopping) return;
        std::this_thread::sleep_for(std::chrono::seconds(5));
      }
      if (!I->running || I->stopping) return;
      at += step;
      console_boot_probe(I, "t+" + std::to_string(at) + "s");
      if (I->boot_completed || I->probe_booted) return;
    }
  }).detach();
}

// Shared daemon-side adb recovery. The health timer and the app-install path
// both call this, so they use one sequence, one lock, and one status counter.
static bool adb_recover_instance(Instance* I, const std::string& reason) {
  std::lock_guard<std::mutex> recover_lk(I->adb_recover_mu);
  const std::string lock = I->run_dir() + "/adb.lock";
  mkdirs(I->run_dir());
  auto log = [&](const std::string& s) {
    logmsg("[" + I->id + "] " + s);
    append_file(I->run_dir() + "/adb-recover.log", s + "\n");
  };
  if (!reason.empty()) log("adb-recover: trigger: " + reason);
  bool own_forward = false;
  {
    std::lock_guard<std::mutex> lk(I->mu);
    own_forward = I->boot_completed;
  }
  std::function<bool()> repair;
  if (own_forward) {
    repair = [&]() {
      auto fw = sl::run({adb_bin(), "-s", I->serial_name(), "forward",
                         "tcp:" + std::to_string(I->scrcpy_port), "localabstract:scrcpy"}, 20000);
      return fw.exit_code == 0 && !fw.timed_out;
    };
  }
  bool use_console = false;
  {
    std::lock_guard<std::mutex> lk(I->mu);
    // A guest that booted but never answered adb is exactly when the console
    // has to restart adbd, so the console's word counts as booted too.
    use_console = I->boot_completed || I->probe_booted.load();
  }
  std::function<bool()> console_restart;
  if (use_console && I->serial_ready.load()) {
    console_restart = [&]() { return console_restart_adbd(I, log); };
  }
  AdbRecovery::Report rep = AdbRecovery::recover(I->adb, I->serial_name(), lock, log, repair,
                                                 15000, console_restart);
  {
    std::lock_guard<std::mutex> lk(I->mu);
    ++I->adb_recoveries;
    I->adb_last_recovery_ms = wall_ms();
    I->adb_last_recovery_ok = rep.ok;
    I->adb_last_recovery_path = rep.path;
  }
  if (rep.ok) I->adb_link_seen = true;
  return rep.ok;
}

// Timer health loop: get-state then shell true every 10 s. Two failures in a
// row start recovery. It runs through booting and after boot_completed, but
// waits for the first successful adb connect so early boot does not look lost.
static void adb_health_flow(Instance* I) {
  int fails = 0;
  auto health_log = [&](const std::string& s) {
    logmsg("[" + I->id + "] " + s);
    append_file(I->run_dir() + "/adb-recover.log", s + "\n");
  };
  while (!I->stopping) {
    for (int i = 0; i < 20 && !I->stopping; ++i) usleep(500 * 1000);
    if (I->stopping) break;
    if (!I->running) { fails = 0; continue; }
    pid_t qpid = 0;
    {
      std::lock_guard<std::mutex> lk(I->mu);
      qpid = I->qemu_pid;
    }
    if (qpid <= 0 || !proc_alive(qpid)) { fails = 0; continue; }
    if (!I->adb_link_seen.load()) { fails = 0; continue; }
    if (AdbRecovery::healthy(I->adb, 5000, 5000)) {
      if (fails > 0) health_log("adb-recover: health check is healthy again");
      fails = 0;
      continue;
    }
    ++fails;
    health_log("adb-recover: health check failed (" + std::to_string(fails) + "/2)");
    if (fails < 2) continue;
    fails = 0;
    bool worked = adb_recover_instance(I, "timer health check failed twice");
    if (worked) {
      bool booted = false;
      {
        std::lock_guard<std::mutex> lk(I->mu);
        booted = I->boot_completed;
      }
      if (booted) {
        std::lock_guard<std::mutex> lk(I->input_mu);
        if (I->input.ready()) {
          I->input.init(I->adb, g_home + "/system/scrcpy-server.jar", I->scrcpy_port, I->width, I->height,
                        I->run_dir() + "/scrcpy.log");
          logmsg("[" + I->id + "] input channel: " + I->input.mode +
                 (I->input.last_error.empty() ? "" : " (" + I->input.last_error + ")"));
        }
      }
    }
  }
}

struct Recorder {
  Instance* inst;
  int64_t ts;
};

static std::string qemu_bin() { return g_sys + "/usr/bin/qemu-system-x86_64"; }

// The host CPU vendor, so a boot log says which machine ran the guest. It is
// written to the log at boot because an AMD runner and an Intel runner give
// the guest different CPUs.
static std::string host_vendor() {
  std::ifstream f("/proc/cpuinfo");
  std::string line;
  while (std::getline(f, line)) {
    if (line.rfind("vendor_id", 0) == 0) {
      const size_t p = line.find(':');
      if (p != std::string::npos) {
        std::string v = line.substr(p + 1);
        const size_t a = v.find_first_not_of(" \t");
        const size_t b = v.find_last_not_of(" \t\r\n");
        if (a != std::string::npos && b != std::string::npos) return v.substr(a, b - a + 1);
      }
      return "?";
    }
  }
  return "unknown";
}

static const std::string& qemu_device_help(int timeout_ms = 10000) {
  static std::once_flag once;
  static std::string output;
  std::call_once(once, [timeout_ms]() {
    auto result = run({qemu_bin(), "-device", "help"}, timeout_ms);
    if (!result.timed_out && result.exit_code == 0) output = result.out + "\n" + result.err;
  });
  return output;
}

static void display_flow(Instance* I);
static void tick_flow(Instance* I);

static void waydroid_flow(Instance* I) {
  auto setstate = [&](const std::string& state, const std::string& error = "") {
    std::lock_guard<std::mutex> lk(I->mu);
    I->state = state;
    if (!error.empty()) {
      I->last_error = error;
      if (state == "error") I->boot_error = error;
    }
  };
  I->boot_progress = 10;
  run({"waydroid", "container", "start"}, 30000);
  if (!I->running) return;
  run({"waydroid", "session", "start"}, 30000);
  if (!I->running) return;
  bool ready = false;
  int64_t end = now_ms() + 120000;
  while (I->running && now_ms() < end) {
    auto uptime = run({"waydroid", "uptime"}, 10000);
    if (!uptime.timed_out && uptime.exit_code == 0) { ready = true; break; }
    sleep(2);
  }
  if (!I->running) return;
  if (!ready) {
    setstate("error", "Waydroid did not become ready");
    I->running = false;
    return;
  }
  auto prop = run({"waydroid", "prop", "set", "persist.waydroid.multi_windows", "true"}, 15000);
  if (prop.exit_code != 0)
    logmsg("[" + I->id + "] could not set Waydroid multi-window property: " + trim(prop.err));
  {
    std::lock_guard<std::mutex> lk(I->mu);
    I->boot_completed = true;
    I->boot_ms = wall_ms() - I->start_ms;
    I->state = "online";
    I->boot_progress = 100;
  }
  while (I->running) {
    sleep(5);
    if (!I->running) break;
    auto uptime = run({"waydroid", "uptime"}, 10000);
    if (uptime.timed_out || uptime.exit_code != 0) {
      setstate("offline", "Waydroid session stopped unexpectedly");
      I->boot_completed = false;
      I->running = false;
    }
  }
}

// Every VNC display this daemon hands out stays reserved until its QEMU has
// the port (see vnc_port.hpp).

static void boot_flow(Instance* I) {
  auto setstate = [&](const std::string& s, const std::string& err = "") {
    std::lock_guard<std::mutex> lk(I->mu);
    I->state = s;
    if (s == "booting") I->boot_progress = 45;
    if (!err.empty()) {
      I->last_error = err;
      if (s == "error") I->boot_error = err;
    }
  };
  std::string rd = I->run_dir();
  mkdirs(rd);
  {
    std::lock_guard<std::mutex> lk(I->serial_mu);
    I->serial_ready = false;
    I->serial.close_fd();
    I->serial.path = rd + "/serial.sock";
  }
  SerialConsole& sc = I->serial;
  bool qemu_started = false;
  auto remaining_boot_ms = [&]() {
    return std::max<int64_t>(0, I->boot_deadline_ms - now_ms());
  };
  // A guest boot under TCG sometimes stops for no clear reason: runs 88 and 90
  // stopped in the kernel and at the initrd prompt, while runs 89 and 93 booted
  // with the same code and the same guest size. One clean retry turns that flake
  // into a slow boot instead of a failed one.
  auto retry_boot = [&](const char* reason) {
    if (I->boot_retry_attempted || !I->running) return false;
    const int64_t timeout_ms = boot_timeout_ms();
    if (timeout_ms < kBootRetryMinTimeoutMs) return false;
    I->boot_retry_attempted = true;
    // Drop the forced Intel vendor on the retry: a guest that stalls early with
    // QEMU at half a core may be stuck on an Intel-only path of an AMD host.
    I->plain_host_cpu = true;
    logmsg("[" + I->id + "] " + reason + "; restarting the guest once (boot retry)");
    pid_t pid = I->qemu_pid;
    if (pid <= 0) {
      std::string pid_file = read_file(rd + "/vm.pid");
      pid = (pid_t)atoi(pid_file.c_str());
    }
    if (proc_alive(pid)) {
      kill(pid, SIGKILL);
      for (int i = 0; i < 20 && proc_alive(pid); ++i) usleep(50000);
    }
    if (I->disp_thr.joinable()) I->disp_thr.join();
    if (I->tick_thr.joinable()) I->tick_thr.join();
    if (!I->adb.serial.empty()) I->adb.disconnect(I->adb.serial);
    {
      std::lock_guard<std::mutex> lk(I->mu);
      I->qemu_pid = 0;
      I->state = "starting";
      I->last_error.clear();
      I->boot_completed = false;
      I->boot_ms = 0;
    }
    I->probe_booted = false;
    I->probe_booted_ms = 0;
    {
      std::lock_guard<std::mutex> lk(I->frame_mu);
      I->rgba.clear();
      I->fw = I->fh = 0;
      I->fseq = 0;
    }
    const int64_t fresh = now_ms();
    I->boot_deadline_ms = timeout_ms > std::numeric_limits<int64_t>::max() - fresh
                              ? std::numeric_limits<int64_t>::max()
                              : fresh + timeout_ms;
    I->running = true;
    boot_flow(I);
    return true;
  };
  auto timeout_failure = [&](bool adb_connected = false) {
    if (retry_boot(adb_connected ? "Android did not finish booting in time"
                                 : "adb never came up in time"))
      return;
    setstate("error", boot_timeout_error(boot_timeout_ms(), adb_connected));
    pid_t pid = 0;
    if (qemu_started) {
      pid = I->qemu_pid;
      if (pid <= 0) {
        std::string pid_file = read_file(rd + "/vm.pid");
        pid = (pid_t)atoi(pid_file.c_str());
      }
    }
    if (proc_alive(pid)) kill(pid, SIGKILL);
    {
      std::lock_guard<std::mutex> lk(I->mu);
      if (I->qemu_pid == pid) I->qemu_pid = 0;
    }
    I->running = false;
  };
  if (remaining_boot_ms() == 0) {
    timeout_failure();
    return;
  }
  std::string data_img = rd + "/data.img";
  if (!exists(data_img)) {
    logmsg("[" + I->id + "] creating data.img (3G ext4)");
    run({"truncate", "-s", "3G", data_img},
        (int)std::min<int64_t>(60000, remaining_boot_ms()));
    if (remaining_boot_ms() == 0) { timeout_failure(); return; }
    auto mk = run({"mkfs.ext4", "-q", "-F", "-L", "data", data_img},
                  (int)std::min<int64_t>(120000, remaining_boot_ms()));
    if (remaining_boot_ms() == 0) { timeout_failure(); return; }
    if (mk.exit_code != 0) { setstate("error", "mkfs.ext4 failed: " + trim(mk.err)); I->running = false; return; }
  }
  for (auto f : {"qmp.sock", "serial.sock", "vm.pid", "vnc.port"}) unlink((rd + "/" + f).c_str());
  int vnc_port = 0;
  int vnc_display = sl::pick_free_vnc_display(I->adb_port, I->scrcpy_port, &vnc_port);
  // Hold the reservation only until QEMU listens on the port. A boot that
  // returns early must hand the display back, or farm starts starve.
  struct VncHold {
    int port;
    ~VncHold() { sl::release_vnc_port(port); }
  } vnc_hold{vnc_display >= 0 ? vnc_port : 0};
  {
    std::lock_guard<std::mutex> lk(I->mu);
    I->vnc_port = vnc_display >= 0 ? vnc_port : 0;
  }
  if (vnc_display >= 0) {
    write_file(rd + "/vnc.port", std::to_string(vnc_port) + "\n");
  } else {
    logmsg("[" + I->id + "] could not pick a free VNC port");
  }
  bool kvm = kvm_usable() && !I->accel_fallback_attempted;
  const char* accel_env = getenv("SL_ACCEL");
  if (accel_env && *accel_env) kvm = std::string(accel_env) == "kvm";
  bool render = exists("/dev/dri/renderD128");
  std::string accel = kvm ? "kvm" : "tcg";
  const std::string& device_help = qemu_device_help(
      (int)std::min<int64_t>(10000, remaining_boot_ms()));
  if (remaining_boot_ms() == 0) { timeout_failure(); return; }
  std::string renderer = I->software_fallback
                             ? "software"
                             : select_qemu_renderer(I->renderer, render, device_help);
  if (!I->software_fallback && I->renderer != "software" && I->renderer != "virtio" &&
      renderer == "software" && !qemu_has_virtio_vga_gl(device_help))
    logmsg("[" + I->id + "] QEMU device help lacks virtio-vga-gl; using software renderer");
  std::string gpu = "-device vmware-svga";
  std::string gpu_desc = "vmware-svga (software 2D)";
  if (renderer == "software") {
    // The guest's vmwgfx driver refuses this emulated adapter ("Hardware has no
    // pitchlock"), so Android falls back to a 16-bit VESA frame buffer while it
    // still draws 32-bit pixels. The VESA picture and every host readback of it
    // then come out striped. Plain std VGA gives the guest a 32-bit frame buffer
    // (bochs DRM, or a 24/32-bit VESA mode), so the screen is clean both in the
    // guest and in a host framebuffer read.
    gpu = "-device VGA";
    gpu_desc = "std VGA (software 2D, clean 32-bit frame buffer)";
  } else if (renderer == "virtio") {
    gpu = "-device virtio-vga";
    gpu_desc = "virtio-vga (software 2D)";
  } else if (renderer == "virgl") {
    gpu = "-device virtio-vga-gl";
    gpu_desc = "virtio-vga-gl (host GPU via /dev/dri/renderD128)";
  }
  {
    std::lock_guard<std::mutex> lk(I->mu);
    I->renderer_used = renderer;
    I->accel_used = accel;
    I->gpu_used = gpu_desc;
  }
  std::string kernel = g_home + "/system/kernel", initrd = g_home + "/system/initrd.img",
              sysdisk = g_home + "/system/sysdisk.img";
  // The software path boots on a 32-bit 1024x768 VESA mode (vga=789). The guest
  // resolution must match that mode: a guest that asks for another size starts a
  // DRM mode set for a mode the frame buffer does not have, and some boots then
  // hang after the boot logo. The KVM path keeps its 16-bit vga=788 and the size
  // the instance asked for.
  std::string guest_size = renderer == "software"
                               ? "1024x768"
                               : std::to_string(I->width) + "x" + std::to_string(I->height);
  // audit=0 turns kernel auditing off. The image runs SELinux permissive, so
  // every denial was logged to the serial console. Boot check 201 (2026-12-31)
  // showed the cost: thousands of avc lines pushed logd.auditd into
  // console_unlock for a full soft lockup, the audit backlog overflowed, and
  // audit_panic rebooted the guest in the middle of boot. The host then waited
  // for an adb link that never came back until the 15 minute budget ran out.
  std::string append = "root=/dev/ram0 androidboot.hardware=android_x86_64 SRC= DATA=vda SETUPWIZARD=0 "
                       "console=ttyS0 androidboot.console=ttyS0 loglevel=6 qemu=1 GRALLOC=gbm HWC=drm "
                       "androidboot.selinux=permissive audit=0 " +
                       std::string(renderer == "software" ? "vga=789 " : "vga=788 ") +
                       guest_size;
  // Extra guest kernel parameters for a diagnosis run: SL_EXTRA_APPEND="loglevel=8".
  // A console= in the extra parameters replaces the two built-in console settings.
  // Linux sends its output to every console it has, so adding a console= cannot
  // silence ttyS0: only removing it can. A run then gets a guest that is silent on
  // the serial port on purpose, which is how the boot wedge check is tested.
  if (const char* extra = getenv("SL_EXTRA_APPEND")) {
    if (*extra) {
      std::string e = extra;
      if (e.find("console=") != std::string::npos) {
        const std::string boot_console = "androidboot.console=ttyS0 ";
        const std::string plain_console = "console=ttyS0 ";
        for (size_t p; (p = append.find(boot_console)) != std::string::npos;)
          append.erase(p, boot_console.size());
        for (size_t p; (p = append.find(plain_console)) != std::string::npos;)
          append.erase(p, plain_console.size());
      }
      append += " ";
      append += e;
      logmsg(std::string("[") + I->id + "] extra kernel parameters: " + extra);
    }
  }
  std::vector<std::string> argv{qemu_bin(), "-name", "stacklinux-" + I->id, "-L", g_sys + "/usr/share/qemu"};
  const std::string qemu_log = rd + "/qemu.log";
  rotate_log_file(qemu_log);
  argv.insert(argv.end(), {"-D", qemu_log});
  // Houdini was built for ChromeOS and checks that the CPU says GenuineIntel.
  // A TCG guest with -cpu max says AuthenticAMD (or nothing the check likes),
  // so Houdini refuses to start and the linker then refuses every ARM library.
  // An Intel CPU model makes the guest report GenuineIntel. Override with
  // STACKLINUX_QEMU_CPU when a machine needs another model.
  const char *cpu_env = getenv("STACKLINUX_QEMU_CPU");
  std::string cpu_model = (cpu_env && *cpu_env) ? cpu_env : "Skylake-Client";
  // Under KVM the guest always gets the real host CPU, on Intel and on AMD.
  // A named Intel model with an Intel vendor on an AMD host broke the boot
  // outright (Fatal signal 7 SIGBUS loop in every 32-bit process, boot checks
  // 209 and 210), so the vendor override is gone.
  std::string host_cpu = sl::select_guest_cpu(kvm, cpu_model);
  // A test run can pin the guest CPU, so the named Intel model on an AMD host
  // can be compared with the plain host CPU in one pair of runs (SL_GUEST_CPU).
  if (const char* forced = getenv("SL_GUEST_CPU"); forced && *forced) {
    const std::string want = forced;
    if (want == "host" || want == "plain") host_cpu = "host";
    else if (want == "model") host_cpu = cpu_model;
    else host_cpu = want;
  }
  logmsg("[" + I->id + "] guest cpu: " + (kvm ? host_cpu : cpu_model) +
         (kvm ? " (host vendor: " + host_vendor() + ")" : ""));
  if (kvm) { argv.insert(argv.end(), {"-accel", "kvm", "-cpu", host_cpu}); }
  else { argv.insert(argv.end(), {"-accel", "tcg,thread=multi", "-cpu", cpu_model}); }
  argv.insert(argv.end(), {"-smp", std::to_string(I->cpus), "-m", std::to_string(I->mem_mb),
                           "-kernel", kernel, "-initrd", initrd, "-append", append,
                           "-drive", "if=none,id=data,file=" + data_img + ",format=raw,cache=unsafe",
                           "-device", "virtio-blk-pci,drive=data,addr=0x3",
                           // The system disk is one shared image for every instance on the
                           // host. QEMU's default write lock made the second instance fail
                           // with "Failed to get write lock" (first farm run, 2027-01-01), so
                           // the disk is opened through a temporary snapshot: the guest sees
                           // the same read-only system and nothing it writes reaches the file.
                           "-drive", "if=none,id=sys,file=" + sysdisk + ",format=raw,cache=unsafe,snapshot=on,file.locking=off",
                           "-device", "virtio-blk-pci,drive=sys,addr=0x4",
                           "-netdev", "user,id=net0,hostfwd=tcp:127.0.0.1:" + std::to_string(I->adb_port) + "-10.0.2.15:5555",
                           "-device", "virtio-net-pci,netdev=net0,addr=0x5,mac=" + sl::instance_mac(I->id)});
  // virtio-vga-gl needs an EGL display to reach the host GPU. That display owns
  // QEMU's single display slot, so an instance on it loses VNC and keeps the
  // scrcpy stream as its frame source.
  const std::string render_node = render && exists("/dev/dri/renderD128") ? "/dev/dri/renderD128" : "";
  const sl::QemuDisplay display = sl::select_qemu_display(renderer, render_node, vnc_display >= 0);
  {
    auto d = split(display.args, ' ');
    argv.insert(argv.end(), d.begin(), d.end());
  }
  if (vnc_display >= 0 && !display.vnc) {
    logmsg("[" + I->id + "] " + renderer + " needs the EGL display, so VNC is off for this instance");
    {
      std::lock_guard<std::mutex> lk(I->mu);
      I->vnc_port = 0;
    }
    unlink((rd + "/vnc.port").c_str());
    sl::release_vnc_port(vnc_hold.port);
    vnc_hold.port = 0;
  }
  argv.insert(argv.end(), {"-device", "qemu-xhci,id=xhci", "-device", "usb-tablet,bus=xhci.0",
                           "-device", "usb-kbd,bus=xhci.0"});
  // VNC is a separate QEMU display flag. It lets the daemon read the frame
  // buffer over RFB without a QMP screendump inside the QEMU main loop.
  if (vnc_display >= 0 && display.vnc) {
    argv.insert(argv.end(), {"-vnc", "127.0.0.1:" + std::to_string(vnc_display)});
  }
  {
    auto g = split(gpu, ' ');
    argv.insert(argv.end(), g.begin(), g.end());
  }
  argv.insert(argv.end(), {"-qmp", "unix:" + rd + "/qmp.sock,server=on,wait=off",
                           "-serial", "unix:" + rd + "/serial.sock,server=on,wait=off",
                           "-monitor", "none", "-pidfile", rd + "/vm.pid", "-daemonize"});
  auto retry_with_software = [&](const std::string& reason) {
    if (renderer == "software" || I->renderer_fallback_attempted) return false;
    logmsg("[" + I->id + "] renderer " + renderer + " failed (" + reason +
           "); retrying with software");
    I->renderer_fallback_attempted = true;
    I->software_fallback = true;
    I->display_on = false;
    I->running = false;
    pid_t pid = I->qemu_pid;
    if (pid <= 0) {
      std::string pid_file = read_file(rd + "/vm.pid");
      pid = (pid_t)atoi(pid_file.c_str());
    }
    if (proc_alive(pid)) {
      kill(pid, SIGKILL);
      for (int i = 0; i < 20 && proc_alive(pid); ++i) usleep(50000);
    }
    if (I->disp_thr.joinable()) I->disp_thr.join();
    if (I->tick_thr.joinable()) I->tick_thr.join();
    if (!I->adb.serial.empty()) I->adb.disconnect(I->adb.serial);
    {
      std::lock_guard<std::mutex> lk(I->mu);
      I->qemu_pid = 0;
      I->state = "starting";
      I->last_error.clear();
      I->boot_completed = false;
      I->renderer_used = "software";
      I->gpu_used = "vmware-svga (software 2D)";
    }
    {
      std::lock_guard<std::mutex> lk(I->frame_mu);
      I->rgba.clear();
      I->fw = I->fh = 0;
      I->fseq = 0;
    }
    I->running = true;
    boot_flow(I);
    return true;
  };
  auto retry_with_tcg = [&](const std::string& reason) {
    if (accel != "kvm" || I->accel_fallback_attempted) return false;
    logmsg("[" + I->id + "] kvm failed (" + reason + "); retrying with tcg");
    I->accel_fallback_attempted = true;
    I->running = false;
    pid_t pid = I->qemu_pid;
    if (pid <= 0) {
      std::string pid_file = read_file(rd + "/vm.pid");
      pid = (pid_t)atoi(pid_file.c_str());
    }
    if (proc_alive(pid)) {
      kill(pid, SIGKILL);
      for (int i = 0; i < 20 && proc_alive(pid); ++i) usleep(50000);
    }
    if (I->disp_thr.joinable()) I->disp_thr.join();
    if (I->tick_thr.joinable()) I->tick_thr.join();
    if (!I->adb.serial.empty()) I->adb.disconnect(I->adb.serial);
    {
      std::lock_guard<std::mutex> lk(I->mu);
      I->qemu_pid = 0;
      I->state = "starting";
      I->last_error.clear();
      I->boot_completed = false;
    }
    {
      std::lock_guard<std::mutex> lk(I->frame_mu);
      I->rgba.clear();
      I->fw = I->fh = 0;
      I->fseq = 0;
    }
    I->running = true;
    boot_flow(I);
    return true;
  };
  I->boot_progress = 20;
  logmsg("[" + I->id + "] starting qemu (" + accel + ", " + gpu + ", " + std::to_string(I->cpus) + " vcpu, " +
         std::to_string(I->mem_mb) + " MB, cpu " + (kvm ? host_cpu : cpu_model) +
         (vnc_display >= 0 ? ", vnc 127.0.0.1:" + std::to_string(vnc_port) : std::string()) + ")");
  {
    std::string cmd;
    for (const auto& a : argv) { if (!cmd.empty()) cmd += ' '; cmd += a; }
    write_file(rd + "/qemu.cmd", cmd + "\n");
  }
  qemu_started = true;
  auto qr = run(argv, (int)std::min<int64_t>(30000, remaining_boot_ms()));
  if (remaining_boot_ms() == 0) {
    timeout_failure();
    return;
  }
  if (qr.exit_code != 0) {
    std::string e = trim(qr.err);
    std::string el = e;
    for (auto& c : el) c = (char)tolower((unsigned char)c);
    if (accel == "kvm" && el.find("kvm") != std::string::npos && retry_with_tcg(e)) return;
    if (renderer != "software" && renderer_start_error(e) && retry_with_software(e)) return;
    std::string pid_file = read_file(rd + "/vm.pid");
    pid_t failed_pid = (pid_t)atoi(pid_file.c_str());
    if (proc_alive(failed_pid)) kill(failed_pid, SIGKILL);
    setstate("error", "qemu failed to start: " + e);
    I->running = false;
    return;
  }
  {
    std::string pf = read_file(rd + "/vm.pid");
    std::lock_guard<std::mutex> lk(I->mu);
    I->qemu_pid = (pid_t)atoi(pf.c_str());
  }
  // QEMU is up and owns the port now, so the reservation is no longer needed.
  sl::release_vnc_port(vnc_hold.port);
  vnc_hold.port = 0;
  // Wait for the Android debug shell on the serial console. The connection is
  // kept in the Instance so adb recovery can use the guest shell after boot.
  bool shell_ok = false;
  std::string serial_tail;
  const std::string serial_log = rd + "/serial.log";
  // When a boot gives up, keep the end of the guest console output in the daemon
  // log. That is the only place that shows which guest step stopped.
  auto log_serial_tail = [&](const char* why) {
    int64_t sz = file_size(serial_log);
    if (sz <= 0) {
      logmsg("[" + I->id + "] " + why + ": serial.log is empty");
      return;
    }
    std::string t = read_file(serial_log);
    if (t.size() > 600) t = t.substr(t.size() - 600);
    for (char& c : t)
      if (c == '\n' || c == '\r') c = ' ';
    logmsg("[" + I->id + "] " + why + ": last console output: " + t);
  };
  if (remaining_boot_ms() > 0 && sc.open_conn((int)std::min<int64_t>(10000, remaining_boot_ms()))) {
    // A newer guest (Android 11 on TCG) can take far longer than ten minutes to
    // reach the console prompt. Android 9 on TCG needed up to 37 minutes, so cap
    // the wait at 30 minutes and leave the rest of the boot window for adb. The
    // wait is logged to serial.log so the actual guest output can be read after.
    rotate_log_file(serial_log);
    int64_t shell_wait_ms = std::min<int64_t>(remaining_boot_ms(), 1800000);
    // A guest that never prints a console prompt (Bliss OS 14) only wastes the
    // boot window here, so let a run set a shorter limit with SL_CONSOLE_WAIT_MS.
    if (const char* v = getenv("SL_CONSOLE_WAIT_MS")) {
      long long n = atoll(v);
      if (n > 0) shell_wait_ms = std::min<int64_t>(shell_wait_ms, n);
    }
    logmsg("[" + I->id + "] waiting for the guest console prompt (up to " +
           std::to_string(shell_wait_ms / 60000) + " min)");
    // The guest sometimes stops for no clear reason. Two forms are known: QEMU
    // alive but idle (no CPU, no output), and QEMU busy (about half a vCPU) with
    // the console silent after a few early kernel lines (runs 124 and 128). CPU
    // use is no sign of life, so silence on the console is what counts: no new
    // bytes in serial.log for 3 minutes marks the boot wedged. Then retry once.
    BootWedge wedge;
    wedge.log_path = serial_log;
    wedge.start();
    auto wedge_check = [&]() { return wedge.check(proc_alive(I->qemu_pid)); };
    shell_ok = serial_wait(sc, "console:/ #", (int)shell_wait_ms, I->running,
                           [&](size_t seen) {
                             logmsg("[" + I->id + "] serial: " + std::to_string(seen) +
                                    " bytes, no console prompt yet");
                           },
                           &serial_tail, serial_log, wedge_check);
    if (!shell_ok && wedge.fired) {
      logmsg("[" + I->id + "] guest wedged at boot: no console output for 3 min");
      log_serial_tail("boot wedge");
      if (retry_boot("guest wedged at boot (no console output for 3 min)")) return;
    }
    // Some images drop to a user shell prompt instead of a root one.
    if (!shell_ok && serial_tail.find("console:/ $") != std::string::npos) {
      logmsg("[" + I->id + "] guest console is a user shell (console:/ $); continuing");
      shell_ok = true;
    }
    if (!shell_ok)
      logmsg("[" + I->id + "] no console prompt in " + std::to_string(shell_wait_ms / 60000) +
             " min; continuing to the adb wait (last output: " +
             std::to_string(serial_tail.size()) + " bytes in " + serial_log + ")");
  }
  I->serial_ready = shell_ok;
  // Read the guest's own view of the boot before waiting on adb: a guest that
  // stops half way leaves no other trace, because its init logs to logd only.
  if (shell_ok && I->running) console_boot_probe_series(I);
  if (!I->running) return;
  auto qemu_alive = [&]() { return proc_alive(I->qemu_pid); };
  // Mark the boot failed and stop the VM so a failed attempt leaves nothing running.
  auto fail = [&](const std::string& msg) {
    setstate("error", msg);
    if (qemu_alive()) {
      kill(I->qemu_pid, SIGKILL);
      std::lock_guard<std::mutex> lk(I->mu);
      I->qemu_pid = 0;
    }
    I->running = false;
  };
  if (remaining_boot_ms() == 0) { timeout_failure(); return; }
  int64_t next_renderer_check = now_ms();
  auto check_renderer_logs = [&]() {
    if (renderer == "software" || now_ms() < next_renderer_check) return false;
    next_renderer_check = now_ms() + 10000;
    const int timeout_ms = I->boot_completed
                               ? 10000
                               : (int)std::min<int64_t>(10000, remaining_boot_ms());
    if (timeout_ms <= 0) return false;
    auto logs = I->adb.shell("logcat -d -t 500", timeout_ms);
    std::string message = logs.out + "\n" + logs.err;
    if (!renderer_start_error(message)) return false;
    if (retry_with_software(message.find("gralloc-alloc is missing") != std::string::npos
                                ? "guest reports gralloc-alloc is missing"
                                : "guest reports a graphics allocation failure"))
      return true;
    return false;
  };
  if (!shell_ok) {
    if (!serial_tail.empty()) {
      std::string t = serial_tail;
      for (auto& c : t) if (c == '\n' || c == '\r') c = ' ';
      logmsg("[" + I->id + "] serial tail: " + t);
    }
    if (!qemu_alive()) {
      fail("qemu process exited during boot");
      return;
    }
    // The console prompt is only needed to set up the guest network. A guest that
    // boots without a serial shell may still bring its network up by itself, so
    // keep the boot going and let the adb wait decide.
    logmsg("[" + I->id + "] no console prompt; continuing to the adb wait without the net helper");
  }
  setstate("booting");
  // Configure the guest network path and adbd over TCP through the serial console.
  // Android-x86 names the virtio NIC eth0, not wifi_eth. Pick the first
  // interface that exists so the guest network comes up on any image.
  std::string net_sh =
      "#!/system/bin/sh\n"
      "LOG=/data/local/tmp/slnet2.log\n"
      "log(){ echo \"$(date) $*\" >> $LOG 2>/dev/null; }\n"
      "IF=\"\"\n"
      "for c in wifi_eth eth0 eth1 eth2; do\n"
      "  if [ -e /sys/class/net/$c ]; then IF=$c; break; fi\n"
      "done\n"
      "log \"start if=$IF\"\n"
      "if [ -z \"$IF\" ]; then exit 0; fi\n"
      "ip link set $IF up 2>/dev/null\n"
      "ifconfig $IF up 2>/dev/null\n"
      "setprop service.adb.tcp.port 5555 2>/dev/null\n"
      "n=0\n"
      "while true; do\n"
      "  ipv4=$(ip -o -4 addr show $IF 2>/dev/null | awk '{print $4}')\n"
      "  if [ -z \"$ipv4\" ]; then\n"
      "    ifconfig $IF 10.0.2.15 netmask 255.255.255.0 up >> $LOG 2>&1\n"
      "    ip addr add 10.0.2.15/24 dev $IF >> $LOG 2>&1\n"
      "    ipv4=$(ip -o -4 addr show $IF 2>/dev/null | awk '{print $4}')\n"
      "  fi\n"
      "  ip route add default via 10.0.2.2 dev $IF >> $LOG 2>&1\n"
      "  ip rule add pref 100 from all lookup main >> $LOG 2>&1\n"
      "  st=$(getprop init.svc.adbd 2>/dev/null)\n"
      "  if [ \"$st\" != \"running\" ]; then setprop ctl.start adbd 2>/dev/null; fi\n"
      "  if [ $((n % 6)) -eq 0 ]; then\n"
      "    log \"if=$IF ipv4=$ipv4 adbd=$st\"\n"
      "    echo \"SLNET2 if=$IF ipv4=$ipv4 adbd=$st\" > /dev/console 2>/dev/null\n"
      "  fi\n"
      "  n=$((n+1))\n"
      "  sleep 5\n"
      "done\n";
  // A run can skip the console based network helper with SL_SKIP_NET_HELPER=1.
  // The guest image then has to bring its own network up (setup.sh adds a
  // bootstrap to /system/etc/init.sh). This is how a guest with no serial
  // shell is tested, and how the image-side bootstrap is proven.
  bool skip_net_helper = false;
  if (const char* v = getenv("SL_SKIP_NET_HELPER")) skip_net_helper = (std::string(v) == "1");
  if (skip_net_helper) {
    logmsg("[" + I->id + "] net helper skipped (SL_SKIP_NET_HELPER=1); the guest image must bring its network up");
  } else if (shell_ok) {
    sc.send_line("echo " + base64_encode(net_sh) + " | base64 -d > /data/local/tmp/slnet.sh; chmod 755 /data/local/tmp/slnet.sh");
    sc.drain((int)std::min<int64_t>(700, remaining_boot_ms()));
    sc.send_line("setsid sh /data/local/tmp/slnet.sh </dev/null >/dev/null 2>&1 & setprop service.adb.tcp.port 5555; setprop ctl.restart adbd; echo SL_ADB_SETUP_DONE");
    sc.drain((int)std::min<int64_t>(1500, remaining_boot_ms()));
  } else {
    logmsg("[" + I->id + "] adb wait: guest network setup skipped, no console");
  }
  // Wait for ADB to come online.
  I->adb.serial = I->serial_name();
  bool adb_ok = false;
  // Software emulation (TCG) boots Android far slower than KVM, so wait up to 30
  // minutes by default and give up early only when QEMU itself dies.
  int64_t adb_wait_ms = 1800000;
  if (const char* v = getenv("SL_ADB_WAIT_MS")) {
    long long n = atoll(v);
    if (n > 0) adb_wait_ms = n;
  }
  const int64_t adb_started = now_ms();
  int64_t adb_end = I->boot_deadline_ms;
  if (adb_wait_ms < I->boot_deadline_ms - adb_started) adb_end = adb_started + adb_wait_ms;
  int64_t next_diag = now_ms();
  // A guest that prints nothing on the console may still be booting, or it may be
  // stuck. Track the size of serial.log so each adb wait line says how long the
  // guest has been silent.
  int64_t last_serial_bytes = file_size(serial_log);
  int64_t serial_idle_since = now_ms();
  // Same wedge check as the console wait, now with a 4 minute window: QEMU is
  // alive but the guest prints nothing.
  int64_t adb_wedge_bytes = file_size(serial_log);
  int64_t adb_wedge_since = now_ms();
  while (I->running && now_ms() < adb_end) {
    if (!qemu_alive()) { fail("qemu process exited during boot"); return; }
    if (remaining_boot_ms() == 0) { log_serial_tail("adb wait ended"); timeout_failure(); return; }
    {
      int64_t b = file_size(serial_log);
      if (b != adb_wedge_bytes) {
        adb_wedge_bytes = b;
        adb_wedge_since = now_ms();
      } else if (now_ms() - adb_wedge_since >= 240000) {
        logmsg("[" + I->id + "] guest wedged during adb wait: no console output for 4 min");
        log_serial_tail("adb wait wedge");
        if (retry_boot("guest wedged during adb wait (no console output for 4 min)")) return;
        adb_wedge_since = now_ms();
      }
    }
    I->adb.connect(I->serial_name(),
                   (int)std::min<int64_t>(20000, remaining_boot_ms()));
    std::string st = I->adb.state((int)std::min<int64_t>(10000, remaining_boot_ms()));
    if (st == "device") { adb_ok = true; break; }
    if (now_ms() >= next_diag && !shell_ok) {
      // No console to ask: just log the adb state so a slow boot is readable.
      next_diag = now_ms() + 60000;
      int64_t sb = file_size(serial_log);
      if (sb != last_serial_bytes) { last_serial_bytes = sb; serial_idle_since = now_ms(); }
      logmsg("[" + I->id + "] adb state=" + st + " (no console for diagnostics) serial=" +
             std::to_string(sb < 0 ? 0 : sb) + " bytes, silent " +
             std::to_string((now_ms() - serial_idle_since) / 1000) + "s");
    } else if (now_ms() >= next_diag && shell_ok) {
      // Log progress from the serial console so a slow boot is easy to read.
      next_diag = now_ms() + 60000;
      // The boot probe thread writes to the same console, so take the console
      // lock: two writers interleaved their commands in run 145 and the guest
      // shell jammed. Markers are built by the shell, so the typed echo of the
      // command cannot satisfy the wait (the echo holds ${M}, not its value).
      std::lock_guard<std::mutex> lk(I->serial_mu);
      const std::string tag = "SLDIAG" + std::to_string(wall_ms());
      // Use the one console object the boot probe also uses. A second reader on
      // the same tty stole the probe answers and lost the diag answers in run
      // 150, so every check reported a timeout while the guest answered.
      if (I->serial.fd < 0) { next_diag = now_ms() + 60000; }
      const std::string waiting = I->serial.drain(150);
      append_file(serial_log, waiting);
      // Give the guest its QEMU address and open the adb TCP port if they are
      // missing, so this line is also a retry when the image helper did not run.
      I->serial.send_line("stty -echo 2>/dev/null; M=" + tag +
                   "; IF=\"\"; for c in wifi_eth eth0 eth1; do [ -e /sys/class/net/$c ] && IF=$c; done; "
                   "if [ -n \"$IF\" ]; then ifconfig $IF 10.0.2.15 netmask 255.255.255.0 up 2>/dev/null; "
                   "ip route add default via 10.0.2.2 dev $IF 2>/dev/null; fi; "
                   "p=$(getprop service.adb.tcp.port 2>/dev/null); "
                   "if [ \"$p\" != \"5555\" ]; then setprop service.adb.tcp.port 5555 2>/dev/null; "
                   "setprop ctl.restart adbd 2>/dev/null; fi"
                   "; echo ${M}B; ip -o -4 addr 2>/dev/null | head -3; "
                   "getprop sys.boot_completed; getprop init.svc.adbd; "
                   "getprop service.adb.tcp.port; grep -c ':15B3' /proc/net/tcp 2>/dev/null; "
                   "echo SLCONF; getprop init.svc.stacklinux-net; "
                   "ls -l /system/etc/stacklinux-net.sh /system/etc/init/stacklinux-net.rc 2>&1 | tail -2; "
                   "tail -2 /data/local/tmp/stacklinux-net.log 2>/dev/null; echo ${M}E");
      std::string diag;
      if (I->serial.wait_for(tag + "E",
                      (int)std::min<int64_t>(8000, remaining_boot_ms()), &diag)) {
        append_file(serial_log, diag);
        if (console_says_booted(diag) && !I->probe_booted.exchange(true)) I->probe_booted_ms = wall_ms();
        const size_t bp = marker_line(diag, tag + "B");
        std::string one = bp == std::string::npos ? diag : diag.substr(bp + tag.size() + 1);
        for (char& c : one) if (c == '\n' || c == '\r') c = ' ';
        while (!one.empty() && one.front() == ' ') one.erase(one.begin());
        if (one.size() > 300) one = one.substr(one.size() - 300);
        logmsg("[" + I->id + "] adb state=" + st + " serial: " + trim(one));
      } else {
        logmsg("[" + I->id + "] adb state=" + st + " serial diag timed out");
      }
    }
    usleep((useconds_t)std::min<int64_t>(1500, remaining_boot_ms()) * 1000);
  }
  if (!I->running) return;
  if (!adb_ok) {
    if (remaining_boot_ms() == 0) {
      log_serial_tail("adb did not come online in time");
      timeout_failure();
    }
    else fail("adb did not connect (guest network not responding)");
    return;
  }
  logmsg("[" + I->id + "] adb connected: " + I->serial_name());
  I->adb_link_seen = true;
  I->boot_progress = 75;
  // Wait for boot completion.
  int64_t boot_end = std::min(now_ms() + 5400000, I->boot_deadline_ms);
  while (I->running && now_ms() < boot_end) {
    if (remaining_boot_ms() == 0) { log_serial_tail("boot wait ended"); timeout_failure(true); return; }
    if (check_renderer_logs()) return;
    auto r = I->adb.shell("getprop sys.boot_completed",
                          (int)std::min<int64_t>(30000, remaining_boot_ms()));
    if (remaining_boot_ms() == 0) { timeout_failure(true); return; }
    if (trim(r.out) == "1") {
      std::lock_guard<std::mutex> lk(I->mu);
      I->boot_completed = true;
      I->boot_ms = wall_ms() - I->start_ms;
      I->state = "online";
      I->boot_progress = 100;
      logmsg("[" + I->id + "] boot completed in " + std::to_string(I->boot_ms) + " ms");
      break;
    }
    if (!qemu_alive()) { setstate("error", "qemu process exited during boot"); return; }
    // The console says the framework is up, but adb does not answer: restart
    // adbd from the root console instead of waiting out the boot budget.
    if (I->probe_booted.load() &&
        I->adb.state((int)std::min<int64_t>(10000, remaining_boot_ms())) != "device") {
      const int64_t since = now_ms() - I->probe_booted_ms.load();
      if (since > 30000) {
        logmsg("[" + I->id + "] console reports boot complete; restarting adbd from the guest console");
        console_restart_adbd(I, [&](const std::string& s) { logmsg("[" + I->id + "] " + s); });
        I->adb.disconnect(I->adb.serial);
        I->adb.connect(I->serial_name(),
                       (int)std::min<int64_t>(20000, remaining_boot_ms()));
        I->probe_booted_ms = now_ms();
      }
    } else if (I->adb.state((int)std::min<int64_t>(10000, remaining_boot_ms())) != "device") {
      I->adb.connect(I->serial_name(),
                     (int)std::min<int64_t>(20000, remaining_boot_ms()));
    }
    usleep((useconds_t)std::min<int64_t>(3000, remaining_boot_ms()) * 1000);
  }
  if (!I->running) return;
  if (!I->boot_completed) {
    if (remaining_boot_ms() == 0) {
      log_serial_tail("boot did not complete in time");
      timeout_failure(true);
    }
    else fail("boot did not complete in time");
    return;
  }
  // Hide crash / "isn't responding" dialogs: on slow software-emulated hosts they
  // block the app window and steal input focus from the running app.
  {
    bool hidden = false;
    for (int i = 0; i < 6 && I->running; i++) {
      I->adb.shell("settings put global hide_error_dialogs 1; settings put global show_first_crash_dialog 0", 30000);
      auto g = I->adb.shell("settings get global hide_error_dialogs", 20000);
      if (trim(g.out) == "1") { hidden = true; break; }
      sleep(2);
    }
    logmsg("[" + I->id + "] hide_error_dialogs " + (hidden ? "enabled" : "could not be confirmed"));
  }
  // The guest may boot with a different panel size than requested (kernel vga= parameter).
  // Read the real panel size now that the framework is up; touch injection and
  // keymap coordinates are in device pixels.
  {
    const int want_w = I->width, want_h = I->height;
    int got_w = 0, got_h = 0;
    auto wr = I->adb.shell("wm size", 30000);
    bool got = sl::parse_wm_size(wr.out, &got_w, &got_h);
    // An instance that asked for another size gets Android's display override,
    // so the guest really composes at that size: fewer pixels to draw on a
    // software frame buffer, and a game window that matches its desktop window.
    // The kernel mode still has to offer enough pixels for the size asked.
    if (got && (want_w != got_w || want_h != got_h) && want_w >= 320 && want_h >= 240 &&
        want_w <= 4096 && want_h <= 4096) {
      I->adb.shell("wm size " + std::to_string(want_w) + "x" + std::to_string(want_h), 30000);
      auto wr2 = I->adb.shell("wm size", 30000);
      int ow = 0, oh = 0;
      if (sl::parse_wm_size(wr2.out, &ow, &oh)) {
        logmsg("[" + I->id + "] guest display override " + std::to_string(want_w) + "x" +
               std::to_string(want_h) + " (was " + std::to_string(got_w) + "x" +
               std::to_string(got_h) + ", now " + std::to_string(ow) + "x" +
               std::to_string(oh) + ")");
        got_w = ow;
        got_h = oh;
        got = true;
      }
    }
    if (got && got_w >= 320 && got_h >= 240 && got_w <= 4096 && got_h <= 4096) {
      {
        std::lock_guard<std::mutex> lk(I->mu);
        I->width = got_w; I->height = got_h;
      }
      logmsg("[" + I->id + "] guest screen " + std::to_string(got_w) + "x" + std::to_string(got_h));
    }
    I->load_keymap();
  }
  // Start the input channel first: the display stream uses its video half.
  {
    std::lock_guard<std::mutex> lk(I->input_mu);
    I->input.init(I->adb, g_home + "/system/scrcpy-server.jar", I->scrcpy_port, I->width, I->height,
                  rd + "/scrcpy.log");
    logmsg("[" + I->id + "] input channel: " + I->input.mode +
           (I->input.last_error.empty() ? "" : " (" + I->input.last_error + ")"));
  }
  // Start display capture and the keymap ticker.
  I->display_on = true;
  I->disp_thr = std::thread(display_flow, I);
  I->tick_thr = std::thread(tick_flow, I);
  // Watchdog: detect a dead QEMU process. The adb health timer owns link
  // recovery and input reinitialisation.
  while (!I->stopping) {
    sleep(6);
    if (I->stopping || !I->running) break;
    if (check_renderer_logs()) return;
    if (!proc_alive(I->qemu_pid)) {
      logmsg("[" + I->id + "] qemu process " + std::to_string((int64_t)I->qemu_pid) +
             " is gone; instance marked offline");
      I->display_on = false;
      I->running = false;
      std::lock_guard<std::mutex> lk(I->mu);
      I->qemu_pid = 0;
      I->boot_completed = false;
      I->state = "offline";
      I->last_error = "qemu process exited unexpectedly";
      I->fps = 0;
      I->avg_frame_ms = 0;
      I->p95_frame_ms = 0;
      if (!I->adb.serial.empty()) I->adb.disconnect(I->adb.serial);
      break;
    }
  }
}

static uint64_t rd_be64(const unsigned char* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
  return v;
}
static uint32_t rd_be32(const unsigned char* p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static bool have_ffmpeg() {
  static int cached = -1;
  if (cached < 0) cached = executable_in_path("ffmpeg") ? 1 : 0;
  return cached == 1;
}

static bool have_vaapi() {
  static int cached = -1;
  if (cached >= 0) return cached == 1;
  if (!exists("/dev/dri/renderD128")) {
    cached = 0;
    return false;
  }
  FILE* p = popen("ffmpeg -hide_banner -hwaccels 2>/dev/null", "r");
  if (!p) {
    cached = 0;
    return false;
  }
  char line[256];
  while (fgets(line, sizeof(line), p)) {
    if (trim(line) == "vaapi") cached = 1;
  }
  int status = pclose(p);
  if (status != 0) cached = 0;
  if (cached < 0) cached = 0;
  return cached == 1;
}

static void set_display_path(Instance* I, const std::string& path) {
  std::lock_guard<std::mutex> lk(I->mu);
  I->display_path = path;
}

static void set_decode_mode(Instance* I, const std::string& mode) {
  std::lock_guard<std::mutex> lk(I->mu);
  I->decode_mode = mode;
}

static void set_display_error(Instance* I, const std::string& error) {
  std::lock_guard<std::mutex> lk(I->mu);
  I->display_error = error;
}

static void count_display_restart(Instance* I) {
  std::lock_guard<std::mutex> lk(I->mu);
  ++I->display_restarts;
}

// Publish one RGBA frame to the shared-memory ring.
static void frame_shm_publish(Instance* I, const unsigned char* data, int w, int h) {
  if (!data || w <= 0 || h <= 0 || w > 4096 || h > 4096) return;
  size_t slot_bytes = (size_t)w * (size_t)h * 4;
  size_t total = sizeof(sl::FrameShmHeader) + (size_t)sl::FRAME_SHM_SLOTS * slot_bytes;
  if (!I->frame_shm || I->frame_shm_size != total) {
    if (I->frame_shm) { munmap(I->frame_shm, I->frame_shm_size); I->frame_shm = nullptr; }
    if (I->frame_shm_fd >= 0) { ::close(I->frame_shm_fd); I->frame_shm_fd = -1; }
    std::string name = sl::frame_shm_name(g_daemon_port, I->id);
    int fd = shm_open(name.c_str(), O_CREAT | O_RDWR, 0600);
    if (fd < 0) return;
    if (ftruncate(fd, (off_t)total) != 0) { ::close(fd); return; }
    void* p = mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { ::close(fd); return; }
    I->frame_shm_fd = fd;
    I->frame_shm = p;
    I->frame_shm_size = total;
    I->frame_shm_name = name;
    I->frame_shm_slot = 0;
    auto* hdr = (sl::FrameShmHeader*)p;
    memset(hdr, 0, sizeof(*hdr));
    hdr->header_size = (uint32_t)sizeof(*hdr);
    hdr->width = (uint32_t)w;
    hdr->height = (uint32_t)h;
    hdr->format = 0;
    hdr->slot_count = sl::FRAME_SHM_SLOTS;
    hdr->slot_bytes = (uint32_t)slot_bytes;
    hdr->magic = sl::FRAME_SHM_MAGIC;
    hdr->version = sl::FRAME_SHM_VERSION;
    __atomic_store_n(&hdr->seq, (uint64_t)0, __ATOMIC_RELEASE);
  }
  auto* hdr = (sl::FrameShmHeader*)I->frame_shm;
  if (hdr->width != (uint32_t)w || hdr->height != (uint32_t)h) {
    __atomic_store_n(&hdr->seq, (uint64_t)0, __ATOMIC_RELEASE);
    hdr->width = (uint32_t)w;
    hdr->height = (uint32_t)h;
    hdr->slot_bytes = (uint32_t)slot_bytes;
    I->frame_shm_slot = 0;
  }
  uint32_t s = I->frame_shm_slot & 1u;
  I->frame_shm_slot = s ^ 1u;
  unsigned char* base = (unsigned char*)I->frame_shm + sizeof(sl::FrameShmHeader);
  memcpy(base + (size_t)s * slot_bytes, data, slot_bytes);
  __atomic_store_n(&hdr->slot, s, __ATOMIC_RELAXED);
  uint64_t seq = __atomic_add_fetch(&hdr->seq, (uint64_t)1, __ATOMIC_RELEASE);
  __atomic_store_n(&hdr->slot_seq[s], seq, __ATOMIC_RELEASE);
}

static void frame_shm_clear(Instance* I) {
  if (!I->frame_shm) return;
  auto* hdr = (sl::FrameShmHeader*)I->frame_shm;
  __atomic_store_n(&hdr->seq, (uint64_t)0, __ATOMIC_RELEASE);
  hdr->width = 0;
  hdr->height = 0;
}

// Read exactly n bytes from the scrcpy video stream. Returns false on EOF/error,
// when the instance stops, or after deadline_ms (0 means no deadline).
static bool stream_read_exact(Instance* I, char* out, size_t n, int64_t deadline_ms,
                              const std::atomic<bool>* stop = nullptr) {
  size_t got = 0;
  while (got < n) {
    if (!I->running || !I->display_on || (stop && stop->load())) return false;
    if (deadline_ms > 0 && wall_ms() > deadline_ms) return false;
    ssize_t k = I->input.read_video(out + got, n - got);
    if (k > 0) { got += (size_t)k; continue; }
    if (k == 0) return false;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) { usleep(5 * 1000); continue; }
    usleep(5 * 1000);
  }
  return true;
}

struct StreamWriterCtx {
  Instance* inst;
  int in_fd;
  std::atomic<bool>* stop;
};

// Parse scrcpy packets from the video socket and write H.264 payloads to ffmpeg.
// packets and encoded_bytes count what the guest actually encoded, so a
// measurement can say whether lost frames died in the guest encoder or in the
// daemon's decode path (run 200: guest 49.2 fps, daemon 37.7 fps).
static void stream_writer(StreamWriterCtx ctx, std::atomic<unsigned long long>& packets,
                          std::atomic<unsigned long long>& encoded_bytes) {
  std::vector<char> hdr(12);
  std::vector<char> buf(65536);
  while (!ctx.stop->load() && ctx.inst->running && ctx.inst->display_on) {
    if (!stream_read_exact(ctx.inst, hdr.data(), 12, 0, ctx.stop)) break;
    uint32_t size = rd_be32((const unsigned char*)hdr.data() + 8);
    if (size == 0) continue;
    if (size > (32u << 20)) break;
    packets.fetch_add(1);
    encoded_bytes.fetch_add(size);
    size_t left = size;
    bool failed = false;
    while (left > 0) {
      if (ctx.stop->load()) return;
      size_t want = std::min(left, buf.size());
      if (!stream_read_exact(ctx.inst, buf.data(), want, 0, ctx.stop)) { failed = true; break; }
      size_t off = 0;
      while (off < want) {
        ssize_t w = write(ctx.in_fd, buf.data() + off, want - off);
        if (w > 0) { off += (size_t)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        failed = true;
        break;
      }
      if (failed) break;
      left -= want;
    }
    if (failed) break;
  }
}

// Real-time path: scrcpy H.264 stream -> ffmpeg decoder -> RGBA frames.
// Returns 0 when stopped, 1 when the stream failed, and 2 when no decoder slot is available.
static int stream_loop(Instance* I, std::string& why, const std::string& decode_mode,
                       int64_t& healthy_ms, int& limit_active, int& limit_maximum) {
  healthy_ms = 0;
  limit_active = 0;
  limit_maximum = 0;
  unsigned char meta[69];
  if (!stream_read_exact(I, (char*)meta, sizeof(meta), wall_ms() + 4000)) {
    why = "scrcpy video header timeout";
    return 1;
  }
  int vw = ((int)meta[65] << 8) | meta[66];
  int vh = ((int)meta[67] << 8) | meta[68];
  if (vw < 16 || vh < 16 || vw > 4096 || vh > 4096) {
    why = "bad scrcpy video header";
    return 1;
  }
  int in_pipe[2], out_pipe[2];
  if (pipe(in_pipe) != 0) { why = "pipe failed"; return 1; }
  if (pipe(out_pipe) != 0) { close(in_pipe[0]); close(in_pipe[1]); why = "pipe failed"; return 1; }
  sl::DecoderSlot decoder_slot;
  if (!decoder_slot.acquire(g_decoder_budget, limit_active, limit_maximum)) {
    close(in_pipe[0]); close(in_pipe[1]); close(out_pipe[0]); close(out_pipe[1]);
    why = "decoder limit reached";
    return 2;
  }
  const char* threads_env = getenv("SL_FFMPEG_THREADS");
  std::string threads = (threads_env && *threads_env) ? threads_env : "auto";
  if (threads != "1" && threads != "2" && threads != "auto") threads = "auto";
  const char* thread_count = threads == "auto" ? "0" : threads.c_str();
  const std::string ffmpeg_log = I->run_dir() + "/ffmpeg.log";
  rotate_log_file(ffmpeg_log);
  pid_t pid = fork();
  if (pid < 0) {
    close(in_pipe[0]); close(in_pipe[1]); close(out_pipe[0]); close(out_pipe[1]);
    why = "fork failed";
    return 1;
  }
  if (pid == 0) {
    dup2(in_pipe[0], STDIN_FILENO);
    dup2(out_pipe[1], STDOUT_FILENO);
    close(in_pipe[0]); close(in_pipe[1]); close(out_pipe[0]); close(out_pipe[1]);
    int lf = open(ffmpeg_log.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (lf >= 0) { dup2(lf, STDERR_FILENO); close(lf); }
    // Do not pass "-fflags nobuffer" here: with the raw h264 demuxer on
    // ffmpeg 7.x it drops the stream before the first decoded frame.
    if (decode_mode == "vaapi") {
      execlp("ffmpeg", "ffmpeg", "-hide_banner", "-loglevel", "error",
             "-flags", "low_delay", "-probesize", "32", "-analyzeduration", "0", "-threads", thread_count,
             "-f", "h264", "-hwaccel", "vaapi", "-hwaccel_device", "/dev/dri/renderD128",
             "-hwaccel_output_format", "vaapi", "-i", "pipe:0",
             "-vf", "hwdownload,format=nv12,format=rgba", "-fps_mode", "passthrough",
             "-f", "rawvideo", "-pix_fmt", "rgba", "-flush_packets", "1", "pipe:1", (char*)nullptr);
    } else {
      execlp("ffmpeg", "ffmpeg", "-hide_banner", "-loglevel", "error",
             "-flags", "low_delay", "-probesize", "32", "-analyzeduration", "0", "-threads", thread_count,
             "-f", "h264", "-i", "pipe:0", "-fps_mode", "passthrough",
             "-f", "rawvideo", "-pix_fmt", "rgba", "-flush_packets", "1", "pipe:1", (char*)nullptr);
    }
    _exit(127);
  }
  close(in_pipe[0]);
  close(out_pipe[1]);
  const std::string pid_path = I->run_dir() + "/ffmpeg.pid";
  int pid_fd = open(pid_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (pid_fd >= 0) {
    dprintf(pid_fd, "%d\n", (int)pid);
    close(pid_fd);
  }
  std::atomic<bool> stop_writer{false};
  std::atomic<bool> writer_done{false};
  std::atomic<unsigned long long> packet_count{0};
  std::atomic<unsigned long long> encoded_bytes{0};
  StreamWriterCtx ctx{I, in_pipe[1], &stop_writer};
  std::thread writer([&ctx, &writer_done, &packet_count, &encoded_bytes]() {
    stream_writer(ctx, packet_count, encoded_bytes);
    writer_done = true;
  });

  size_t frame_size = (size_t)vw * (size_t)vh * 4;
  std::vector<unsigned char> frame_buf(frame_size);
  size_t got = 0;
  int64_t first_deadline = wall_ms() + 8000;
  int64_t last_ms = 0;
  // A stream that keeps the loop alive without a frame used to leave no trace:
  // boot check 193 ended with frame_seq frozen at 99 and no log line, so there
  // was no way to tell a stalled guest encoder from a blocked daemon thread.
  // Now one line marks where a stall starts and one marks where frames come
  // back, so the log shows how long each pause was instead of a repeating line.
  int64_t idle_log_ms = wall_ms();
  const int64_t stats_t0 = idle_log_ms;
  int64_t stall_logged_ms = 0;  // time of the last frame before a logged stall
  unsigned long long decoded_frames = 0;
  int64_t first_frame_ms = 0;
  bool first = true;
  bool child_reaped = false;
  int child_status = 0;
  why.clear();
  while (I->running && I->display_on) {
    pid_t waited = waitpid(pid, &child_status, WNOHANG);
    if (waited == pid) {
      child_reaped = true;
      if (WIFEXITED(child_status)) why = "ffmpeg decoder exited (status " + std::to_string(WEXITSTATUS(child_status)) + ")";
      else if (WIFSIGNALED(child_status)) why = "ffmpeg decoder exited (signal " + std::to_string(WTERMSIG(child_status)) + ")";
      else why = "ffmpeg decoder exited";
      break;
    }
    struct pollfd pf{out_pipe[0], POLLIN, 0};
    int pr = poll(&pf, 1, 100);
    if (pr < 0) {
      if (errno == EINTR) continue;
      why = "poll failed";
      break;
    }
    if (pr == 0) {
      if (first && wall_ms() > first_deadline) { why = "no decoded frames"; break; }
      if (!first) {
        // A guest without KVM can take many seconds per frame. Wait four
        // frame intervals (5 to 30 s) before we call the stream dead.
        int64_t limit = 5000;
        if (I->avg_frame_ms > 0) limit = (int64_t)(I->avg_frame_ms * 4.0);
        if (limit < 5000) limit = 5000;
        if (limit > 30000) limit = 30000;
        if (wall_ms() - last_ms > limit) { why = "scrcpy video stream stalled"; break; }
        if (stall_logged_ms == 0 && wall_ms() - last_ms > 500) {
          stall_logged_ms = last_ms;
          logmsg("[" + I->id + "] stream stalled: no decoded frame for " +
                 std::to_string((long)(wall_ms() - last_ms)) + " ms (frame_seq=" +
                 std::to_string((unsigned long long)I->fseq) + " avg_frame_ms=" +
                 std::to_string((long)I->avg_frame_ms) + ")");
        }
      }
      continue;
    }
    if (pf.revents & (POLLERR | POLLNVAL)) { why = "decoder pipe error"; break; }
    ssize_t k = read(out_pipe[0], frame_buf.data() + got, frame_size - got);
    if (k < 0) {
      if (errno == EINTR) continue;
      why = "decoder read error";
      break;
    }
    if (k == 0) {
      why = first ? "ffmpeg decoder exited before first frame" : "ffmpeg decoder exited";
      break;
    }
    got += (size_t)k;
    if (got < frame_size) continue;
    got = 0;
    int64_t now = wall_ms();
    if (stall_logged_ms != 0) {
      logmsg("[" + I->id + "] stream resumed after " + std::to_string((long)(now - stall_logged_ms)) +
             " ms (frame_seq=" + std::to_string((unsigned long long)I->fseq) + ")");
      stall_logged_ms = 0;
      idle_log_ms = now;
    }
    {
      std::lock_guard<std::mutex> lk(I->frame_mu);
      I->rgba.swap(frame_buf);
      I->fw = vw; I->fh = vh; I->fseq++;
      if (!first) {
        double dt = (double)(now - last_ms);
        if (dt <= 0) dt = 1;
        I->frame_ms.push_back(dt);
        if (I->frame_ms.size() > 90) I->frame_ms.erase(I->frame_ms.begin());
        double sum = 0; for (double v : I->frame_ms) sum += v;
        I->avg_frame_ms = sum / I->frame_ms.size();
        std::vector<double> sorted = I->frame_ms;
        std::sort(sorted.begin(), sorted.end());
        I->p95_frame_ms = sorted[(size_t)(sorted.size() * 0.95) >= sorted.size() ? sorted.size() - 1 : (size_t)(sorted.size() * 0.95)];
        I->fps = I->avg_frame_ms > 0 ? 1000.0 / I->avg_frame_ms : 0;
      }
      I->last_frame_wall = now;
    }
    decoded_frames++;
    frame_shm_publish(I, I->rgba.data(), vw, vh);
    frame_buf.resize(frame_size);
    last_ms = now;
    if (first_frame_ms == 0) first_frame_ms = now;
    healthy_ms = now - first_frame_ms;
    if (first) {
      first = false;
      set_display_error(I, "");
      set_display_path(I, "stream");
      set_decode_mode(I, decode_mode);
      logmsg("[" + I->id + "] display path: stream (scrcpy video + ffmpeg h264, " +
             decode_mode + ", " + std::to_string(vw) + "x" + std::to_string(vh) + ")");
    }
  }
  const bool stopped = !I->running || !I->display_on;
  // Count both ends of the pipeline over the whole session. The guest side is
  // what scrcpy encoded (its packets); the daemon side is what ffmpeg decoded
  // into full frames. If packets stay near the guest gfxinfo rate but decoded
  // frames fall behind, the loss is here in the decode loop, not in the guest.
  {
    const int64_t stats_ms = wall_ms() - stats_t0;
    logmsg("[" + I->id + "] stream stats: " + std::to_string(packet_count.load()) +
           " encoded packets, " + std::to_string(encoded_bytes.load()) + " bytes, " +
           std::to_string(decoded_frames) + " decoded frames in " +
           std::to_string((long)stats_ms) + " ms");
  }
  // Say why this stream loop ended, before any cleanup: boot check 196 lost its
  // picture with no restart line, so the last thing the log held was a "stream
  // idle" line. This line always follows the loop.
  if (!stopped) {
    logmsg("[" + I->id + "] stream loop ended: " +
           (why.empty() ? std::string("no reason given") : why) +
           " (frame_seq=" + std::to_string((unsigned long long)I->fseq) +
           ", avg_frame_ms=" + std::to_string((long)I->avg_frame_ms) + ")");
  }
  // Teardown of the decoder. Run 199 proved that a graceful stop does not work
  // here: closing the pipes and sending SIGTERM still left ffmpeg alive for
  // the full 5 s wait, and the log paid a SIGKILL. Two reasons. The daemon
  // ignores SIGPIPE, and a child inherits that across exec, so ffmpeg gets
  // EPIPE instead of dying when it writes to the closed frame pipe. And the
  // video writer thread may sit in write() on the stdin pipe, which keeps the
  // write end open, so ffmpeg never sees the end of its input. A decoder at
  // stop has nothing to save: its frames are thrown away. So kill it first,
  // then close the pipes. Its blocked write fails at once, the writer thread
  // returns, and the stop takes milliseconds instead of 6.5 seconds.
  const int64_t stop_t0 = wall_ms();
  stop_writer = true;
  if (!child_reaped) kill(pid, SIGKILL);
  close(in_pipe[1]);
  close(out_pipe[0]);
  for (int i = 0; i < 100 && !writer_done.load(); ++i) usleep(10 * 1000);
  if (writer_done.load()) {
    if (writer.joinable()) writer.join();
  } else {
    logmsg("[" + I->id + "] stream cleanup: the video writer is still blocked after 1 s; leaving it behind");
    if (writer.joinable()) writer.detach();
  }
  for (int i = 0; !child_reaped && i < 100; ++i) {
    pid_t w = waitpid(pid, &child_status, WNOHANG);
    if (w == pid) {
      child_reaped = true;
      if (!stopped) {
        if (WIFEXITED(child_status)) why = "ffmpeg decoder exited (status " + std::to_string(WEXITSTATUS(child_status)) + ")";
        else if (WIFSIGNALED(child_status)) why = "ffmpeg decoder exited (signal " + std::to_string(WTERMSIG(child_status)) + ")";
        else why = "ffmpeg decoder exited";
      }
      break;
    }
    if (w < 0 && errno != EINTR) { child_reaped = true; break; }
    usleep(10 * 1000);
  }
  if (!child_reaped) {
    // SIGKILL cannot be caught, so this means the kernel could not reap it at
    // all. Leave the pid file alone and say so.
    logmsg("[" + I->id + "] stream cleanup: ffmpeg was not reaped after SIGKILL");
  } else if (stopped) {
    logmsg("[" + I->id + "] stream cleanup: decoder stopped in " +
           std::to_string((long)(wall_ms() - stop_t0)) + " ms");
  }
  bool pid_ok = false;
  std::string recorded_pid = read_file(pid_path, &pid_ok);
  if (pid_ok && trim(recorded_pid) == std::to_string((int)pid)) unlink(pid_path.c_str());
  if (stopped) return 0;
  if (why.empty()) why = "stream stopped unexpectedly";
  return 1;
}

// Store one RGBA frame and update the frame timing numbers.
static void store_frame(Instance* I, const unsigned char* rgba, int w, int h, int64_t dt) {
  std::lock_guard<std::mutex> lk(I->frame_mu);
  I->rgba.assign(rgba, rgba + (long)((size_t)w * h * 4));
  I->fw = w; I->fh = h; I->fseq++;
  frame_shm_publish(I, I->rgba.data(), w, h);
  I->frame_ms.push_back((double)dt);
  if (I->frame_ms.size() > 90) I->frame_ms.erase(I->frame_ms.begin());
  double sum = 0; for (double v : I->frame_ms) sum += v;
  I->avg_frame_ms = sum / I->frame_ms.size();
  std::vector<double> sorted = I->frame_ms;
  std::sort(sorted.begin(), sorted.end());
  I->p95_frame_ms = sorted[(size_t)(sorted.size() * 0.95) >= sorted.size() ? sorted.size() - 1 : (size_t)(sorted.size() * 0.95)];
  I->fps = I->avg_frame_ms > 0 ? 1000.0 / I->avg_frame_ms : 0;
  I->last_frame_wall = wall_ms();
}

// Minimal RFB (VNC) client for the software display path. QEMU serves the
// frame buffer over VNC, and reading it does not take the QEMU main loop lock,
// so the guest keeps running while frames are captured.
struct RfbClient {
  int fd = -1;
  int width = 0, height = 0;
  std::vector<uint8_t> fb;  // persistent BGRX (little-endian XRGB) frame buffer

  ~RfbClient() { close_conn(); }
  void close_conn() { if (fd >= 0) { close(fd); fd = -1; } }

  static uint16_t be16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
  static uint32_t be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
  }
  static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v & 0xff); }
  static void put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
  }

  bool read_exact(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    size_t got = 0;
    while (got < n) {
      ssize_t k = recv(fd, p + got, n - got, 0);
      if (k > 0) { got += (size_t)k; continue; }
      if (k < 0 && errno == EINTR) continue;
      return false;
    }
    return true;
  }
  bool write_exact(const void* src, size_t n) {
    const uint8_t* p = (const uint8_t*)src;
    size_t sent = 0;
    while (sent < n) {
      ssize_t k = send(fd, p + sent, n - sent, MSG_NOSIGNAL);
      if (k > 0) { sent += (size_t)k; continue; }
      if (k < 0 && errno == EINTR) continue;
      return false;
    }
    return true;
  }
  bool connect_to(int port) {
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct timeval tv;
    tv.tv_sec = 5; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((uint16_t)port);
    if (connect(fd, (struct sockaddr*)&sa, sizeof(sa)) != 0) { close_conn(); return false; }
    return true;
  }
  bool handshake() {
    char ver[12];
    if (!read_exact(ver, 12)) return false;
    if (memcmp(ver, "RFB ", 4) != 0) return false;
    const char ours[] = "RFB 003.008\n";
    if (!write_exact(ours, 12)) return false;
    uint8_t nsec = 0;
    if (!read_exact(&nsec, 1) || nsec == 0) return false;
    std::vector<uint8_t> sec(nsec);
    if (!read_exact(sec.data(), sec.size())) return false;
    bool has_none = false;
    for (uint8_t t : sec) if (t == 1) has_none = true;
    if (!has_none) return false;
    uint8_t chosen = 1;  // security type None
    if (!write_exact(&chosen, 1)) return false;
    uint8_t res[4];
    if (!read_exact(res, 4)) return false;
    if (be32(res) != 0) return false;
    uint8_t shared = 1;  // ClientInit: shared=1
    if (!write_exact(&shared, 1)) return false;
    uint8_t si[24];  // ServerInit: width, height, pixel format, name length
    if (!read_exact(si, sizeof(si))) return false;
    width = be16(si);
    height = be16(si + 2);
    uint32_t name_len = be32(si + 20);
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) return false;
    uint8_t namebuf[4096];
    while (name_len > 0) {
      uint32_t chunk = std::min<uint32_t>(name_len, (uint32_t)sizeof(namebuf));
      if (!read_exact(namebuf, chunk)) return false;
      name_len -= chunk;
    }
    // SetPixelFormat: 32 bpp, depth 24, little-endian, true colour,
    // red shift 16 / green shift 8 / blue shift 0 -> BGRX bytes.
    uint8_t spf[20];
    memset(spf, 0, sizeof(spf));
    spf[0] = 0; spf[4] = 32; spf[5] = 24; spf[6] = 0; spf[7] = 1;
    put16(spf + 8, 255); put16(spf + 10, 255); put16(spf + 12, 255);
    // The three shifts are single bytes, not 16-bit fields.
    spf[14] = 16;  // red shift
    spf[15] = 8;   // green shift
    spf[16] = 0;   // blue shift
    if (!write_exact(spf, sizeof(spf))) return false;
    // SetEncodings: Raw only (encoding 0).
    uint8_t se[8];
    se[0] = 2; se[1] = 0; put16(se + 2, 1); put32(se + 4, 0);
    if (!write_exact(se, sizeof(se))) return false;
    fb.assign((size_t)width * (size_t)height * 4, 0);
    return true;
  }
  bool send_update_request(bool incremental) {
    uint8_t req[10];
    req[0] = 3; req[1] = incremental ? 1 : 0;
    put16(req + 2, 0); put16(req + 4, 0);
    put16(req + 6, (uint16_t)width); put16(req + 8, (uint16_t)height);
    return write_exact(req, sizeof(req));
  }
  static bool skip_bytes(int sfd, uint32_t n) {
    uint8_t buf[4096];
    while (n > 0) {
      uint32_t chunk = std::min<uint32_t>(n, (uint32_t)sizeof(buf));
      size_t got = 0;
      while (got < chunk) {
        ssize_t k = recv(sfd, buf + got, chunk - got, 0);
        if (k > 0) got += (size_t)k;
        else if (k < 0 && errno == EINTR) continue;
        else return false;
      }
      n -= chunk;
    }
    return true;
  }
  // Send one FramebufferUpdateRequest and read server messages until one
  // update arrives or wait_ms passes. Returns 1 and sets *got_frame when
  // pixels changed, 0 on timeout/no new frame, -1 on a protocol/socket error.
  int update(bool incremental, int wait_ms, bool* got_frame) {
    *got_frame = false;
    if (!send_update_request(incremental)) return -1;
    int64_t deadline = now_ms() + wait_ms;
    while (true) {
      int64_t remain = deadline - now_ms();
      if (remain < 0) remain = 0;
      struct pollfd pf{fd, POLLIN, 0};
      int pr = poll(&pf, 1, (int)remain);
      if (pr == 0) return 0;
      if (pr < 0) { if (errno == EINTR) continue; return -1; }
      uint8_t type = 0;
      if (!read_exact(&type, 1)) return -1;
      if (type == 0) {  // FramebufferUpdate
        uint8_t hdr[3];
        if (!read_exact(hdr, 3)) return -1;
        uint16_t nrects = be16(hdr + 1);
        bool changed = false;
        for (uint16_t i = 0; i < nrects; ++i) {
          uint8_t rh[12];
          if (!read_exact(rh, 12)) return -1;
          int x = be16(rh), y = be16(rh + 2);
          int w = be16(rh + 4), h = be16(rh + 6);
          int32_t enc = (int32_t)be32(rh + 8);
          if (enc == 0) {  // Raw
            if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > width || y + h > height) return -1;
            std::vector<uint8_t> line((size_t)w * 4);
            for (int row = 0; row < h; ++row) {
              if (!read_exact(line.data(), line.size())) return -1;
              memcpy(&fb[((size_t)(y + row) * (size_t)width + (size_t)x) * 4],
                     line.data(), line.size());
            }
            changed = true;
          } else if (enc == 1) {  // CopyRect: skip payload safely
            uint8_t cr[4];
            if (!read_exact(cr, 4)) return -1;
          } else if (enc == -224) {  // LastRect pseudo-encoding
            break;
          } else if (enc == -223) {  // DesktopSize pseudo-encoding: no payload
          } else {
            return -1;  // unsupported encoding: let the caller fall back
          }
        }
        if (changed) *got_frame = true;
        return 1;
      } else if (type == 1) {  // SetColourMapEntries
        uint8_t cm[5];
        if (!read_exact(cm, 5)) return -1;
        if (!skip_bytes(fd, (uint32_t)be16(cm + 3) * 6)) return -1;
      } else if (type == 2) {  // Bell
      } else if (type == 3) {  // ServerCutText
        uint8_t ct[7];
        if (!read_exact(ct, 7)) return -1;
        if (!skip_bytes(fd, be32(ct + 3))) return -1;
      } else {
        return -1;
      }
    }
  }
  void to_rgba(std::vector<unsigned char>& out) const {
    size_t n = (size_t)width * (size_t)height;
    out.resize(n * 4);
    for (size_t i = 0; i < n; ++i) {
      const uint8_t* p = &fb[i * 4];
      out[i * 4 + 0] = p[2];  // R
      out[i * 4 + 1] = p[1];  // G
      out[i * 4 + 2] = p[0];  // B
      out[i * 4 + 3] = 255;
    }
  }
};

// Read the guest framebuffer straight from QEMU over its QMP socket. This skips
// the slow in-guest `screencap` round trip on software hosts.
static bool capture_screendump(Instance* I) {
  const std::string sock_path = I->run_dir() + "/qmp.sock";
  const std::string out = I->run_dir() + "/screen.ppm";
  int64_t t0 = now_ms();
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) return false;
  struct sockaddr_un sa;
  memset(&sa, 0, sizeof(sa));
  sa.sun_family = AF_UNIX;
  snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sock_path.c_str());
  struct timeval tv { 3, 0 };
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  bool ok = connect(fd, (struct sockaddr*)&sa, sizeof(sa)) == 0;
  auto send_line = [&](const std::string& s) {
    return ok && send(fd, s.data(), s.size(), 0) == (ssize_t)s.size();
  };
  auto wait_for = [&](const char* needle) {
    std::string buf;
    char chunk[4096];
    while (buf.find(needle) == std::string::npos) {
      ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
      if (n <= 0) return false;
      buf.append(chunk, (size_t)n);
      if (buf.size() > (1 << 20)) return false;
    }
    return buf.find("\"error\"") == std::string::npos;
  };
  if (ok) {
    char greet[4096];
    recv(fd, greet, sizeof(greet), 0);  // greeting
    ok = send_line("{\"execute\":\"qmp_capabilities\"}\n") && wait_for("\"return\"");
  }
  if (ok) {
    unlink(out.c_str());
    ok = send_line("{\"execute\":\"screendump\",\"arguments\":{\"filename\":\"" + out + "\"}}\n") &&
         wait_for("\"return\"");
  }
  close(fd);
  if (!ok) return false;
  bool rok = false;
  std::string ppm = read_file(out, &rok);
  if (!rok || ppm.size() < 16 || ppm.compare(0, 2, "P6") != 0) return false;
  size_t pos = 2;
  long vals[3] = { 0, 0, 0 };
  for (int i = 0; i < 3; ++i) {
    while (pos < ppm.size() && (isspace((unsigned char)ppm[pos]) || ppm[pos] == '#')) {
      if (ppm[pos] == '#') { while (pos < ppm.size() && ppm[pos] != '\n') ++pos; }
      else ++pos;
    }
    if (pos >= ppm.size() || !isdigit((unsigned char)ppm[pos])) return false;
    long v = 0;
    while (pos < ppm.size() && isdigit((unsigned char)ppm[pos])) { v = v * 10 + (ppm[pos] - '0'); ++pos; }
    vals[i] = v;
  }
  if (pos >= ppm.size() || !isspace((unsigned char)ppm[pos])) return false;
  ++pos;  // the single whitespace byte after maxval
  int w = (int)vals[0], h = (int)vals[1];
  if (vals[2] != 255 || w <= 0 || h <= 0 || w > 4096 || h > 4096 ||
      ppm.size() < pos + (size_t)w * h * 3) return false;
  size_t n = (size_t)w * h;
  std::vector<unsigned char> rgba(n * 4);
  const unsigned char* src = (const unsigned char*)ppm.data() + pos;
  for (size_t i = 0; i < n; ++i) {
    rgba[i * 4 + 0] = src[i * 3 + 0];
    rgba[i * 4 + 1] = src[i * 3 + 1];
    rgba[i * 4 + 2] = src[i * 3 + 2];
    rgba[i * 4 + 3] = 255;
  }
  store_frame(I, rgba.data(), w, h, now_ms() - t0);
  return true;
}

static bool vnc_frame_loop(Instance* I, int fps) {
  int port = I->vnc_port;
  if (port <= 0) {
    std::string recorded = trim(read_file(I->run_dir() + "/vnc.port"));
    port = atoi(recorded.c_str());
  }
  if (port <= 0) {
    logmsg("[" + I->id + "] display source vnc unavailable: no VNC port recorded");
    return false;
  }
  int64_t t_start = now_ms();
  RfbClient c;
  if (!c.connect_to(port)) {
    logmsg("[" + I->id + "] display source vnc unavailable: cannot connect to 127.0.0.1:" +
           std::to_string(port));
    return false;
  }
  if (!c.handshake()) {
    logmsg("[" + I->id + "] display source vnc unavailable: handshake failed");
    return false;
  }
  const int fps_v = std::max(1, fps);
  const int64_t interval_ms = 1000 / fps_v;
  bool first = true, logged = false;
  int64_t last_slow_log = 0;
  while (I->running && I->display_on) {
    int64_t t0 = now_ms();
    bool got = false;
    int r = c.update(!first, (int)interval_ms, &got);
    if (r < 0) {
      logmsg("[" + I->id + "] vnc display error; falling back to qemu screendump");
      return false;
    }
    if (!got) {
      int64_t wait_ms = interval_ms - (now_ms() - t0);
      if (wait_ms > 0) usleep((useconds_t)(wait_ms * 1000));
      continue;
    }
    int64_t now = now_ms();
    int64_t took = now - t0;
    std::vector<unsigned char> rgba;
    c.to_rgba(rgba);
    // Separate the wait for QEMU's VNC refresh from our own pixel conversion, so
    // the log says which one costs the time. store_frame keeps `took` (time to
    // get the frame) as before, so the instance fps stats do not change.
    int64_t convert_ms = now_ms() - now;
    store_frame(I, rgba.data(), c.width, c.height, took);
    if (!logged) {
      logged = true;
      logmsg("[" + I->id + "] display source: vnc (" + std::to_string(fps_v) +
             "fps, first frame " + std::to_string(now - t_start) + " ms)");
    } else if (took > 150 && now - last_slow_log > 30000) {
      last_slow_log = now;
      logmsg("[" + I->id + "] slow vnc frame: " + std::to_string(took + convert_ms) +
             " ms (wait " + std::to_string(took) + " ms, convert " +
             std::to_string(convert_ms) + " ms)");
    }
    first = false;
    int64_t wait_ms = interval_ms - (now_ms() - t0);
    for (int64_t slept = 0; wait_ms > 0 && I->running && I->display_on && slept < wait_ms; slept += 50) {
      usleep((useconds_t)(std::min<int64_t>(50, wait_ms - slept) * 1000));
    }
  }
  return true;
}

static bool capture_screencap(Instance* I) {
  bool ok = false;
  int64_t t0 = now_ms();
  std::string raw = I->adb.exec_out("screencap", 90000, &ok);
  int64_t dt = now_ms() - t0;
  if (!ok || raw.size() < 16) return false;
  uint32_t w, h, fmt;
  memcpy(&w, raw.data(), 4); memcpy(&h, raw.data() + 4, 4); memcpy(&fmt, raw.data() + 8, 4);
  size_t need = 16 + (size_t)w * h * 4;
  if (w == 0 || h == 0 || w > 4096 || h > 4096 || raw.size() < need || (fmt != 1 && fmt != 2)) return false;
  store_frame(I, (const unsigned char*)raw.data() + 16, (int)w, (int)h, dt);
  return true;
}

static void screencap_loop(Instance* I) {
  // A QMP screendump runs inside the QEMU main loop and holds the guest (and
  // the BQL) while it copies the whole framebuffer. On a software host (TCG)
  // the vCPUs need that lock to run, so dumping too often starves the guest:
  // in boot checks 58, 59, 60 and 61 adbd dropped right after the first dump
  // and never came back, even after the adb server restart. So: hold the dump
  // busy at most 25% of the time (sleep 3x what the dump took), keep the frame
  // rate low, and log what a dump costs so the next run shows it.
  int dump_fps = 5;
  if (const char* e = getenv("SL_DUMP_FPS")) {
    int v = atoi(e);
    if (v == 0) {
      // Test switch: take no frames at all, so a boot check can show whether
      // the frame reads themselves are what knocks adbd over on a software host.
      logmsg("[" + I->id + "] frame capture disabled (SL_DUMP_FPS=0)");
      while (I->running && I->display_on) sleep(1);
      return;
    }
    if (v >= 1 && v <= 60) dump_fps = v;
  }
  // Frame source selection: vnc | screendump | adb. Explicit SL_FRAME_SOURCE
  // wins; otherwise keep the old screendump default, except on a software host
  // (no KVM) with frames enabled where VNC is preferred.
  std::string source = "screendump";
  bool explicit_source = false;
  if (const char* e = getenv("SL_FRAME_SOURCE")) {
    std::string s = lower(trim(e));
    if (!s.empty()) {
      if (s == "vnc" || s == "screendump" || s == "adb") {
        source = s;
        explicit_source = true;
      } else {
        logmsg("[" + I->id + "] unknown SL_FRAME_SOURCE '" + s + "'; using default");
      }
    }
  }
  if (!explicit_source && I->accel_used == "tcg" && dump_fps > 0) source = "vnc";
  if (source == "vnc") {
    if (vnc_frame_loop(I, dump_fps)) return;
    logmsg("[" + I->id + "] vnc display not available; using qemu screendump");
    source = "screendump";
  }
  if (source == "adb") {
    while (I->running && I->display_on) {
      if (!capture_screencap(I)) usleep(700 * 1000);
    }
    return;
  }
  bool use_dump = true;
  bool dump_logged = false;
  const int64_t dump_interval_ms = 1000 / dump_fps;
  int64_t last_took = 0;
  int64_t last_slow_log = 0;
  int dump_fails = 0;
  while (I->running && I->display_on) {
    if (use_dump) {
      int64_t t0 = now_ms();
      if (capture_screendump(I)) {
        dump_fails = 0;
        last_took = now_ms() - t0;
        if (!dump_logged) {
          dump_logged = true;
          logmsg("[" + I->id + "] display source: qemu screendump (framebuffer read on the host, " +
                 std::to_string(dump_fps) + " fps, first dump " + std::to_string(last_took) + " ms)");
        } else if (last_took > 150 && now_ms() - last_slow_log > 30000) {
          last_slow_log = now_ms();
          logmsg("[" + I->id + "] slow screendump: " + std::to_string(last_took) + " ms");
        }
        // Let the guest run at least 3x longer than the dump took.
        int64_t wait_ms = std::max(dump_interval_ms - last_took, last_took * 3);
        if (wait_ms > 0) usleep((useconds_t)(std::min<int64_t>(wait_ms, 5000) * 1000));
        continue;
      }
      if (++dump_fails < 3) {
        usleep(1500 * 1000);
        continue;
      }
      use_dump = false;
      logmsg("[" + I->id + "] qemu screendump not available; using adb screencap");
    }
    if (!capture_screencap(I)) usleep(700 * 1000);
  }
}

static void display_flow(Instance* I) {
  I->disp_tid = (long)gettid();
  const char* env = getenv("SL_DISPLAY");
  std::string env_pref = (env && *env) ? std::string(env) : std::string();
  bool explicit_pref = !env_pref.empty();
  if (env_pref == "vnc") {
    int dump_fps = 5;
    bool frames_off = false;
    if (const char* e = getenv("SL_DUMP_FPS")) {
      int v = atoi(e);
      if (v == 0) frames_off = true;
      else if (v >= 1 && v <= 60) dump_fps = v;
    }
    set_display_path(I, "vnc");
    set_decode_mode(I, "none");
    logmsg("[" + I->id + "] display path: vnc (SL_DISPLAY=vnc, " +
           std::to_string(dump_fps) + " fps)");
    if (frames_off) {
      logmsg("[" + I->id + "] frame capture disabled (SL_DUMP_FPS=0)");
      while (I->running && I->display_on) sleep(1);
      return;
    }
    if (vnc_frame_loop(I, dump_fps)) return;
    logmsg("[" + I->id + "] vnc display unavailable; falling back to default display path");
    set_display_path(I, "none");
    explicit_pref = false;
    env_pref.clear();
  }
  std::string pref = explicit_pref ? env_pref : "stream";
  // Without KVM the guest is too slow to encode a video stream: the scrcpy stream
  // stalls within seconds, and the jar re-push on restart wedges the adb link for
  // the rest of the run. Read frames from the QEMU framebuffer instead.
  if (!explicit_pref && I->accel_used == "tcg") pref = "screencap";
  bool decoder_limit_logged = false;
  auto log_decoder_limit = [&](int active, int maximum) {
    if (decoder_limit_logged) return;
    decoder_limit_logged = true;
    logmsg("[" + I->id + "] " + sl::decoder_limit_message(active, maximum));
  };
  if (pref != "screencap") {
    std::string why;
    if (I->input.mode != "scrcpy") {
      why = "input channel is " + I->input.mode;
    } else if (!have_ffmpeg()) {
      why = "ffmpeg not found in PATH";
    } else {
      // Put one screencap frame on screen first so the viewer never starts black
      // while ffmpeg probes the H.264 stream.
      if (!capture_screencap(I)) usleep(100 * 1000);
      const char* decode_env = getenv("SL_DECODE");
      std::string decode_pref = (decode_env && *decode_env) ? decode_env : "auto";
      // Auto uses the software decoder: it measured faster than VAAPI on the
      // test laptop. VAAPI is used only when SL_DECODE=vaapi asks for it.
      if (decode_pref != "software" && decode_pref != "vaapi") decode_pref = "software";
      bool try_vaapi = decode_pref == "vaapi" && have_vaapi();
      std::string stream_mode = try_vaapi ? "vaapi" : "software";
      int64_t healthy_ms = 0;
      int limit_active = 0, limit_maximum = 0;
      int r = stream_loop(I, why, stream_mode, healthy_ms, limit_active, limit_maximum);
      if (r == 2) {
        log_decoder_limit(limit_active, limit_maximum);
        why = "decoder limit reached";
      }
      if (r == 0) return;
      if (r != 2 && try_vaapi && I->running && I->display_on) {
        logmsg("[" + I->id + "] VAAPI decode failed (" + why + "); switching to software decode");
        why = "VAAPI decode failed (" + why + ")";
        stream_mode = "software";
      }
      int restart_attempts = 0;
      while (r != 2 && I->running && I->display_on && restart_attempts < 2) {
        if (healthy_ms >= 30000) restart_attempts = 0;
        const int delay_s = 1 << restart_attempts;
        ++restart_attempts;
        set_display_error(I, why);
        count_display_restart(I);
        logmsg("[" + I->id + "] display stream failed: " + why + "; restarting (" +
               std::to_string(restart_attempts) + "/2) in " + std::to_string(delay_s) + "s");
        for (int i = 0; i < delay_s * 10 && I->running && I->display_on; ++i) usleep(100 * 1000);
        if (!I->running || !I->display_on) return;
        bool input_ready = false;
        std::string input_error;
        {
          std::lock_guard<std::mutex> lk(I->input_mu);
          I->input.init(I->adb, g_home + "/system/scrcpy-server.jar", I->scrcpy_port,
                        I->width, I->height, I->run_dir() + "/scrcpy.log");
          input_ready = I->input.mode == "scrcpy";
          input_error = I->input.last_error;
        }
        if (!input_ready) {
          why = "could not restart scrcpy: " + input_error;
          healthy_ms = 0;
          continue;
        }
        r = stream_loop(I, why, stream_mode, healthy_ms, limit_active, limit_maximum);
        if (r == 2) {
          log_decoder_limit(limit_active, limit_maximum);
          why = "decoder limit reached";
        }
        if (r == 0) return;
      }
      if (!I->running || !I->display_on) return;
      set_display_error(I, why);
    }
    if (!why.empty()) set_display_error(I, why);
    logmsg("[" + I->id + "] display stream unavailable (" + why + "); falling back to screencap");
  }
  set_display_path(I, "screencap");
  set_decode_mode(I, "none");
  logmsg("[" + I->id + "] display path: screencap" +
         (explicit_pref ? std::string(" (SL_DISPLAY=screencap)") :
          I->accel_used == "tcg" ? std::string(" (software host, no video stream)") :
                                   std::string(" (fallback)")));
  screencap_loop(I);
}

// One line with every thread of this process, its kernel state letter and its
// wait channel. A display thread that stops publishing frames is then easy to
// tell apart from a daemon that stopped: the other threads keep their states.
static std::string thread_state_line() {
  DIR* d = opendir("/proc/self/task");
  if (!d) return "threads unknown";
  std::set<int> tids;
  while (struct dirent* e = readdir(d)) {
    if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
    tids.insert(atoi(e->d_name));
  }
  closedir(d);
  std::string out;
  for (int tid : tids) {
    const std::string base = "/proc/self/task/" + std::to_string(tid) + "/";
    char state = '?';
    {
      std::ifstream f(base + "stat");
      std::string line;
      if (std::getline(f, line)) {
        size_t rp = line.rfind(')');
        if (rp != std::string::npos && rp + 2 < line.size()) state = line[rp + 2];
      }
    }
    std::string wchan;
    {
      std::ifstream f(base + "wchan");
      std::getline(f, wchan);
    }
    if (!out.empty()) out += " ";
    out += std::to_string(tid) + ":" + state;
    if (!wchan.empty()) out += "(" + wchan + ")";
  }
  return out;
}

static void tick_flow(Instance* I) {
  int64_t last_wd_log = 0;
  while (I->running) {
    usleep(4 * 1000);
    std::vector<Action> acts;
    {
      std::lock_guard<std::mutex> lk(I->km_mu);
      I->km.tick(acts);
    }
    if (!acts.empty()) {
      std::lock_guard<std::mutex> lk(I->input_mu);
      for (auto& a : acts) I->input.send(a);
    }
    // Display watchdog: the viewer shows the last frame for ever when the
    // display thread goes quiet, and a silent thread left no log line in boot
    // check 193. This thread is separate, so it can report the freeze and the
    // state of every thread while the display thread is stuck.
    if (!I->display_on || I->last_frame_wall <= 0) continue;
    const int64_t now = wall_ms();
    const int64_t age = now - I->last_frame_wall;
    if (age < 15000 || now - last_wd_log < 15000) continue;
    last_wd_log = now;
    const long dtid = I->disp_tid.load();
    bool disp_alive = false;
    if (dtid > 0) disp_alive = exists("/proc/self/task/" + std::to_string(dtid));
    logmsg("[" + I->id + "] display watchdog: no new frame for " + std::to_string((long)(age / 1000)) +
           " s (frame_seq=" + std::to_string((unsigned long long)I->fseq) +
           ", display thread " + std::to_string(dtid) + (disp_alive ? " alive" : " gone") +
           ") " + thread_state_line());
  }
}

static void stop_instance(Instance* I) {
  bool was = I->running.exchange(false);
  I->stopping = true;
  I->display_on = false;
  if (I->backend == "waydroid" && I->boot_thr.joinable()) I->boot_thr.join();
  if (I->backend == "waydroid") {
    run({"waydroid", "session", "stop"}, 30000);
    run({"waydroid", "container", "stop"}, 30000);
  }
  if (I->qemu_pid > 0) {
    kill(I->qemu_pid, SIGTERM);
    kill(I->qemu_pid, SIGCONT);
  }
  if (I->boot_thr.joinable()) I->boot_thr.join();
  if (I->disp_thr.joinable()) I->disp_thr.join();
  if (I->tick_thr.joinable()) I->tick_thr.join();
  if (I->adb_thr.joinable()) I->adb_thr.join();
  frame_shm_clear(I);
  if (proc_alive(I->qemu_pid)) {
    sleep(1);
    kill(I->qemu_pid, SIGKILL);
  }
  if (!I->adb.serial.empty()) I->adb.disconnect(I->adb.serial);
  {
    std::lock_guard<std::mutex> lk(I->serial_mu);
    I->serial_ready = false;
    I->serial.close_fd();
  }
  std::lock_guard<std::mutex> lk(I->mu);
  I->qemu_pid = 0;
  I->state = "stopped";
  I->boot_progress = 0;
  I->display_path = "none";
  I->decode_mode = "none";
  I->display_error.clear();
  I->boot_completed = false;
  I->boot_error.clear();
  if (was) logmsg("[" + I->id + "] stopped");
}

static bool start_instance(Instance* I) {
  if (I->running) return true;
  // Reap threads from a previous run (offline/error state) before reusing them.
  I->stopping = true;
  if (I->boot_thr.joinable()) I->boot_thr.join();
  if (I->disp_thr.joinable()) I->disp_thr.join();
  if (I->tick_thr.joinable()) I->tick_thr.join();
  if (I->adb_thr.joinable()) I->adb_thr.join();
  if (I->backend != "waydroid" && !exists(g_home + "/system/sysdisk.img")) {
    std::lock_guard<std::mutex> lk(I->mu);
    I->state = "error";
    I->last_error = "system image missing. Run scripts/setup.sh first.";
    I->boot_error = I->last_error;
    I->boot_completed = false;
    I->boot_ms = 0;
    return false;
  }
  I->running = true;
  I->display_on = false;
  I->boot_completed = false;
  I->software_fallback = false;
  I->renderer_fallback_attempted = false;
  I->accel_fallback_attempted = false;
  I->plain_host_cpu = false;
  I->boot_retry_attempted = false;
  I->last_error.clear();
  I->start_ms = wall_ms();
  const int64_t boot_started = now_ms();
  const int64_t timeout_ms = boot_timeout_ms();
  I->boot_deadline_ms = timeout_ms > std::numeric_limits<int64_t>::max() - boot_started
                            ? std::numeric_limits<int64_t>::max()
                            : boot_started + timeout_ms;
  I->boot_ms = 0;
  I->frame_ms.clear();
  I->fps = 0; I->avg_frame_ms = 0; I->p95_frame_ms = 0; I->fseq = 0;
  I->load_keymap();
  {
    std::lock_guard<std::mutex> lk(I->mu);
    I->state = "starting";
    I->boot_progress = 5;
    I->boot_error.clear();
    I->renderer_used.clear();
    I->display_path = "none";
    I->decode_mode = "none";
    I->display_error.clear();
    I->display_restarts = 0;
    I->adb_recoveries = 0;
    I->adb_last_recovery_ms = 0;
    I->adb_last_recovery_ok = false;
    I->adb_last_recovery_path.clear();
    I->adb_link_seen = false;
  }
  I->stopping = false;
  if (I->backend == "waydroid") {
    I->boot_thr = std::thread([I]() { waydroid_flow(I); });
  } else {
    I->boot_thr = std::thread([I]() { boot_flow(I); });
    I->adb_thr = std::thread([I]() { adb_health_flow(I); });
  }
  return true;
}

// ---------------------------------------------------------------- manager state
static std::mutex g_mu;
static std::map<std::string, std::shared_ptr<Instance>> g_inst;
static int g_last_adb_port = 15557, g_last_scrcpy_port = 27183;
static std::atomic<int> g_reclaimed{0};

static pid_t pid_from_file(const std::string& path) {
  std::string text = trim(read_file(path));
  if (text.empty()) return 0;
  char* end = nullptr;
  long value = strtol(text.c_str(), &end, 10);
  if (end == text.c_str() || *end != '\0' || value <= 1 ||
      value > std::numeric_limits<pid_t>::max()) return 0;
  return (pid_t)value;
}

static void reclaim_instance_processes(const std::shared_ptr<Instance>& I) {
  const std::string rd = I->run_dir();
  pid_t qemu_pid = pid_from_file(rd + "/vm.pid");
  if (qemu_pid > 1 && proc_alive(qemu_pid) &&
      proc_exe_basename(qemu_pid) == "qemu-system-x86_64" &&
      process_mentions_instance_dir(qemu_pid, rd) && stop_stale_process(qemu_pid)) {
    ++g_reclaimed;
    logmsg("[" + I->id + "] reclaimed stale process " + std::to_string((int)qemu_pid));
  }

  pid_t ffmpeg_pid = pid_from_file(rd + "/ffmpeg.pid");
  if (ffmpeg_pid > 1 && proc_alive(ffmpeg_pid) &&
      proc_exe_basename(ffmpeg_pid) == "ffmpeg" && stop_stale_process(ffmpeg_pid)) {
    ++g_reclaimed;
    logmsg("[" + I->id + "] reclaimed stale process " + std::to_string((int)ffmpeg_pid));
  }

  for (auto f : {"qmp.sock", "serial.sock", "vm.pid", "ffmpeg.pid"}) unlink((rd + "/" + f).c_str());
  I->running = false;
  I->display_on = false;
  I->qemu_pid = 0;
  I->boot_completed = false;
  I->state = "stopped";
}

static void save_instances() {
  json arr = json::array();
  for (auto& kv : g_inst) arr.push_back(kv.second->config_json());
  write_file(g_home + "/instances.json", arr.dump(2));
}
static void load_instances() {
  bool ok = false;
  std::string s = read_file(g_home + "/instances.json", &ok);
  if (!ok) return;
  try {
    json arr = json::parse(s);
    for (auto& j : arr) {
      auto I = std::make_shared<Instance>();
      I->id = j.value("id", "");
      if (I->id.empty()) continue;
      I->name = j.value("name", I->id);
      I->backend = j.value("backend", "qemu");
      if (I->backend != "qemu" && I->backend != "waydroid") I->backend = "qemu";
      I->cpus = j.value("cpus", 2); I->mem_mb = j.value("mem_mb", 2048);
      I->width = j.value("width", 1024); I->height = j.value("height", 768); I->dpi = j.value("dpi", 160);
      I->renderer = j.value("renderer", "auto");
      I->adb_port = j.value("adb_port", 15557); I->scrcpy_port = j.value("scrcpy_port", 27183);
      I->keymap = j.value("keymap", "default"); I->autostart = j.value("autostart", false);
      if (j.contains("gps")) I->gps = j["gps"];
      I->adb.serial = I->serial_name();
      g_inst[I->id] = I;
      g_last_adb_port = std::max(g_last_adb_port, I->adb_port);
      g_last_scrcpy_port = std::max(g_last_scrcpy_port, I->scrcpy_port);
    }
  } catch (...) {}
}
static std::shared_ptr<Instance> get_inst(const std::string& id) {
  auto it = g_inst.find(id);
  return it == g_inst.end() ? nullptr : it->second;
}
static std::string active_display_path() {
  std::lock_guard<std::mutex> lk(g_mu);
  for (auto& kv : g_inst) {
    std::lock_guard<std::mutex> l2(kv.second->mu);
    if (kv.second->display_path != "" && kv.second->display_path != "none") return kv.second->display_path;
  }
  const char* e = getenv("SL_DISPLAY");
  std::string d = (e && *e) ? std::string(e) : std::string();
  if (d == "screencap" || d == "vnc") return d;
  return "stream";
}
static std::string active_decode_mode() {
  std::lock_guard<std::mutex> lk(g_mu);
  for (auto& kv : g_inst) {
    std::lock_guard<std::mutex> l2(kv.second->mu);
    if (kv.second->display_path != "" && kv.second->display_path != "none") return kv.second->decode_mode;
  }
  return "none";
}
static std::string active_display_error() {
  std::lock_guard<std::mutex> lk(g_mu);
  for (auto& kv : g_inst) {
    std::lock_guard<std::mutex> l2(kv.second->mu);
    if (kv.second->display_path != "" && kv.second->display_path != "none") return kv.second->display_error;
  }
  return "";
}
static uint64_t active_display_restarts() {
  std::lock_guard<std::mutex> lk(g_mu);
  for (auto& kv : g_inst) {
    std::lock_guard<std::mutex> l2(kv.second->mu);
    if (kv.second->display_path != "" && kv.second->display_path != "none") return kv.second->display_restarts;
  }
  return 0;
}
static json err_json(const std::string& msg, int code = 400) {
  return json{{"error", msg}, {"ok", false}, {"_status", code}};
}
static HttpResp from_json(const json& j) {
  int status = 200;
  json c = j;
  if (c.contains("_status")) { status = c["_status"].get<int>(); c.erase("_status"); }
  return HttpResp::json(c.dump(), status);
}

// ---------------------------------------------------------------- input dispatch
static json dispatch_input(Instance* I, const json& ev) {
  int64_t t0 = now_us();
  std::vector<Action> acts;
  std::string type = ev.value("type", "key");
  std::string key = ev.value("key", "");
  std::string action = ev.value("action", "down");
  {
    std::lock_guard<std::mutex> lk(I->km_mu);
    if (type == "key" || type == "gamepad") {
      if (action == "down") I->km.key_down(key, acts); else I->km.key_up(key, acts);
    } else if (type == "mouse_move") {
      I->km.mouse_move(ev.value("dx", 0.0), ev.value("dy", 0.0), acts);
    } else if (type == "mouse_button") {
      I->km.mouse_button(key, action == "down", acts);
    } else if (type == "tap") {
      Action a; a.kind = "tap"; a.x = ev.value("x", 0.5); a.y = ev.value("y", 0.5);
      a.duration_ms = ev.value("duration_ms", 30); a.cursor = ev.value("cursor", "0"); acts.push_back(a);
    } else if (type == "swipe") {
      Action a; a.kind = "swipe"; a.x = ev.value("x", 0.5); a.y = ev.value("y", 0.5);
      a.x2 = ev.value("x2", 0.5); a.y2 = ev.value("y2", 0.5); a.duration_ms = ev.value("duration_ms", 150);
      acts.push_back(a);
    } else if (type == "keycode") {
      Action a; a.kind = "key"; a.key = key; acts.push_back(a);
    } else if (type == "text") {
      Action a; a.kind = "text"; a.text = ev.value("text", ""); acts.push_back(a);
    }
  }
  int64_t t1 = now_us();
  uint64_t inject_ns = 0;
  if (I->input.ready()) {
    std::lock_guard<std::mutex> lk(I->input_mu);
    for (auto& a : acts) inject_ns += (uint64_t)(I->input.send(a) * 1000.0);
  }
  I->input_events++;
  I->input_proc_ns += (uint64_t)(t1 - t0);
  I->input_inject_ns += inject_ns;
  json aj = json::array();
  for (auto& a : acts) aj.push_back(action_to_json(a));
  double aim_x = 0.5, aim_y = 0.5; bool aim_on = false;
  {
    std::lock_guard<std::mutex> lk(I->km_mu);
    aim_x = I->km.aim_x(); aim_y = I->km.aim_y(); aim_on = I->km.aim_active();
  }
  return json{{"ok", true}, {"actions", aj}, {"proc_us", t1 - t0}, {"inject_us", inject_ns / 1000},
              {"mode", I->input.mode}, {"aim", json{{"x", aim_x}, {"y", aim_y}, {"active", aim_on}}}};
}

// ---------------------------------------------------------------- API handlers
static json instance_list() {
  std::lock_guard<std::mutex> lk(g_mu);
  json arr = json::array();
  for (auto& kv : g_inst) arr.push_back(kv.second->summary());
  return arr;
}

// ---------------------------------------------------------------- farm mode
static int64_t host_mem_available_mb() {
  std::string s = read_file("/proc/meminfo");
  auto p = s.find("MemAvailable:");
  if (p != std::string::npos) {
    long long kb = strtoll(s.c_str() + p + 13, nullptr, 10);
    if (kb > 0) return kb / 1024;
  }
  struct sysinfo si{};
  if (sysinfo(&si) == 0) return (int64_t)si.totalram * si.mem_unit / 2 / (1024 * 1024);
  return -1;
}

static int farm_max_instances() {
  const char* e = getenv("SL_FARM_MAX");
  if (e && *e) {
    int v = atoi(e);
    if (v >= 1 && v <= 16) return v;
  }
  return 4;
}

static int farm_running_count() {
  int n = 0;
  for (auto& kv : g_inst) {
    std::lock_guard<std::mutex> lk(kv.second->mu);
    const std::string& s = kv.second->state;
    if (kv.second->running || s == "online" || s == "starting" || s == "booting") ++n;
  }
  return n;
}

static json farm_info() {
  json j;
  j["max_instances"] = farm_max_instances();
  j["running"] = farm_running_count();
  j["kvm"] = kvm_usable();
  j["mem_available_mb"] = host_mem_available_mb();
  j["defaults"] = json{{"cpus", 1}, {"mem_mb", 1536}};
  return j;
}

static json do_install_once(Instance* I, const std::string& path, const std::string& obb_pkg) {
  json out{{"ok", false}, {"steps", json::array()}};
  if (!I->boot_completed) { out["error"] = "instance is not online"; return out; }
  if (!exists(path)) { out["error"] = "file not found: " + path; return out; }
  std::string lp = lower(path);
  Adb& adb = I->adb;
  auto step = [&](const std::string& s) { out["steps"].push_back(s); logmsg("[" + I->id + "] install: " + s); };
  if (ends_with(lp, ".apk")) {
    adb.push(path, "/data/local/tmp/stacklinux_install.apk", 120000);
    auto r = adb.shell("pm install -r -g /data/local/tmp/stacklinux_install.apk", 300000);
    step("pm install: " + trim(r.out + " " + r.err));
    out["ok"] = r.out.find("Success") != std::string::npos;
  } else if (ends_with(lp, ".xapk") || ends_with(lp, ".zip") || ends_with(lp, ".apks")) {
    std::string tmp = g_home + "/tmp/xapk_" + std::to_string(wall_ms());
    mkdirs(tmp);
    auto xr = run({"python3", "-m", "zipfile", "-e", path, tmp}, 180000);
    step("extract: exit " + std::to_string(xr.exit_code));
    std::string manifest_path = tmp + "/manifest.json";
    if (!exists(manifest_path)) {
      // Plain zip of APKs: install every *.apk in the archive.
      for (auto& f : list_dir(tmp)) {
        if (ends_with(lower(f), ".apk")) {
          adb.push(tmp + "/" + f, "/data/local/tmp/stacklinux_install.apk", 180000);
          auto r = adb.shell("pm install -r -g /data/local/tmp/stacklinux_install.apk", 300000);
          step("pm install " + f + ": " + trim(r.out));
        }
      }
      out["ok"] = true;
      return out;
    }
    json man = json::parse(read_file(manifest_path));
    std::string pkg = man.value("package_name", "");
    out["package"] = pkg;
    std::vector<std::string> apks;
    if (man.contains("split_apks") && man["split_apks"].is_array())
      for (auto& s : man["split_apks"]) apks.push_back(s.value("file", ""));
    else if (man.contains("apk_path"))
      apks.push_back(man.value("apk_path", ""));
    if (apks.empty()) {
      for (auto& f : list_dir(tmp)) if (ends_with(lower(f), ".apk")) apks.push_back(f);
    }
    // Push all APKs first.
    bool push_ok = true;
    for (auto& a : apks) {
      std::string f = a;
      if (f.empty()) continue;
      if (!exists(tmp + "/" + f)) { step("missing split " + f); continue; }
      if (!adb.push(tmp + "/" + f, "/data/local/tmp/" + f, 180000)) push_ok = false;
    }
    if (apks.size() == 1) {
      adb.push(tmp + "/" + apks[0], "/data/local/tmp/stacklinux_install.apk", 180000);
      auto r = adb.shell("pm install -r -g /data/local/tmp/stacklinux_install.apk", 300000);
      step("pm install: " + trim(r.out + " " + r.err));
      out["ok"] = r.out.find("Success") != std::string::npos;
    } else {
      auto cr = adb.shell("pm install-create -r -g", 60000);
      std::string so = trim(cr.out + " " + cr.err);
      step("install-create: " + so);
      auto lb = so.find('[');
      auto rb = so.find(']');
      if (lb != std::string::npos && rb != std::string::npos && rb > lb) {
        std::string sid = so.substr(lb + 1, rb - lb - 1);
        bool all_ok = true;
        for (auto& a : apks) {
          if (a.empty()) continue;
          auto wr = adb.shell("pm install-write " + sid + " " + a + " /data/local/tmp/" + a, 180000);
          step("install-write " + a + ": " + trim(wr.out + " " + wr.err));
          if (wr.out.find("Success") == std::string::npos) all_ok = false;
        }
        auto cm = adb.shell("pm install-commit " + sid, 300000);
        step("install-commit: " + trim(cm.out + " " + cm.err));
        out["ok"] = all_ok && cm.out.find("Success") != std::string::npos;
      }
    }
    // Expansion (OBB) files.
    if (man.contains("expansions") && man["expansions"].is_array()) {
      for (auto& e : man["expansions"]) {
        std::string file = e.value("file", "");
        std::string ip = e.value("install_path", "");
        if (file.empty()) continue;
        std::string dest = "/sdcard/" + ip;
        if (dest.back() != '/') {
          auto sl = dest.find_last_of('/');
          if (sl != std::string::npos) adb.shell("mkdir -p " + sh_quote(dest.substr(0, sl)), 20000);
        } else {
          adb.shell("mkdir -p " + sh_quote(dest), 20000);
        }
        bool okp = adb.push(tmp + "/" + file, dest, 600000);
        step("push obb " + file + " -> " + dest + (okp ? " ok" : " failed"));
        if (!okp) out["ok"] = false;
      }
    }
  } else if (ends_with(lp, ".obb")) {
    if (obb_pkg.empty()) { out["error"] = "an .obb needs \"package\" (target package name) in the request"; return out; }
    std::string fn = path.substr(path.find_last_of('/') + 1);
    adb.shell("mkdir -p /sdcard/Android/obb/" + sh_quote(obb_pkg), 20000);
    bool ok = adb.push(path, "/sdcard/Android/obb/" + obb_pkg + "/" + fn, 600000);
    step("push obb -> /sdcard/Android/obb/" + obb_pkg + "/" + fn + (ok ? " ok" : " failed"));
    out["ok"] = ok;
  } else {
    out["error"] = "unsupported file type (use .apk, .xapk, .apks, .zip or .obb)";
  }
  return out;
}

static json do_install(Instance* I, const std::string& path, const std::string& obb_pkg) {
  if (!I->boot_completed || !exists(path)) return do_install_once(I, path, obb_pkg);
  Adb& adb = I->adb;
  auto shell_gone = [&]() { return !AdbRecovery::healthy(adb, 5000, 5000); };
  bool recovered = false;
  if (shell_gone()) {
    logmsg("[" + I->id + "] adb-recover: adb shell is gone before install; recovering once");
    adb_recover_instance(I, "install preflight: adb shell is gone");
    recovered = true;
  }
  json out = do_install_once(I, path, obb_pkg);
  if (!out.value("ok", false) && !recovered) {
    bool bad = shell_gone();
    std::string low = lower(out.dump());
    if (!bad && (low.find("offline") != std::string::npos ||
                 low.find("no devices") != std::string::npos ||
                 low.find("device not found") != std::string::npos ||
                 low.find("closed") != std::string::npos ||
                 low.find("timed out") != std::string::npos ||
                 low.find("timeout") != std::string::npos))
      bad = true;
    if (bad) {
      logmsg("[" + I->id + "] adb-recover: install failed because the adb shell is gone; recovering once");
      bool worked = adb_recover_instance(I, "install failed: adb shell is gone");
      if (worked) {
        logmsg("[" + I->id + "] adb-recover: retrying install after recovery");
        out = do_install_once(I, path, obb_pkg);
      }
    }
  }
  return out;
}

static json list_files_shared() {
  json arr = json::array();
  std::string dir = g_home + "/shared";
  mkdirs(dir);
  for (auto& f : list_dir(dir)) {
    if (f[0] == '.') continue;
    arr.push_back({{"name", f}, {"size", file_size(dir + "/" + f)}, {"dir", is_dir(dir + "/" + f)}});
  }
  return arr;
}

static json guest_ls(Instance* I, const std::string& dir) {
  json arr = json::array();
  auto r = I->adb.shell("ls -l " + sh_quote(dir) + " 2>/dev/null", 30000);
  for (auto& line : split(r.out, '\n')) {
    auto t = trim(line);
    auto parts = split(t, ' ');
    if (parts.size() < 8 || t.find("total") == 0) continue;
    std::string name = parts.back();
    long long size = 0;
    try { size = std::stoll(parts.size() >= 5 ? parts[4] : "0"); } catch (...) {}
    arr.push_back({{"name", name}, {"size", size}, {"dir", parts[0].rfind("d", 0) == 0}});
  }
  return arr;
}

static json do_gps(Instance* I, const json& body) {
  double lat = body.value("lat", I->gps.value("lat", 0.0));
  double lon = body.value("lon", I->gps.value("lon", 0.0));
  double alt = body.value("alt", I->gps.value("alt", 0.0));
  double acc = body.value("accuracy", I->gps.value("accuracy", 5.0));
  std::string pkg = body.value("package", I->gps.value("package", ""));
  bool enabled = body.value("enabled", true);
  json out{{"ok", true}, {"lat", lat}, {"lon", lon}, {"alt", alt}, {"accuracy", acc}, {"package", pkg}, {"enabled", enabled}};
  std::string notes;
  std::string method = "none";
  if (I->boot_completed) {
    Adb& adb = I->adb;
    if (enabled) {
      auto s1 = adb.shell("settings put secure mock_location 1", 20000);
      if (s1.exit_code == 0) { method = "android-mock-location"; notes += "mock_location setting enabled; "; }
      if (!pkg.empty()) {
        auto s2 = adb.shell("appops set " + sh_quote(pkg) + " android:mock_location allow", 20000);
        notes += "appops mock_location for " + pkg + ": " + (s2.exit_code == 0 ? trim(s2.out + s2.err) : "failed") + "; ";
      }
      // Emulator console geo fix: works when the guest image exposes an emulator console.
      auto s3 = adb.run({"emu", "geo", "fix", std::to_string(lon), std::to_string(lat), std::to_string(alt)}, 8000);
      std::string eo = trim(s3.out + s3.err);
      if (s3.exit_code == 0 && lower(eo).find("error") == std::string::npos && lower(eo).find("ko:") == std::string::npos && !eo.empty()) {
        notes += "geo fix delivered to emulator console; ";
        method = "emulator-console";
      } else {
        notes += "emulator console geo fix unavailable (Android-x86 has no GPS HAL); ";
      }
      auto s4 = adb.shell("dumpsys location 2>/dev/null | grep -m1 -iE 'gps provider|mock' | head -2", 20000);
      notes += "provider: " + trim(s4.out) + "; ";
    } else {
      adb.shell("settings put secure mock_location 0", 20000);
      notes += "mock_location disabled; ";
    }
  } else {
    notes += "instance offline: coordinates stored only; ";
  }
  {
    std::lock_guard<std::mutex> lk(I->mu);
    I->gps = json{{"lat", lat}, {"lon", lon}, {"alt", alt}, {"accuracy", acc}, {"package", pkg}, {"enabled", enabled}};
  }
  out["method"] = method;
  out["notes"] = trim(notes);
  out["applied"] = (enabled && method != "none");
  return out;
}

static json do_benchmark(const std::string& id, int seconds) {
  auto I = get_inst(id);
  if (!I) return err_json("instance not found", 404);
  bool started_here = false;
  int64_t t_start = wall_ms();
  if (!I->running) { started_here = true; start_instance(I.get()); }
  // wait for online
  int64_t end = now_ms() + 1800000;
  while (I->running && !I->boot_completed && now_ms() < end) sleep(1);
  if (!I->boot_completed) return err_json("instance did not become online");
  json j{{"instance", id}, {"ts", wall_ms()}, {"cpu_kind", exists("/dev/kvm") ? "kvm" : "tcg"}, {"gpu", I->gpu_used},
         {"cpus", I->cpus}, {"mem_mb", I->mem_mb}, {"boot_ms", I->boot_ms}};
  // Frame timing sample.
  uint64_t s0 = I->fseq;
  int64_t f0 = now_ms();
  sleep(seconds);
  uint64_t s1 = I->fseq;
  int64_t f1 = now_ms();
  int frames = (int)(s1 - s0);
  j["display"] = {{"frames", frames}, {"seconds", (f1 - f0) / 1000.0},
                  {"fps", frames * 1000.0 / std::max<int64_t>(1, f1 - f0)},
                  {"avg_frame_ms", I->avg_frame_ms}, {"p95_frame_ms", I->p95_frame_ms},
                  {"pipeline", I->display_path == "stream" ? "scrcpy video stream + ffmpeg h264" : "adb exec-out screencap (software fallback)"}, {"display_path", I->display_path}};
  // Input sample: 12 raw taps, measure host-side injection and keymap processing.
  std::vector<double> inj, proc;
  for (int i = 0; i < 12; i++) {
    json ev{{"type", "tap"}, {"x", 0.5 + 0.01 * (i - 6)}, {"y", 0.5}, {"duration_ms", 20}};
    json r = dispatch_input(I.get(), ev);
    inj.push_back(r.value("inject_us", 0.0));
    proc.push_back(r.value("proc_us", 0.0));
    usleep(30 * 1000);
  }
  auto avg = [](const std::vector<double>& v) { double s = 0; for (double x : v) s += x; return v.empty() ? 0.0 : s / v.size(); };
  j["input"] = {{"mode", I->input.mode}, {"raw_tap_avg_us", avg(inj)}, {"keymap_proc_avg_us", avg(proc)},
                {"events_total", (uint64_t)I->input_events},
                {"keymap_proc_avg_us_all", I->input_events ? (double)I->input_proc_ns / 1000.0 / I->input_events : 0.0},
                {"inject_avg_us_all", I->input_events ? (double)I->input_inject_ns / 1000.0 / I->input_events : 0.0}};
  j["host_mem"] = {{"daemon_rss_kb", proc_rss_kb(getpid())}, {"qemu_rss_kb", proc_rss_kb(I->qemu_pid)}};
  auto mi = I->adb.shell("cat /proc/meminfo | head -5", 20000);
  j["guest_mem"] = trim(mi.out);
  j["wall_s"] = (wall_ms() - t_start) / 1000.0;
  j["started_by_bench"] = started_here;
  mkdirs(g_home + "/benchmarks");
  std::string path = g_home + "/benchmarks/bench_" + std::to_string(wall_ms()) + ".json";
  write_file(path, j.dump(2));
  j["saved"] = path;
  return j;
}

// ---------------------------------------------------------------- main
int main(int argc, char** argv) {
  signal(SIGPIPE, SIG_IGN);
  srand((unsigned)time(nullptr));
  int port = 19400;
  const char* sl_port = getenv("SL_PORT");
  if (sl_port && *sl_port) {
    char* end = nullptr;
    long v = strtol(sl_port, &end, 10);
    if (end != sl_port && *end == '\0' && v >= 1 && v <= 65535) port = (int)v;
  }
  g_daemon_port = port;
  g_root = getenv("SL_ROOT") ? getenv("SL_ROOT") : ".";
  g_sys = getenv("SL_SYS") ? getenv("SL_SYS") : g_root + "/.toolchain/sys";
  g_home = getenv("SL_HOME") ? getenv("SL_HOME") : g_root + "/data";
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--port" && i + 1 < argc) port = atoi(argv[++i]);
    else if (a == "--home" && i + 1 < argc) g_home = argv[++i];
    else if (a == "--root" && i + 1 < argc) g_root = argv[++i];
    else if (a == "--version") { printf("stacklinuxd 1.0.0\n"); return 0; }
  }
  for (auto d : {"/instances", "/keymaps", "/shared", "/screenshots", "/recordings", "/benchmarks", "/uploads", "/tmp", "/system"})
    mkdirs(g_home + d);
  seed_default_keymaps();
  load_instances();
  for (auto& kv : g_inst) reclaim_instance_processes(kv.second);
  logmsg("stacklinuxd starting: home=" + g_home + " root=" + g_root + " sys=" + g_sys + " port=" + std::to_string(port));
  {
    json caps = host_caps();
    logmsg(std::string("host caps: kvm=") + (caps["kvm"].get<bool>() ? "yes" : "no") + " gpu=" + (caps["gpu_render_node"].get<bool>() ? "yes" : "no") +
           " x11=" + (caps["x11"].get<bool>() ? "yes" : "no") + " wayland=" + (caps["wayland"].get<bool>() ? "yes" : "no") + " qemu=" + caps["qemu"].get<std::string>());
  }

  HttpServer srv;

  srv.route("GET", "/api/status", [&](const HttpReq&) {
    auto decoders = g_decoder_budget.counts();
    json j{{"ok", true}, {"name", "stacklinuxd"}, {"version", "1.0.0"}, {"pid", getpid()},
           {"uptime_s", (wall_ms() - g_started_ms) / 1000}, {"rss_kb", proc_rss_kb(getpid())},
           {"display_path", active_display_path()}, {"decode_mode", active_decode_mode()},
           {"display_error", active_display_error()}, {"display_restarts", active_display_restarts()},
           {"decoders_active", decoders.first}, {"decoders_max", decoders.second},
           {"reclaimed", g_reclaimed.load()}, {"host", host_caps()}, {"home", g_home}, {"instances", instance_list()}};
    return from_json(j);
  });

  srv.route("GET", "/api/window-size", [&](const HttpReq&) {
    return from_json(json{{"ok", true},
                          {"preset", own_window_size_preset()},
                          {"size", own_window_size()}});
  });

  srv.route("POST", "/api/window-size", [&](const HttpReq& req) {
    json body;
    try { body = json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    if (!body.is_object()) return from_json(err_json("invalid window size preset"));
    // Either a preset or an exact "WxH" size. A saved size replaces an older
    // preset, and a preset replaces an older saved size.
    const std::string size = body.value("size", "");
    if (!size.empty()) {
      int width = 0;
      int height = 0;
      if (!parse_window_size(size, width, height))
        return from_json(err_json("invalid window size (use WxH, 320x240 to 7680x4320)"));
      if (!write_file(g_home + "/window-size.json", json{{"size", size}}.dump(2) + "\n"))
        return from_json(err_json("could not save window size", 500));
      return from_json(json{{"ok", true}, {"preset", "custom"}, {"size", size}});
    }
    const std::string preset = body.value("preset", "");
    if (preset != "small" && preset != "medium" && preset != "large")
      return from_json(err_json("invalid window size preset"));
    if (!write_file(g_home + "/window-size.json", json{{"preset", preset}}.dump(2) + "\n"))
      return from_json(err_json("could not save window size", 500));
    return from_json(json{{"ok", true}, {"preset", preset}, {"size", own_window_size()}});
  });

  srv.route("GET", "/api/instances", [&](const HttpReq&) { return from_json(json{{"instances", instance_list()}}); });

  srv.route("GET", "/api/farm", [&](const HttpReq&) {
    json j{{"ok", true}, {"farm", farm_info()}, {"instances", instance_list()}};
    return from_json(j);
  });

  srv.route("POST", "/api/farm/start", [&](const HttpReq& req) {
    json b;
    try { b = req.body.empty() ? json::object() : json::parse(req.body); } catch (...) {
      return from_json(err_json("invalid JSON"));
    }
    if (!b.is_object()) return from_json(err_json("invalid JSON"));
    const int max_i = farm_max_instances();
    const int count = b.value("count", 1);
    if (count < 1 || count > max_i)
      return from_json(err_json("farm count must be between 1 and " + std::to_string(max_i), 400));
    const int cpus = std::max(1, b.value("cpus", 1));
    const int mem_mb = std::max(512, b.value("mem_mb", 1536));
    if (!kvm_usable())
      return from_json(err_json("farm mode needs KVM, but /dev/kvm is not available on this host", 409));
    const int running = farm_running_count();
    if (running + count > max_i)
      return from_json(err_json("not enough KVM slots: " + std::to_string(running) +
                                    " instance(s) already running, the farm limit is " +
                                    std::to_string(max_i), 409));
    const int64_t avail = host_mem_available_mb();
    const int64_t need = (int64_t)count * mem_mb + 512;  // keep 512 MB for the host
    if (avail >= 0 && avail < need)
      return from_json(err_json("not enough host memory: " + std::to_string(count) + " x " +
                                    std::to_string(mem_mb) +
                                    " MB plus a 512 MB host reserve needs " +
                                    std::to_string(need) + " MB, but only " +
                                    std::to_string(avail) + " MB is available", 409));
    std::vector<std::shared_ptr<Instance>> created;
    {
      std::lock_guard<std::mutex> lk(g_mu);
      int n = 1;
      for (int i = 0; i < count; ++i) {
        while (g_inst.count("farm-" + std::to_string(n))) ++n;
        auto I = std::make_shared<Instance>();
        I->id = "farm-" + std::to_string(n++);
        I->name = "Farm " + std::to_string(i + 1);
        I->backend = "qemu";
        I->cpus = cpus;
        I->mem_mb = mem_mb;
        I->adb_port = ++g_last_adb_port;
        I->scrcpy_port = ++g_last_scrcpy_port;
        I->adb.serial = I->serial_name();
        g_inst[I->id] = I;
        created.push_back(I);
      }
      save_instances();
    }
    for (auto& I : created) start_instance(I.get());
    json arr = json::array();
    for (auto& I : created) arr.push_back(I->summary());
    logmsg("farm start: " + std::to_string(created.size()) + " instance(s), " +
           std::to_string(cpus) + " vcpu, " + std::to_string(mem_mb) + " MB each");
    return from_json(json{{"ok", true}, {"count", created.size()}, {"instances", arr}});
  });

  srv.route("POST", "/api/farm/stop", [&](const HttpReq&) {
    std::vector<std::shared_ptr<Instance>> all;
    {
      std::lock_guard<std::mutex> lk(g_mu);
      for (auto& kv : g_inst) all.push_back(kv.second);
    }
    for (auto& I : all) stop_instance(I.get());
    return from_json(json{{"ok", true}, {"instances", instance_list()}});
  });

  srv.route("POST", "/api/instances", [&](const HttpReq& req) {
    json b;
    try { b = req.body.empty() ? json::object() : json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    std::lock_guard<std::mutex> lk(g_mu);
    auto I = std::make_shared<Instance>();
    I->id = b.value("id", "");
    if (I->id.empty()) I->id = "inst-" + random_hex(4);
    if (g_inst.count(I->id)) return from_json(err_json("instance id already exists", 409));
    I->name = b.value("name", "StackLinux " + I->id);
    I->backend = b.value("backend", probe_android_backend());
    if (I->backend != "qemu" && I->backend != "waydroid")
      return from_json(err_json("backend must be qemu or waydroid"));
    I->cpus = std::max(1, b.value("cpus", 2));
    I->mem_mb = std::max(512, b.value("mem_mb", 2048));
    I->width = b.value("width", 1024); I->height = b.value("height", 768); I->dpi = b.value("dpi", 160);
    I->renderer = b.value("renderer", "auto");
    I->keymap = b.value("keymap", "default");
    I->autostart = b.value("autostart", false);
    I->adb_port = ++g_last_adb_port;
    I->scrcpy_port = ++g_last_scrcpy_port;
    I->adb.serial = I->serial_name();
    g_inst[I->id] = I;
    save_instances();
    return from_json(json{{"ok", true}, {"instance", I->summary()}});
  });

  srv.route("GET", "/api/instances/:id", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    return from_json(json{{"ok", true}, {"instance", I->summary()}});
  });

  srv.route("DELETE", "/api/instances/:id", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    stop_instance(I.get());
    std::lock_guard<std::mutex> lk(g_mu);
    g_inst.erase(req.params.at("id"));
    save_instances();
    return from_json(json{{"ok", true}});
  });

  srv.route("POST", "/api/instances/:id/start", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    bool ok = start_instance(I.get());
    return from_json(json{{"ok", ok}, {"state", I->state}, {"error", I->last_error}});
  });

  srv.route("POST", "/api/instances/:id/stop", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    stop_instance(I.get());
    return from_json(json{{"ok", true}, {"state", "stopped"}});
  });

  srv.route("POST", "/api/instances/:id/clone", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    json b;
    try { b = req.body.empty() ? json::object() : json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    std::lock_guard<std::mutex> lk(g_mu);
    auto N = std::make_shared<Instance>();
    N->id = b.value("id", "inst-" + random_hex(4));
    if (g_inst.count(N->id)) return from_json(err_json("instance id already exists", 409));
    N->name = b.value("name", I->name + " copy");
    N->backend = I->backend;
    N->cpus = b.value("cpus", I->cpus); N->mem_mb = b.value("mem_mb", I->mem_mb);
    N->width = b.value("width", I->width); N->height = b.value("height", I->height); N->dpi = b.value("dpi", I->dpi);
    N->renderer = b.value("renderer", I->renderer); N->keymap = b.value("keymap", I->keymap);
    N->autostart = b.value("autostart", false);
    N->adb_port = ++g_last_adb_port; N->scrcpy_port = ++g_last_scrcpy_port;
    N->adb.serial = N->serial_name();
    // Clone the data disk when the source already has a provisioned /data so the copy boots faster.
    std::string src = I->run_dir() + "/data.img", dst = N->run_dir() + "/data.img";
    mkdirs(N->run_dir());
    if (exists(src) && I->boot_completed) {
      auto cr = run({"cp", "--reflink=auto", src, dst}, 300000);
      if (cr.exit_code != 0) run({"cp", src, dst}, 300000);
    }
    g_inst[N->id] = N;
    save_instances();
    logmsg("cloned instance " + I->id + " -> " + N->id);
    return from_json(json{{"ok", true}, {"instance", N->summary()}});
  });

  srv.route("POST", "/api/instances/:id/config", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    json b;
    try { b = json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    std::string requested_backend = b.value("backend", "");
    if (!requested_backend.empty() && requested_backend != "qemu" && requested_backend != "waydroid")
      return from_json(err_json("backend must be qemu or waydroid"));
    {
      std::lock_guard<std::mutex> lk(I->mu);
      if (I->running && !requested_backend.empty() && requested_backend != I->backend)
        return from_json(err_json("stop the instance before changing backend", 409));
      I->name = b.value("name", I->name);
      I->keymap = b.value("keymap", I->keymap);
      I->autostart = b.value("autostart", I->autostart);
      if (!requested_backend.empty()) {
        I->backend = requested_backend;
      }
      if (!I->running) {
        I->cpus = std::max(1, b.value("cpus", I->cpus));
        I->mem_mb = std::max(512, b.value("mem_mb", I->mem_mb));
        I->width = b.value("width", I->width);
        I->height = b.value("height", I->height);
        I->dpi = b.value("dpi", I->dpi);
        I->renderer = b.value("renderer", I->renderer);
      }
    }
    I->load_keymap();
    save_instances();
    return from_json(json{{"ok", true}, {"instance", I->summary()}});
  });

  srv.route("GET", "/api/instances/:id/thumbnail", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return HttpResp::json("{\"error\":\"instance not found\"}", 404);
    auto q = req.query_params();
    int tw = 160, th = 120;
    if (q.count("width")) tw = std::max(32, std::min(320, atoi(q["width"].c_str())));
    if (q.count("height")) th = std::max(24, std::min(240, atoi(q["height"].c_str())));
    // An instance turns online just before its first frame arrives, so a farm
    // view that polls at that moment used to get a 404 and a blank tile. Wait
    // up to a second for the first frame instead of failing straight away.
    // The lock is dropped between looks so the frame thread can take it.
    int sw = 0, sh = 0;
    for (int ms = 0; ms <= 1000; ms += 25) {
      {
        std::lock_guard<std::mutex> lk(I->frame_mu);
        sw = I->fw; sh = I->fh;
        if (!I->rgba.empty() && sw > 0 && sh > 0) break;
        sw = 0; sh = 0;
      }
      if (ms == 1000) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (sw <= 0 || sh <= 0)
      return HttpResp::json("{\"error\":\"no frame yet\",\"state\":\"" + I->state + "\"}", 404);
    std::lock_guard<std::mutex> lk(I->frame_mu);
    // Fit the frame into the thumbnail box, keep the aspect ratio, black bars.
    const double scale = std::min((double)tw / sw, (double)th / sh);
    const int dw = std::max(1, (int)(sw * scale + 0.5));
    const int dh = std::max(1, (int)(sh * scale + 0.5));
    const int ox = (tw - dw) / 2, oy = (th - dh) / 2;
    std::vector<uint8_t> out((size_t)tw * th * 3, 0);
    for (int y = 0; y < dh; ++y) {
      const int sy = std::min(sh - 1, (int)((y + 0.5) * sh / dh));
      const uint8_t* row = I->rgba.data() + (size_t)sy * sw * 4;
      for (int x = 0; x < dw; ++x) {
        const int sx = std::min(sw - 1, (int)((x + 0.5) * sw / dw));
        const uint8_t* p = row + (size_t)sx * 4;
        uint8_t* o = out.data() + ((size_t)(oy + y) * tw + (ox + x)) * 3;
        o[0] = p[0]; o[1] = p[1]; o[2] = p[2];
      }
    }
    HttpResp r;
    r.ctype = "application/octet-stream";
    r.headers["X-Width"] = std::to_string(tw);
    r.headers["X-Height"] = std::to_string(th);
    r.body.assign((const char*)out.data(), out.size());
    return r;
  });

  srv.route("GET", "/api/instances/:id/frame", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return HttpResp::json("{\"error\":\"instance not found\"}", 404);
    auto q = req.query_params();
    std::string format = q.count("format") ? q["format"] : "rgba";
    std::vector<uint8_t> px;
    int w = 0, h = 0; uint64_t seq = 0; double fps = 0, avg = 0;
    {
      std::lock_guard<std::mutex> lk(I->frame_mu);
      px = I->rgba; w = I->fw; h = I->fh; seq = I->fseq; fps = I->fps; avg = I->avg_frame_ms;
    }
    if (px.empty()) return HttpResp::json("{\"error\":\"no frame yet\",\"state\":\"" + I->state + "\"}", 404);
    HttpResp r;
    std::string hdr = "X-Width: " + std::to_string(w) + "\r\nX-Height: " + std::to_string(h) + "\r\nX-Seq: " + std::to_string(seq) +
                      "\r\nX-Fps: " + std::to_string(fps) + "\r\nX-Frame-Ms: " + std::to_string(avg) + "\r\n";
    // Header map values must not contain CRLF; HttpServer adds ": " itself.
    r.headers["X-Width"] = std::to_string(w);
    r.headers["X-Height"] = std::to_string(h);
    r.headers["X-Seq"] = std::to_string(seq);
    r.headers["X-Fps"] = std::to_string(fps);
    r.headers["X-Frame-Ms"] = std::to_string(avg);
    if (format == "png") {
      r.ctype = "image/png";
      r.body = encode_png(px.data(), w, h);
    } else {
      r.ctype = "application/octet-stream";
      r.body.assign((const char*)px.data(), px.size());
    }
    return r;
  });

  srv.route("POST", "/api/instances/:id/screenshot", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    {
      std::lock_guard<std::mutex> lk(I->frame_mu);
      px = I->rgba; w = I->fw; h = I->fh;
    }
    if (px.empty() && I->boot_completed) {
      auto raw = I->adb.exec_out("screencap", 60000);
      if (raw.size() >= 16) {
        uint32_t ww, hh; memcpy(&ww, raw.data(), 4); memcpy(&hh, raw.data() + 4, 4);
        if (raw.size() >= 16 + (size_t)ww * hh * 4) {
          px.assign(raw.begin() + 16, raw.begin() + 16 + (long)((size_t)ww * hh * 4)); w = (int)ww; h = (int)hh;
        }
      }
    }
    if (px.empty()) return from_json(err_json("no frame available (instance offline?)", 409));
    std::string png = encode_png(px.data(), w, h);
    std::string path = g_home + "/screenshots/shot_" + I->id + "_" + std::to_string(wall_ms()) + ".png";
    write_file(path, png);
    json b; try { b = req.body.empty() ? json::object() : json::parse(req.body); } catch (...) {}
    if (b.value("inline", false)) {
      HttpResp r; r.ctype = "image/png"; r.body = png; return r;
    }
    return from_json(json{{"ok", true}, {"path", path}, {"width", w}, {"height", h}, {"bytes", png.size()}});
  });

  srv.route("GET", "/api/instances/:id/apps", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (!I->boot_completed) return from_json(err_json("instance not online", 409));
    if (I->backend == "waydroid") {
      auto r = run({"waydroid", "app", "list"}, 60000);
      if (r.exit_code != 0) return from_json(err_json("waydroid app list failed: " + trim(r.err), 502));
      json apps = json::array();
      for (auto& line : split(r.out, '\n')) {
        std::string pkg = trim(line);
        if (starts_with(pkg, "-")) pkg = trim(pkg.substr(1));
        if (pkg.find('.') == std::string::npos || pkg.find(' ') != std::string::npos) continue;
        auto dot = pkg.find_last_of('.');
        std::string label = dot != std::string::npos && dot + 1 < pkg.size() ? pkg.substr(dot + 1) : pkg;
        apps.push_back({{"package", pkg}, {"label", label}, {"version", ""}});
      }
      return from_json(json{{"ok", true}, {"apps", apps}});
    }
    auto r = I->adb.shell("pm list packages -3", 60000);
    json apps = json::array();
    for (auto& line : split(r.out, '\n')) {
      std::string t = trim(line);
      if (!starts_with(t, "package:")) continue;
      std::string pkg = t.substr(8);
      std::string label = pkg;
      auto dot = pkg.find_last_of('.');
      if (dot != std::string::npos && dot + 1 < pkg.size()) label = pkg.substr(dot + 1);
      apps.push_back({{"package", pkg}, {"label", label}, {"version", ""}});
    }
    return from_json(json{{"ok", true}, {"apps", apps}});
  });

  srv.route("GET", "/api/instances/:id/packages", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (!I->boot_completed) return from_json(err_json("instance not online", 409));
    if (I->backend == "waydroid") {
      auto r = run({"waydroid", "app", "list"}, 60000);
      json packages = json::array();
      for (auto& line : split(r.out, '\n')) {
        std::string pkg = trim(line);
        if (starts_with(pkg, "-")) pkg = trim(pkg.substr(1));
        if (pkg.find('.') != std::string::npos && pkg.find(' ') == std::string::npos)
          packages.push_back(pkg);
      }
      return from_json(json{{"ok", r.exit_code == 0}, {"packages", packages}});
    }
    auto r = I->adb.shell("pm list packages", 60000);
    json arr = json::array();
    for (auto& line : split(r.out, '\n')) {
      std::string t = trim(line);
      if (starts_with(t, "package:")) arr.push_back(t.substr(8));
    }
    return from_json(json{{"ok", true}, {"packages", arr}});
  });

  srv.route("POST", "/api/instances/:id/launch", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (!I->boot_completed) return from_json(err_json("instance not online", 409));
    json b; try { b = json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    std::string pkg = b.value("package", "");
    if (pkg.empty()) return from_json(err_json("package required"));
    if (I->backend == "waydroid") {
      auto r = run({"waydroid", "app", "launch", pkg}, 60000);
      std::string output = trim(r.out + " " + r.err);
      return from_json(json{{"ok", r.exit_code == 0 && !r.timed_out}, {"package", pkg}, {"output", output}});
    }
    auto r = I->adb.shell("monkey -p " + sh_quote(pkg) + " -c android.intent.category.LAUNCHER 1", 60000);
    std::string o = trim(r.out + " " + r.err);
    bool ok = o.find("Events injected: 1") != std::string::npos;
    return from_json(json{{"ok", ok}, {"package", pkg}, {"output", o}});
  });

  srv.route("POST", "/api/instances/:id/own-window", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (!I->boot_completed) return from_json(err_json("instance not online", 409));
    if (I->backend != "qemu") return from_json(err_json("own-window viewer is only used with QEMU", 400));
    json body;
    try { body = json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    const std::string package = body.value("package", "");
    const bool package_valid = !package.empty() &&
        std::all_of(package.begin(), package.end(), [](unsigned char c) {
          return std::isalnum(c) || c == '.' || c == '_' || c == '-';
        });
    if (!package_valid) return from_json(err_json("valid package required"));
    std::string title = body.contains("label") && body["label"].is_string()
                            ? body["label"].get<std::string>()
                            : package;
    if (title.empty()) title = package;
    std::string error;
    if (!start_own_window_viewer(I->id, package, title + " - StackLinux", port, error))
      return HttpResp::json(json{{"ok", false}, {"started", false}, {"error", error}}.dump(), 500);
    return from_json(json{{"ok", true}, {"started", true}, {"package", package}});
  });

  srv.route("GET", "/api/instances/:id/window", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (!I->boot_completed) return from_json(err_json("instance not online", 409));
    auto r = I->adb.shell("dumpsys activity activities", 60000);
    // Report the focused task bounds and freeform support, for per-app windows.
    std::string focus, bounds;
    for (auto& line : split(r.out, '\n')) {
      auto t = trim(line);
      if (focus.empty() && t.find("mResumedActivity") != std::string::npos) focus = t;
      if (bounds.empty() && t.find("bounds=[") != std::string::npos) bounds = t.substr(t.find("bounds=["));
    }
    auto r2 = I->adb.shell("settings get global enable_freeform_support", 20000);
    return from_json(json{{"ok", true}, {"resumed", focus}, {"bounds", trim(bounds)},
                          {"freeform_enabled", trim(r2.out) == "1"}});
  });

  srv.route("POST", "/api/instances/:id/freeform", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (!I->boot_completed) return from_json(err_json("instance not online", 409));
    std::string o1 = trim(I->adb.shell("settings put global enable_freeform_support 1; settings put global force_resizable_activities 1", 30000).out);
    return from_json(json{{"ok", true}, {"output", o1}});
  });

  srv.route("POST", "/api/instances/:id/input", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    json b; try { b = json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    return from_json(dispatch_input(I.get(), b));
  });

  srv.route("GET", "/api/instances/:id/keymap/state", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    std::lock_guard<std::mutex> lk(I->km_mu);
    json binds = json::array();
    for (auto& b : I->km.keymap().bindings) binds.push_back(binding_to_json(b));
    return from_json(json{{"ok", true}, {"name", I->km.keymap().name}, {"game", I->km.keymap().game},
                          {"bindings", binds}, {"aim", json{{"x", I->km.aim_x()}, {"y", I->km.aim_y()}, {"active", I->km.aim_active()}}},
                          {"screen", json{{"width", I->width}, {"height", I->height}}},
                          {"input_mode", I->input.mode}, {"input_error", I->input.last_error}});
  });

  srv.route("POST", "/api/instances/:id/keymap/assign", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    json b; try { b = json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    std::string name = b.value("name", "default");
    I->keymap = name;
    I->load_keymap();
    save_instances();
    return from_json(json{{"ok", true}, {"keymap", name}});
  });

  srv.route("GET", "/api/keymaps", [&](const HttpReq&) {
    json arr = json::array();
    for (auto& f : list_dir(g_home + "/keymaps")) {
      if (!ends_with(f, ".json")) continue;
      bool ok = false;
      std::string s = read_file(g_home + "/keymaps/" + f, &ok);
      if (!ok) continue;
      try {
        json j = json::parse(s);
        arr.push_back({{"name", j.value("name", f.substr(0, f.size() - 5))}, {"game", j.value("game", "")},
                       {"bindings", j.contains("bindings") ? j["bindings"].size() : 0}});
      } catch (...) {}
    }
    return from_json(json{{"ok", true}, {"keymaps", arr}});
  });

  srv.route("GET", "/api/keymaps/:name", [&](const HttpReq& req) {
    std::string name = req.params.at("name");
    std::string s = read_file(g_home + "/keymaps/" + name + ".json");
    if (s.empty()) return from_json(err_json("keymap not found", 404));
    try { return from_json(json{{"ok", true}, {"keymap", json::parse(s)}}); }
    catch (...) { return from_json(err_json("keymap file is invalid JSON")); }
  });

  srv.route("PUT", "/api/keymaps/:name", [&](const HttpReq& req) {
    std::string name = req.params.at("name");
    json km;
    try { km = json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    km["name"] = name;
    Keymap parsed;
    try { parsed = keymap_from_json(km); } catch (const std::exception& e) { return from_json(err_json(std::string("bad keymap: ") + e.what())); }
    for (auto& b : parsed.bindings) {
      static const std::set<std::string> modes = {"tap", "repeat_tap", "dpad", "aim", "cast", "macro", "gamepad"};
      if (!modes.count(b.mode)) return from_json(err_json("unknown binding mode '" + b.mode + "' for key '" + b.key + "'"));
      if (b.key.empty()) return from_json(err_json("binding without key"));
    }
    write_file(g_home + "/keymaps/" + name + ".json", km.dump(2));
    int live = 0;
    for (auto& kv : g_inst) {
      if (kv.second->keymap == name) { kv.second->load_keymap(); live++; }
    }
    return from_json(json{{"ok", true}, {"name", name}, {"bindings", parsed.bindings.size()}, {"instances_updated", live}});
  });

  srv.route("DELETE", "/api/keymaps/:name", [&](const HttpReq& req) {
    std::string name = req.params.at("name");
    unlink((g_home + "/keymaps/" + name + ".json").c_str());
    return from_json(json{{"ok", true}});
  });

  srv.route("POST", "/api/instances/:id/adb-recover", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    bool ok = adb_recover_instance(I.get(), "api request");
    int count = 0;
    int64_t last_ms = 0;
    bool last_ok = false;
    std::string last_path;
    {
      std::lock_guard<std::mutex> lk(I->mu);
      count = I->adb_recoveries;
      last_ms = I->adb_last_recovery_ms;
      last_ok = I->adb_last_recovery_ok;
      last_path = I->adb_last_recovery_path;
    }
    return from_json(json{{"ok", ok}, {"adb_recoveries", count},
                          {"adb_last_recovery_ms", last_ms},
                          {"adb_last_recovery_ok", last_ok},
                          {"adb_last_recovery_path", last_path}});
  });

  srv.route("POST", "/api/instances/:id/install", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    json b; try { b = json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    return from_json(do_install(I.get(), b.value("path", ""), b.value("package", "")));
  });

  srv.route("POST", "/api/upload", [&](const HttpReq& req) {
    auto q = req.query_params();
    std::string name = q.count("name") ? q["name"] : ("upload_" + std::to_string(wall_ms()) + ".bin");
    name = replace_all(name, "/", "_");
    name = replace_all(name, "..", "_");
    std::string path = g_home + "/uploads/" + name;
    if (!write_file(path, req.body)) return from_json(err_json("could not write upload", 500));
    return from_json(json{{"ok", true}, {"path", path}, {"bytes", req.body.size()}});
  });

  srv.route("GET", "/api/instances/:id/files", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    auto q = req.query_params();
    std::string which = q.count("dir") ? q["dir"] : "shared";
    if (which == "guest") {
      if (!I->boot_completed) return from_json(err_json("instance not online", 409));
      std::string dir = q.count("path") ? q["path"] : "/sdcard/StackLinux";
      return from_json(json{{"ok", true}, {"dir", dir}, {"files", guest_ls(I.get(), dir)}});
    }
    return from_json(json{{"ok", true}, {"files", list_files_shared()}});
  });

  srv.route("POST", "/api/instances/:id/files/push", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (!I->boot_completed) return from_json(err_json("instance not online", 409));
    json b; try { b = json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    std::string name = b.value("name", "");
    std::string local = g_home + "/shared/" + name;
    if (name.empty() || name.find('/') != std::string::npos || !exists(local)) return from_json(err_json("shared file not found: " + name));
    I->adb.shell("mkdir -p /sdcard/StackLinux", 20000);
    bool ok = I->adb.push(local, "/sdcard/StackLinux/" + name, 300000);
    return from_json(json{{"ok", ok}, {"name", name}, {"guest_path", "/sdcard/StackLinux/" + name}});
  });

  srv.route("POST", "/api/instances/:id/files/pull", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (!I->boot_completed) return from_json(err_json("instance not online", 409));
    json b; try { b = json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    std::string name = b.value("name", "");
    std::string gpath = b.value("path", "/sdcard/StackLinux/" + name);
    if (name.empty()) name = gpath.substr(gpath.find_last_of('/') + 1);
    std::string local = g_home + "/shared/" + replace_all(name, "/", "_");
    bool ok = I->adb.pull(gpath, local, 300000);
    return from_json(json{{"ok", ok}, {"name", name}, {"local", local}});
  });

  srv.route("POST", "/api/instances/:id/record/start", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (!I->boot_completed) return from_json(err_json("instance not online", 409));
    json b; try { b = req.body.empty() ? json::object() : json::parse(req.body); } catch (...) {}
    if (I->rec_pid > 0) return from_json(err_json("recording already running", 409));
    int bitrate = b.value("bitrate", 4000000);
    int limit = b.value("time_limit", 180);
    std::string out = "/data/local/tmp/stacklinux_rec.mp4";
    I->adb.shell("rm -f " + out, 15000);
    std::string cmd = "screenrecord --bit-rate " + std::to_string(bitrate) + " --time-limit " + std::to_string(limit) +
                      " --size " + std::to_string(I->width) + "x" + std::to_string(I->height) + " " + out;
    I->rec_pid = spawn_bg({adb_bin(), "-s", I->serial_name(), "shell", cmd}, I->run_dir() + "/record.log");
    I->rec_file = out;
    I->rec_started = wall_ms();
    logmsg("[" + I->id + "] recording started (" + cmd + ")");
    return from_json(json{{"ok", true}, {"pid", I->rec_pid}, {"device_path", out}});
  });

  srv.route("POST", "/api/instances/:id/record/stop", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (I->rec_pid <= 0) return from_json(err_json("no recording in progress", 409));
    I->adb.shell("pkill -INT screenrecord", 15000);
    sleep(3);
    if (I->rec_pid > 0) { kill(I->rec_pid, SIGTERM); }
    I->rec_pid = 0;
    std::string local = g_home + "/recordings/rec_" + I->id + "_" + std::to_string(wall_ms()) + ".mp4";
    bool ok = I->adb.pull(I->rec_file, local, 300000);
    int64_t sz = ok ? file_size(local) : -1;
    I->adb.shell("rm -f " + I->rec_file, 15000);
    logmsg("[" + I->id + "] recording stopped, pulled=" + std::string(ok ? "yes" : "no") + " bytes=" + std::to_string(sz));
    return from_json(json{{"ok", ok}, {"path", local}, {"bytes", sz}, {"seconds", (wall_ms() - I->rec_started) / 1000.0}});
  });

  srv.route("POST", "/api/instances/:id/gps", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    json b; try { b = req.body.empty() ? json::object() : json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    return from_json(do_gps(I.get(), b));
  });

  srv.route("GET", "/api/instances/:id/gps", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    std::lock_guard<std::mutex> lk(I->mu);
    return from_json(json{{"ok", true}, {"gps", I->gps}});
  });

  srv.route("POST", "/api/instances/:id/root", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (!I->boot_completed) return from_json(err_json("instance not online", 409));
    json b; try { b = json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    bool en = b.value("enabled", true);
    auto r = I->adb.run({en ? "root" : "unroot"}, 30000);
    sleep(3);
    I->adb.connect(I->serial_name());
    auto id = I->adb.shell("id -u", 20000);
    std::string uid = trim(id.out);
    bool root = uid == "0";
    {
      std::lock_guard<std::mutex> lk(I->input_mu);
      I->input.init(I->adb, g_home + "/system/scrcpy-server.jar", I->scrcpy_port, I->width, I->height, I->run_dir() + "/scrcpy.log");
    }
    logmsg("[" + I->id + "] root toggle -> " + (en ? "on" : "off") + " (adb shell uid " + uid + ")");
    return from_json(json{{"ok", root == en}, {"root", root}, {"uid", uid}, {"output", trim(r.out + " " + r.err)}});
  });

  srv.route("GET", "/api/instances/:id/root", [&](const HttpReq& req) {
    auto I = get_inst(req.params.at("id"));
    if (!I) return from_json(err_json("instance not found", 404));
    if (!I->boot_completed) return from_json(json{{"ok", true}, {"root", false}, {"online", false}});
    auto id = I->adb.shell("id -u", 20000);
    return from_json(json{{"ok", true}, {"root", trim(id.out) == "0"}, {"uid", trim(id.out)}, {"online", true}});
  });

  srv.route("POST", "/api/bench", [&](const HttpReq& req) {
    json b; try { b = req.body.empty() ? json::object() : json::parse(req.body); } catch (...) { return from_json(err_json("invalid JSON")); }
    std::string id = b.value("instance", "");
    if (id.empty()) {
      std::lock_guard<std::mutex> lk(g_mu);
      if (g_inst.empty()) return from_json(err_json("no instances: create one first"));
      id = g_inst.begin()->first;
    }
    return from_json(do_benchmark(id, b.value("seconds", 8)));
  });

  srv.route("GET", "/api/benchmarks", [&](const HttpReq&) {
    json arr = json::array();
    for (auto& f : list_dir(g_home + "/benchmarks")) {
      if (!ends_with(f, ".json")) continue;
      try { arr.push_back(json::parse(read_file(g_home + "/benchmarks/" + f))); } catch (...) {}
    }
    return from_json(json{{"ok", true}, {"benchmarks", arr}});
  });

  srv.route("GET", "/api/logs", [&](const HttpReq& req) {
    auto q = req.query_params();
    int lines = q.count("lines") ? atoi(q["lines"].c_str()) : 120;
    std::string s = read_file(g_home + "/daemon.log");
    auto v = split(s, '\n');
    int from = std::max(0, (int)v.size() - lines);
    std::string out;
    for (int i = from; i < (int)v.size(); i++) out += v[i] + "\n";
    return HttpResp::text(out);
  });

  srv.route("POST", "/api/shutdown", [&](const HttpReq&) {
    logmsg("shutdown requested via API");
    new std::thread([]() {
      sleep(1);
      std::lock_guard<std::mutex> lk(g_mu);
      for (auto& kv : g_inst) {
        stop_instance(kv.second.get());
        if (!kv.second->frame_shm_name.empty()) shm_unlink(kv.second->frame_shm_name.c_str());
      }
      _exit(0);
    });
    return from_json(json{{"ok", true}});
  });

  if (!srv.start(port)) {
    fprintf(stderr, "stacklinuxd: cannot bind 127.0.0.1:%d: %s\n", port, strerror(errno));
    return 1;
  }
  // Autostart marked instances.
  for (auto& kv : g_inst)
    if (kv.second->autostart) start_instance(kv.second.get());
  srv.run();
  return 0;
}
