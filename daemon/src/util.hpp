// StackLinux daemon - common utilities (header-only).
#pragma once
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace sl {

inline int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
inline int64_t wall_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}
inline double now_us() {
  using namespace std::chrono;
  return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

inline std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && isspace((unsigned char)s[a])) a++;
  while (b > a && isspace((unsigned char)s[b - 1])) b--;
  return s.substr(a, b - a);
}
inline std::vector<std::string> split(const std::string& s, char d) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s) {
    if (c == d) { out.push_back(cur); cur.clear(); }
    else cur += c;
  }
  out.push_back(cur);
  return out;
}
inline bool starts_with(const std::string& s, const std::string& p) {
  return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}
inline bool ends_with(const std::string& s, const std::string& p) {
  return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}
inline std::string lower(std::string s) {
  for (auto& c : s) c = (char)tolower((unsigned char)c);
  return s;
}
inline std::string replace_all(std::string s, const std::string& a, const std::string& b) {
  if (a.empty()) return s;
  size_t pos = 0;
  while ((pos = s.find(a, pos)) != std::string::npos) { s.replace(pos, a.size(), b); pos += b.size(); }
  return s;
}

inline bool exists(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; }
inline bool is_dir(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }
inline int64_t file_size(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 ? st.st_size : -1; }

inline bool mkdirs(const std::string& p) {
  if (p.empty()) return false;
  std::string cur;
  for (size_t i = 0; i < p.size(); i++) {
    cur += p[i];
    if (p[i] == '/' || i + 1 == p.size()) {
      if (cur == "/") continue;
      if (!is_dir(cur)) { if (mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST) return false; }
    }
  }
  return true;
}

inline std::string read_file(const std::string& p, bool* ok = nullptr) {
  std::ifstream f(p, std::ios::binary);
  if (!f) { if (ok) *ok = false; return ""; }
  std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (ok) *ok = true;
  return s;
}
inline bool write_file(const std::string& p, const std::string& data) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  if (!f) return false;
  f.write(data.data(), (std::streamsize)data.size());
  return (bool)f;
}
inline uint64_t log_max_bytes() {
  const char* value = getenv("SL_LOG_MAX_MB");
  if (!value || !*value) return 8u * 1024u * 1024u;
  char* end = nullptr;
  unsigned long long mb = strtoull(value, &end, 10);
  if (end == value || *end != '\0' || mb == 0 || mb > UINT64_MAX / (1024u * 1024u))
    return 8u * 1024u * 1024u;
  return mb * 1024u * 1024u;
}
inline std::mutex& log_file_mutex() {
  static std::mutex mutex;
  return mutex;
}
inline bool rotate_log_file_locked(const std::string& p) {
  struct stat st {};
  if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode) ||
      static_cast<uint64_t>(st.st_size) <= log_max_bytes())
    return true;
  const std::string old = p + ".1";
  if (rename(p.c_str(), old.c_str()) != 0) return false;
  int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (fd < 0) return false;
  close(fd);
  return true;
}
inline bool rotate_log_file(const std::string& p) {
  std::lock_guard<std::mutex> lock(log_file_mutex());
  return rotate_log_file_locked(p);
}
inline bool append_file(const std::string& p, const std::string& data) {
  std::lock_guard<std::mutex> lock(log_file_mutex());
  if (!rotate_log_file_locked(p)) return false;
  int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (fd < 0) return false;
  size_t written = 0;
  while (written < data.size()) {
    ssize_t n = write(fd, data.data() + written, data.size() - written);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) { close(fd); return false; }
    written += static_cast<size_t>(n);
  }
  close(fd);
  return true;
}
inline std::vector<std::string> list_dir(const std::string& p) {
  std::vector<std::string> out;
  DIR* d = opendir(p.c_str());
  if (!d) return out;
  while (struct dirent* e = readdir(d)) {
    std::string n = e->d_name;
    if (n == "." || n == "..") continue;
    out.push_back(n);
  }
  closedir(d);
  std::sort(out.begin(), out.end());
  return out;
}

inline std::string base64_encode(const std::string& in) {
  static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  int val = 0, valb = -6;
  for (unsigned char c : in) {
    val = (val << 8) + c;
    valb += 8;
    while (valb >= 0) { out.push_back(tbl[(val >> valb) & 0x3F]); valb -= 6; }
  }
  if (valb > -6) out.push_back(tbl[((val << 8) >> (valb + 8)) & 0x3F]);
  while (out.size() % 4) out.push_back('=');
  return out;
}
inline std::string base64_decode(const std::string& in) {
  std::vector<int> T(256, -1);
  const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for (int i = 0; i < 64; i++) T[(unsigned char)tbl[i]] = i;
  std::string out;
  int val = 0, valb = -8;
  for (unsigned char c : in) {
    if (T[c] == -1) continue;
    val = (val << 6) + T[c];
    valb += 6;
    if (valb >= 0) { out.push_back(char((val >> valb) & 0xFF)); valb -= 8; }
  }
  return out;
}
inline std::string random_hex(int n) {
  static const char* h = "0123456789abcdef";
  std::string s;
  for (int i = 0; i < n; i++) s += h[rand() % 16];
  return s;
}

struct ProcResult {
  int exit_code = -1;
  bool timed_out = false;
  bool spawn_error = false;
  std::string out;  // stdout (binary safe)
  std::string err;  // stderr
};

// Run a program directly (no shell). Streams stdin, captures stdout/stderr with a timeout.
inline ProcResult run(const std::vector<std::string>& argv, int timeout_ms, const std::string& input = "",
                      const std::map<std::string, std::string>& env = {}) {
  ProcResult r;
  if (argv.empty()) { r.spawn_error = true; return r; }
  int in_p[2], out_p[2], err_p[2];
  if (pipe(in_p) || pipe(out_p) || pipe(err_p)) { r.spawn_error = true; return r; }
  pid_t pid = fork();
  if (pid < 0) { r.spawn_error = true; return r; }
  if (pid == 0) {
    dup2(in_p[0], 0); dup2(out_p[1], 1); dup2(err_p[1], 2);
    close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]); close(err_p[0]); close(err_p[1]);
    for (auto& kv : env) setenv(kv.first.c_str(), kv.second.c_str(), 1);
    std::vector<char*> cargv;
    for (auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
    cargv.push_back(nullptr);
    execvp(cargv[0], cargv.data());
    _exit(127);
  }
  close(in_p[0]); close(out_p[1]); close(err_p[1]);
  fcntl(in_p[1], F_SETFL, O_NONBLOCK);
  fcntl(out_p[0], F_SETFL, O_NONBLOCK);
  fcntl(err_p[0], F_SETFL, O_NONBLOCK);
  size_t written = 0;
  int64_t deadline = now_ms() + timeout_ms;
  bool out_open = true, err_open = true;
  if (input.empty()) { close(in_p[1]); in_p[1] = -1; }
  while (out_open || err_open || in_p[1] >= 0) {
    if (now_ms() > deadline) { r.timed_out = true; break; }
    struct pollfd pf[3];
    int n = 0;
    int i_in = -1, i_out = -1, i_err = -1;
    if (in_p[1] >= 0) { i_in = n; pf[n].fd = in_p[1]; pf[n].events = POLLOUT; n++; }
    if (out_open) { i_out = n; pf[n].fd = out_p[0]; pf[n].events = POLLIN; n++; }
    if (err_open) { i_err = n; pf[n].fd = err_p[0]; pf[n].events = POLLIN; n++; }
    int pr = poll(pf, n, 100);
    if (pr <= 0) continue;
    if (i_in >= 0 && (pf[i_in].revents & (POLLOUT | POLLERR | POLLHUP))) {
      ssize_t w = write(in_p[1], input.data() + written, std::min<size_t>(input.size() - written, 65536));
      if (w > 0) written += (size_t)w;
      if (w < 0 && errno != EAGAIN && errno != EINTR) { close(in_p[1]); in_p[1] = -1; }
      if (written >= input.size()) { close(in_p[1]); in_p[1] = -1; }
    }
    char buf[65536];
    if (i_out >= 0 && (pf[i_out].revents & (POLLIN | POLLHUP | POLLERR))) {
      ssize_t k = read(out_p[0], buf, sizeof(buf));
      if (k > 0) r.out.append(buf, (size_t)k);
      else if (k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR)) out_open = false;
    }
    if (i_err >= 0 && (pf[i_err].revents & (POLLIN | POLLHUP | POLLERR))) {
      ssize_t k = read(err_p[0], buf, sizeof(buf));
      if (k > 0) r.err.append(buf, (size_t)k);
      else if (k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR)) err_open = false;
    }
  }
  if (in_p[1] >= 0) close(in_p[1]);
  close(out_p[0]); close(err_p[0]);
  if (r.timed_out) { kill(pid, SIGKILL); }
  int st = 0;
  waitpid(pid, &st, 0);
  r.exit_code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
  return r;
}

}  // namespace sl
