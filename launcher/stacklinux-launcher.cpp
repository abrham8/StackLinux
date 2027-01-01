#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#ifdef HAVE_XFT
#include <X11/Xft/Xft.h>
#endif
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

struct Json {
  char type = 'n';
  std::string text;
  std::vector<Json> array;
  std::map<std::string, Json> object;

  const Json& get(const std::string& key) const {
    static const Json empty;
    auto it = object.find(key);
    return it == object.end() ? empty : it->second;
  }
};

class JsonParser {
 public:
  explicit JsonParser(const std::string& input) : input_(input) {}

  Json parse() {
    skip_space();
    Json value = parse_value();
    skip_space();
    if (pos_ != input_.size()) fail();
    return value;
  }

 private:
  const std::string& input_;
  size_t pos_ = 0;

  void fail() const { throw std::runtime_error("invalid JSON"); }

  void skip_space() {
    while (pos_ < input_.size() && std::isspace(static_cast<unsigned char>(input_[pos_]))) ++pos_;
  }

  char take() {
    if (pos_ >= input_.size()) fail();
    return input_[pos_++];
  }

  std::string parse_string() {
    if (take() != '"') fail();
    std::string result;
    while (pos_ < input_.size()) {
      char c = take();
      if (c == '"') return result;
      if (c != '\\') {
        result += c;
        continue;
      }
      c = take();
      switch (c) {
        case '"': case '\\': case '/': result += c; break;
        case 'b': result += '\b'; break;
        case 'f': result += '\f'; break;
        case 'n': result += '\n'; break;
        case 'r': result += '\r'; break;
        case 't': result += '\t'; break;
        case 'u':
          for (int i = 0; i < 4; ++i) {
            if (!std::isxdigit(static_cast<unsigned char>(take()))) fail();
          }
          result += '?';
          break;
        default: fail();
      }
    }
    fail();
    return result;
  }

  Json parse_value() {
    skip_space();
    if (pos_ >= input_.size()) fail();
    Json result;
    char c = input_[pos_];
    if (c == '"') {
      result.type = 's';
      result.text = parse_string();
    } else if (c == '{') {
      result.type = 'o';
      ++pos_;
      skip_space();
      if (pos_ < input_.size() && input_[pos_] == '}') {
        ++pos_;
        return result;
      }
      for (;;) {
        skip_space();
        if (pos_ >= input_.size() || input_[pos_] != '"') fail();
        std::string key = parse_string();
        skip_space();
        if (take() != ':') fail();
        result.object[key] = parse_value();
        skip_space();
        char delimiter = take();
        if (delimiter == '}') return result;
        if (delimiter != ',') fail();
      }
    } else if (c == '[') {
      result.type = 'a';
      ++pos_;
      skip_space();
      if (pos_ < input_.size() && input_[pos_] == ']') {
        ++pos_;
        return result;
      }
      for (;;) {
        result.array.push_back(parse_value());
        skip_space();
        char delimiter = take();
        if (delimiter == ']') return result;
        if (delimiter != ',') fail();
      }
    } else {
      result.type = 'p';
      size_t start = pos_;
      while (pos_ < input_.size() && input_[pos_] != ',' && input_[pos_] != ']' &&
             input_[pos_] != '}' && !std::isspace(static_cast<unsigned char>(input_[pos_]))) ++pos_;
      if (start == pos_) fail();
      result.text = input_.substr(start, pos_ - start);
    }
    return result;
  }
};

struct Instance {
  std::string id;
  std::string name;
  std::string state;
  std::string boot_error;
  std::string backend = "qemu";
  std::string renderer;
  int width = 0;
  int height = 0;
  int cpus = 0;
  int mem_mb = 0;
  std::string mac;
  int boot_progress = 0;
  int pid = 0;
  int adb_port = 0;
  double cpu_pct = 0.0;
  long long rss_kb = -1;
  long long last_frame_age_ms = -1;
};

struct App {
  std::string package;
  std::string label;
};

struct AppsResult {
  std::mutex mutex;
  bool ready = false;
  bool success = false;
  std::string instance_id;
  std::string error;
  std::vector<App> apps;
};

struct HttpResponse {
  int status = 0;
  std::string body;
};

std::string g_host = "127.0.0.1";
int g_port = 19400;
std::vector<Instance> g_instances;
std::vector<App> g_apps;
std::string g_apps_attempted_id;
int g_selected = -1;
int g_selected_app = -1;
bool g_shortcut_pending = false;
int g_instance_scroll = 0;
int g_app_scroll = 0;
std::string g_name;
std::string g_search;
std::string g_status = "Connecting to daemon...";
bool g_name_focused = false;
bool g_search_focused = false;
bool g_own_window_mode = false;
bool g_show_instances = true;
bool g_farm_view = false;
int g_farm_count = 2;
int g_tab = 0;
bool g_action_pending = false;
bool g_action_reported = false;
int g_mouse_x = -1;
int g_mouse_y = -1;
int g_menu_instance = -1;
int g_window_size_preset = 1;

const char* window_size_preset_name(int preset) {
  if (preset == 0) return "Small 640x480";
  if (preset == 2) return "Large 1280x800";
  return "Medium 900x700";
}

struct ActionResult {
  std::mutex mutex;
  bool ready = false;
  std::string message;
};

std::shared_ptr<ActionResult> g_action_result;
std::shared_ptr<AppsResult> g_apps_result;
bool g_apps_pending = false;

constexpr int kThumbWidth = 160;
constexpr int kThumbHeight = 120;
struct ThumbImage {
  int width = 0;
  int height = 0;
  std::vector<unsigned char> rgb;
};
std::mutex g_thumb_mutex;
std::map<std::string, ThumbImage> g_thumbs;
std::atomic<bool> g_thumb_fetch_active{false};
std::atomic<bool> g_thumb_updated{false};

std::string json_escape(const std::string& input) {
  std::string result;
  for (unsigned char c : input) {
    if (c == '"' || c == '\\') {
      result += '\\';
      result += static_cast<char>(c);
    } else if (c == '\n') {
      result += "\\n";
    } else if (c == '\r') {
      result += "\\r";
    } else if (c < 0x20) {
      result += ' ';
    } else {
      result += static_cast<char>(c);
    }
  }
  return result;
}

std::string url_encode(const std::string& input) {
  static const char hex[] = "0123456789ABCDEF";
  std::string result;
  for (unsigned char c : input) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      result += static_cast<char>(c);
    } else {
      result += '%';
      result += hex[c >> 4];
      result += hex[c & 15];
    }
  }
  return result;
}

bool http_request(const std::string& method, const std::string& path, const std::string& body,
                  HttpResponse& response, int timeout_seconds = 1,
                  const std::string& host = g_host, int port = g_port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  timeval timeout{timeout_seconds, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(static_cast<uint16_t>(port));
  if (inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1 ||
      connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    close(fd);
    return false;
  }
  std::string request = method + " " + path + " HTTP/1.1\r\nHost: " + host + ":" +
                        std::to_string(port) +
                        "\r\nContent-Type: application/json\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
  size_t sent = 0;
  while (sent < request.size()) {
    ssize_t count = send(fd, request.data() + sent, request.size() - sent, MSG_NOSIGNAL);
    if (count <= 0) {
      close(fd);
      return false;
    }
    sent += static_cast<size_t>(count);
  }
  std::string raw;
  char buffer[8192];
  for (;;) {
    ssize_t count = recv(fd, buffer, sizeof(buffer), 0);
    if (count <= 0) break;
    raw.append(buffer, static_cast<size_t>(count));
    if (raw.size() > 2 * 1024 * 1024) break;
  }
  close(fd);
  size_t separator = raw.find("\r\n\r\n");
  if (separator == std::string::npos) return false;
  size_t line_end = raw.find("\r\n");
  if (line_end == std::string::npos) return false;
  response.status = std::atoi(raw.c_str() + 9);
  response.body = raw.substr(separator + 4);
  return response.status > 0;
}

bool request_json(const std::string& method, const std::string& path, const std::string& body,
                  Json& result) {
  HttpResponse response;
  if (!http_request(method, path, body, response)) {
    g_status = "Daemon not running at " + g_host + ":" + std::to_string(g_port);
    return false;
  }
  try {
    result = JsonParser(response.body).parse();
  } catch (...) {
    g_status = "Daemon returned invalid JSON (HTTP " + std::to_string(response.status) + ")";
    return false;
  }
  if (response.status < 200 || response.status >= 300) {
    const Json& error = result.get("error");
    g_status = error.type == 's' ? error.text : "Request failed (HTTP " + std::to_string(response.status) + ")";
    return false;
  }
  const Json& ok = result.get("ok");
  if (ok.type == 'p' && ok.text == "false") {
    const Json& error = result.get("error");
    g_status = error.type == 's' ? error.text : "Request failed";
    return false;
  }
  return true;
}

void load_window_size_preset() {
  Json result;
  if (!request_json("GET", "/api/window-size", "", result)) return;
  const Json& preset = result.get("preset");
  if (preset.type == 's' && preset.text == "small") g_window_size_preset = 0;
  else if (preset.type == 's' && preset.text == "large") g_window_size_preset = 2;
  else g_window_size_preset = 1;
}

bool save_window_size_preset() {
  const char* preset = g_window_size_preset == 0 ? "small" :
                       g_window_size_preset == 2 ? "large" : "medium";
  Json result;
  return request_json("POST", "/api/window-size",
                      std::string("{\"preset\":\"") + preset + "\"}", result);
}

std::string json_string(const Json& value, const std::string& fallback = "") {
  return value.type == 's' ? value.text : fallback;
}

int json_integer(const Json& value) {
  if (value.type != 'p') return 0;
  char* end = nullptr;
  long number = std::strtol(value.text.c_str(), &end, 10);
  return end != value.text.c_str() && *end == '\0' && number > 0 && number <= 100000
             ? static_cast<int>(number)
             : 0;
}

int json_count(const Json& value, int fallback = 0) {
  if (value.type != 'p') return fallback;
  char* end = nullptr;
  long number = std::strtol(value.text.c_str(), &end, 10);
  return end != value.text.c_str() && *end == '\0' && number >= -2147483647L && number <= 2147483647L
             ? static_cast<int>(number)
             : fallback;
}

double json_double(const Json& value, double fallback = 0.0) {
  if (value.type != 'p') return fallback;
  char* end = nullptr;
  double number = std::strtod(value.text.c_str(), &end);
  return end != value.text.c_str() && *end == '\0' ? number : fallback;
}

std::vector<int> filtered_instances() {
  std::vector<int> matches;
  std::string query = g_search;
  std::transform(query.begin(), query.end(), query.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  for (size_t i = 0; i < g_instances.size(); ++i) {
    const Instance& instance = g_instances[i];
    std::string name = instance.name;
    std::string backend = instance.backend;
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(backend.begin(), backend.end(), backend.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (query.empty() || name.find(query) != std::string::npos ||
        backend.find(query) != std::string::npos) {
      matches.push_back(static_cast<int>(i));
    }
  }
  return matches;
}

void load_apps(bool force = false) {
  if (g_selected < 0 || g_selected >= static_cast<int>(g_instances.size())) {
    g_apps.clear();
    g_apps_attempted_id.clear();
    return;
  }
  const Instance& instance = g_instances[static_cast<size_t>(g_selected)];
  if (instance.state != "online") {
    g_apps.clear();
    g_apps_attempted_id.clear();
    return;
  }
  if (g_apps_pending || (!force && g_apps_attempted_id == instance.id)) return;
  const std::string id = instance.id;
  const std::string host = g_host;
  const int port = g_port;
  g_apps.clear();
  g_apps_attempted_id = id;
  g_apps_pending = true;
  auto result_state = std::make_shared<AppsResult>();
  result_state->instance_id = id;
  g_apps_result = result_state;
  if (!g_action_pending) g_status = "Loading apps for " + id + "...";
  std::thread([result_state, host, port, id]() {
    std::string error;
    std::vector<App> apps;
    HttpResponse response;
    bool success = false;
    const std::string path = "/api/instances/" + url_encode(id) + "/apps";
    if (!http_request("GET", path, "", response, 60, host, port)) {
      error = "Daemon not running at " + host + ":" + std::to_string(port);
    } else if (response.status < 200 || response.status >= 300) {
      try {
        Json parsed = JsonParser(response.body).parse();
        const Json& message = parsed.get("error");
        error = message.type == 's' ? message.text : "Could not load apps (HTTP " + std::to_string(response.status) + ")";
      } catch (...) {
        error = "Daemon returned invalid JSON";
      }
    } else {
      try {
        Json parsed = JsonParser(response.body).parse();
        const Json& values = parsed.get("apps");
        if (values.type != 'a') {
          error = "Daemon response did not contain an app list";
        } else {
          for (const Json& item : values.array) {
            if (item.type == 's') {
              apps.push_back({item.text, item.text});
            } else {
              std::string package = json_string(item.get("package"));
              if (!package.empty()) apps.push_back({package, json_string(item.get("label"), package)});
            }
          }
          success = true;
        }
      } catch (...) {
        error = "Daemon returned invalid JSON";
      }
    }
    std::lock_guard<std::mutex> lock(result_state->mutex);
    result_state->apps = std::move(apps);
    result_state->error = std::move(error);
    result_state->success = success;
    result_state->ready = true;
  }).detach();
}

bool refresh_instances(bool force_apps = false) {
  Json result;
  if (!request_json("GET", "/api/instances", "", result)) return false;
  const Json& instances = result.get("instances");
  if (instances.type != 'a') {
    g_status = "Daemon response did not contain an instance list";
    return false;
  }
  std::string old_id = g_selected >= 0 && g_selected < static_cast<int>(g_instances.size())
                           ? g_instances[g_selected].id
                           : "";
  std::string old_state = g_selected >= 0 && g_selected < static_cast<int>(g_instances.size())
                              ? g_instances[g_selected].state
                              : "";
  std::vector<Instance> updated;
  for (const Json& item : instances.array) {
    std::string id = json_string(item.get("id"));
    if (!id.empty()) {
      updated.push_back({id, json_string(item.get("name"), id),
                         json_string(item.get("state"), "unknown"),
                         json_string(item.get("boot_error")),
                         json_string(item.get("backend"), "qemu"),
                         json_string(item.get("renderer")),
                         json_integer(item.get("width")), json_integer(item.get("height")),
                         json_integer(item.get("cpus")), json_integer(item.get("mem_mb")),
                         json_string(item.get("mac")), json_count(item.get("boot_progress")),
                         json_count(item.get("pid")), json_count(item.get("adb_port")),
                         json_double(item.get("cpu_pct")), (long long)json_count(item.get("rss_kb"), -1),
                         (long long)json_count(item.get("last_frame_age_ms"), -1)});
    }
  }
  g_instances = std::move(updated);
  g_selected = -1;
  for (size_t i = 0; i < g_instances.size(); ++i) {
    if (g_instances[i].id == old_id) {
      g_selected = static_cast<int>(i);
      break;
    }
  }
  if (g_selected < 0 && !g_instances.empty()) g_selected = 0;
  if (g_selected < 0) {
    g_apps.clear();
    g_apps_attempted_id.clear();
  } else {
    const Instance& selected = g_instances[static_cast<size_t>(g_selected)];
    if (selected.state != "online") {
      g_apps.clear();
      g_apps_attempted_id.clear();
    } else if (force_apps || g_apps_attempted_id != selected.id || old_state != selected.state) {
      load_apps(force_apps);
    }
  }
  if (g_status == "Connecting to daemon..." || g_status.rfind("Daemon", 0) == 0 ||
      g_status.rfind("Request failed", 0) == 0) {
    g_status = "Connected - " + std::to_string(g_instances.size()) + " instance(s)";
  }
  return true;
}

void action_request(const std::string& method, const std::string& path, const std::string& body,
                    const std::string& action, const std::string& success_message = "") {
  if (g_action_pending) {
    g_status = "Please wait for the current action";
    return;
  }
  g_action_pending = true;
  g_status = action + " in progress...";
  g_action_result = std::make_shared<ActionResult>();
  const std::shared_ptr<ActionResult> result_state = g_action_result;
  const std::string host = g_host;
  const int port = g_port;
  std::thread([result_state, method, path, body, action, success_message, host, port]() {
    std::string message;
    HttpResponse response;
    Json result;
    if (!http_request(method, path, body, response, 600, host, port)) {
      message = "Daemon not running at " + host + ":" + std::to_string(port);
    } else {
      try {
        result = JsonParser(response.body).parse();
        if (response.status < 200 || response.status >= 300) {
          const Json& error = result.get("error");
          message = error.type == 's' ? error.text : "Request failed (HTTP " + std::to_string(response.status) + ")";
        } else if (result.get("ok").type == 'p' && result.get("ok").text == "false") {
          const Json& error = result.get("error");
          message = error.type == 's' ? error.text : "Request failed";
        } else {
          const Json& state = result.get("state");
          message = success_message.empty()
                        ? action + (state.type == 's' ? ": " + state.text : " succeeded")
                        : success_message;
        }
      } catch (...) {
        message = "Daemon returned invalid JSON";
      }
    }
    std::lock_guard<std::mutex> lock(result_state->mutex);
    result_state->message = std::move(message);
    result_state->ready = true;
  }).detach();
}

void action_all_instances(bool start) {
  if (g_action_pending) {
    g_status = "Please wait for the current action";
    return;
  }
  if (g_instances.empty()) {
    g_status = "No instances to " + std::string(start ? "start" : "stop");
    return;
  }
  std::vector<std::string> ids;
  for (const Instance& instance : g_instances) {
    if ((start && instance.state != "online") || (!start && instance.state == "online")) {
      ids.push_back(instance.id);
    }
  }
  if (ids.empty()) {
    g_status = start ? "All instances are already running" : "All instances are already stopped";
    return;
  }
  const std::string host = g_host;
  const int port = g_port;
  const std::string action = start ? "Start all" : "Stop all";
  g_action_pending = true;
  g_action_result = std::make_shared<ActionResult>();
  const std::shared_ptr<ActionResult> result_state = g_action_result;
  g_status = action + " in progress...";
  std::thread([result_state, ids, host, port, start, action]() {
    int succeeded = 0;
    for (const std::string& id : ids) {
      HttpResponse response;
      const std::string path = "/api/instances/" + url_encode(id) +
                               (start ? "/start" : "/stop");
      if (!http_request("POST", path, "{}", response, 600, host, port) ||
          response.status < 200 || response.status >= 300) {
        continue;
      }
      try {
        const Json result = JsonParser(response.body).parse();
        if (result.get("ok").type != 'p' || result.get("ok").text != "false") ++succeeded;
      } catch (...) {
      }
    }
    std::lock_guard<std::mutex> lock(result_state->mutex);
    result_state->message = action + ": " + std::to_string(succeeded) + " of " +
                            std::to_string(ids.size()) + " succeeded";
    result_state->ready = true;
  }).detach();
}

void create_instance() {
  if (g_name.empty()) {
    g_name = "New instance";
  }
  Json result;
  if (request_json("POST", "/api/instances", "{\"name\":\"" + json_escape(g_name) + "\"}", result)) {
    g_name.clear();
    g_name_focused = false;
    g_status = "Instance created";
    refresh_instances();
  }
}

void open_selected_app_window() {
  if (g_selected < 0 || g_selected >= static_cast<int>(g_instances.size())) {
    g_status = "Select an instance first";
    return;
  }
  const Instance& instance = g_instances[static_cast<size_t>(g_selected)];
  if (!g_own_window_mode) {
    g_status = "Enable own-window mode in Settings first";
    return;
  }
  if (g_selected_app < 0 || g_selected_app >= static_cast<int>(g_apps.size())) {
    g_status = "Select an app from the Apps tab first";
    return;
  }
  const std::string id = url_encode(instance.id);
  const App& app = g_apps[static_cast<size_t>(g_selected_app)];
  if (instance.backend == "waydroid") {
    action_request("POST", "/api/instances/" + id + "/launch",
                   "{\"package\":\"" + json_escape(app.package) + "\"}",
                   "Open " + app.package + " in its own window");
  } else {
    action_request("POST", "/api/instances/" + id + "/own-window",
                   "{\"package\":\"" + json_escape(app.package) + "\",\"label\":\"" +
                       json_escape(app.label) + "\"}",
                   "Open " + app.label + " in its own window",
                   "Opened " + app.label + " in its own window");
  }
}

void create_desktop_shortcut() {
  if (g_selected < 0 || g_selected >= static_cast<int>(g_instances.size())) {
    g_status = "Select an instance first";
    return;
  }
  if (g_selected_app < 0 || g_selected_app >= static_cast<int>(g_apps.size())) {
    g_status = "Select an app from the Apps tab first";
    return;
  }
  const Instance& instance = g_instances[static_cast<size_t>(g_selected)];
  if (g_apps_attempted_id != instance.id) {
    g_status = "Apps are still loading for this instance";
    return;
  }
  const App& app = g_apps[static_cast<size_t>(g_selected_app)];
  pid_t child = fork();
  if (child == 0) {
    execlp("bash", "bash", "scripts/make-shortcut.sh", instance.id.c_str(),
           app.package.c_str(), app.label.c_str(), static_cast<char*>(nullptr));
    _exit(127);
  }
  if (child < 0) {
    g_status = "Could not create desktop shortcut";
    return;
  }
  int status = 0;
  pid_t waited;
  do {
    waited = waitpid(child, &status, 0);
  } while (waited < 0 && errno == EINTR);
  g_status = waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0
                 ? "Desktop shortcut created for " + app.label
                 : "Could not create desktop shortcut";
}

// The viewer lives next to the launcher in a full tree (build/), but
// scripts/install.sh also puts a copy in bin/. An AppImage unpacks into a data
// folder and starts the launcher from there. So try every place it can be.
std::vector<std::string> viewer_candidates() {
  std::vector<std::string> out;
  char self[4096];
  ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
  if (n > 0) {
    self[n] = 0;
    std::string dir(self);
    auto slash = dir.find_last_of('/');
    if (slash != std::string::npos) {
      std::string root = dir.substr(0, slash);
      out.push_back(root + "/build/stacklinux-viewer");
      out.push_back(root + "/bin/stacklinux-viewer");
    }
  }
  out.push_back("build/stacklinux-viewer");
  out.push_back("bin/stacklinux-viewer");
  return out;
}

void run_viewer_by_id(const std::string& id) {
  pid_t child = fork();
  if (child == 0) {
    for (const std::string& path : viewer_candidates()) {
      execl(path.c_str(), "stacklinux-viewer", "--instance", id.c_str(),
            static_cast<char*>(nullptr));
    }
    _exit(127);
  }
  if (child < 0) {
    g_status = "Could not start the viewer";
  } else {
    g_status = "Opening viewer for " + id;
  }
}

void run_viewer() {
  if (g_selected < 0 || g_selected >= static_cast<int>(g_instances.size())) return;
  run_viewer_by_id(g_instances[g_selected].id);
}

void fetch_thumbnails(const std::vector<std::string> ids, const std::string host, int port) {
  for (const std::string& id : ids) {
    HttpResponse response;
    const std::string path = "/api/instances/" + url_encode(id) + "/thumbnail?width=" +
                             std::to_string(kThumbWidth) + "&height=" +
                             std::to_string(kThumbHeight);
    const bool ok = http_request("GET", path, "", response, 2, host, port) &&
                    response.status >= 200 && response.status < 300 &&
                    response.body.size() ==
                        static_cast<size_t>(kThumbWidth) * kThumbHeight * 3;
    std::lock_guard<std::mutex> lock(g_thumb_mutex);
    if (ok) {
      ThumbImage image;
      image.width = kThumbWidth;
      image.height = kThumbHeight;
      image.rgb.assign(response.body.begin(), response.body.end());
      g_thumbs[id] = std::move(image);
    } else {
      g_thumbs.erase(id);
    }
  }
  g_thumb_updated = true;
  g_thumb_fetch_active = false;
}

void start_farm(int count) {
  const std::string body = "{\"count\":" + std::to_string(count) + "}";
  action_request("POST", "/api/farm/start", body, "Start farm",
                 "Farm start requested for " + std::to_string(count) + " instance(s)");
}

struct Color {
  unsigned long value;
};

#ifdef HAVE_XFT
XftDraw* g_xft_draw = nullptr;
std::map<std::pair<int, bool>, XftFont*> g_xft_fonts;
std::map<unsigned long, XftColor> g_xft_colors;
#endif

Color color(Display* display, int screen, const char* hex) {
  XColor parsed{};
  Colormap map = DefaultColormap(display, screen);
  if (XParseColor(display, map, hex, &parsed) && XAllocColor(display, map, &parsed)) {
    return {parsed.pixel};
  }
  return {BlackPixel(display, screen)};
}

void rounded_rect(Display* display, Window window, GC gc, Color fill, int x, int y, int width,
                  int height, int radius) {
  if (width <= 0 || height <= 0) return;
  radius = std::max(0, std::min(radius, std::min(width, height) / 2));
  XSetForeground(display, gc, fill.value);
  if (radius == 0) {
    XFillRectangle(display, window, gc, x, y, static_cast<unsigned int>(width),
                   static_cast<unsigned int>(height));
    return;
  }
  const unsigned int diameter = static_cast<unsigned int>(radius * 2);
  XFillRectangle(display, window, gc, x + radius, y, static_cast<unsigned int>(width - radius * 2),
                 static_cast<unsigned int>(height));
  XFillRectangle(display, window, gc, x, y + radius, static_cast<unsigned int>(width),
                 static_cast<unsigned int>(height - radius * 2));
  XFillArc(display, window, gc, x, y, diameter, diameter, 90 * 64, 90 * 64);
  XFillArc(display, window, gc, x + width - radius * 2, y, diameter, diameter, 0, 90 * 64);
  XFillArc(display, window, gc, x, y + height - radius * 2, diameter, diameter,
           180 * 64, 90 * 64);
  XFillArc(display, window, gc, x + width - radius * 2, y + height - radius * 2, diameter,
           diameter, 270 * 64, 90 * 64);
}

void rounded_border(Display* display, Window window, GC gc, Color stroke, int x, int y, int width,
                    int height, int radius) {
  if (width <= 0 || height <= 0) return;
  radius = std::max(0, std::min(radius, std::min(width, height) / 2));
  XSetForeground(display, gc, stroke.value);
  if (radius == 0) {
    XDrawRectangle(display, window, gc, x, y, static_cast<unsigned int>(width - 1),
                   static_cast<unsigned int>(height - 1));
    return;
  }
  const unsigned int diameter = static_cast<unsigned int>(radius * 2);
  XDrawLine(display, window, gc, x + radius, y, x + width - radius - 1, y);
  XDrawLine(display, window, gc, x + radius, y + height - 1, x + width - radius - 1,
            y + height - 1);
  XDrawLine(display, window, gc, x, y + radius, x, y + height - radius - 1);
  XDrawLine(display, window, gc, x + width - 1, y + radius, x + width - 1,
            y + height - radius - 1);
  XDrawArc(display, window, gc, x, y, diameter, diameter, 90 * 64, 90 * 64);
  XDrawArc(display, window, gc, x + width - diameter, y, diameter, diameter, 0, 90 * 64);
  XDrawArc(display, window, gc, x, y + height - diameter, diameter, diameter, 180 * 64, 90 * 64);
  XDrawArc(display, window, gc, x + width - diameter, y + height - diameter, diameter,
           diameter, 270 * 64, 90 * 64);
}

void text(Display* display, Window window, GC gc, int x, int y, const std::string& value,
          size_t max_chars, int pixel_size, bool medium);

void phone_thumbnail(Display* display, Window window, GC gc, Color frame, Color screen,
                     Color accent, Color stroke, int x, int y, int width, int height,
                     const std::string& initial) {
  rounded_rect(display, window, gc, frame, x, y, width, height, std::max(5, width / 5));
  rounded_border(display, window, gc, stroke, x, y, width, height, std::max(5, width / 5));
  const int inset = std::max(3, width / 10);
  rounded_rect(display, window, gc, screen, x + inset, y + inset, width - inset * 2,
               height - inset * 2, std::max(3, width / 8));
  XSetForeground(display, gc, accent.value);
  rounded_rect(display, window, gc, accent, x + width / 3, y + height - inset - 4,
               width / 3, 2, 1);
  XSetForeground(display, gc, accent.value);
  text(display, window, gc, x + width / 2 - 3, y + height / 2 + 4, initial, 1, 13, true);
}

#ifdef HAVE_XFT
XftFont* xft_font(Display* display, int size, bool medium) {
  const std::pair<int, bool> key{size, medium};
  auto found = g_xft_fonts.find(key);
  if (found != g_xft_fonts.end()) return found->second;
  const std::string pattern = "sans:pixelsize=" + std::to_string(size) +
                              (medium ? ":weight=medium" : ":weight=regular");
  XftFont* font = XftFontOpenName(display, DefaultScreen(display), pattern.c_str());
  g_xft_fonts[key] = font;
  return font;
}

XftColor* xft_color(Display* display, unsigned long pixel) {
  auto found = g_xft_colors.find(pixel);
  if (found != g_xft_colors.end()) return &found->second;
  XColor source{};
  source.pixel = pixel;
  XQueryColor(display, DefaultColormap(display, DefaultScreen(display)), &source);
  XRenderColor render{source.red, source.green, source.blue, 0xffff};
  XftColor allocated{};
  if (!XftColorAllocValue(display, DefaultVisual(display, DefaultScreen(display)),
                          DefaultColormap(display, DefaultScreen(display)), &render, &allocated)) {
    return nullptr;
  }
  return &g_xft_colors.emplace(pixel, allocated).first->second;
}

void free_xft_resources(Display* display) {
  if (g_xft_draw) XftDrawDestroy(g_xft_draw);
  g_xft_draw = nullptr;
  for (auto& entry : g_xft_fonts) {
    if (entry.second) XftFontClose(display, entry.second);
  }
  g_xft_fonts.clear();
  for (auto& entry : g_xft_colors) {
    XftColorFree(display, DefaultVisual(display, DefaultScreen(display)),
                 DefaultColormap(display, DefaultScreen(display)), &entry.second);
  }
  g_xft_colors.clear();
}
#endif

void text(Display* display, Window window, GC gc, int x, int y, const std::string& value,
          size_t max_chars = 100, int pixel_size = 12, bool medium = false) {
  std::string clipped = value.substr(0, max_chars);
#ifdef HAVE_XFT
  XftFont* font = xft_font(display, pixel_size, medium);
  XGCValues values{};
  XGetGCValues(display, gc, GCForeground, &values);
  XftColor* foreground = xft_color(display, values.foreground);
  if (g_xft_draw && font && foreground) {
    XftDrawStringUtf8(g_xft_draw, foreground, font, x, y,
                      reinterpret_cast<const FcChar8*>(clipped.data()),
                      static_cast<int>(clipped.size()));
    return;
  }
#else
  (void)pixel_size;
  (void)medium;
#endif
  XDrawString(display, window, gc, x, y, clipped.c_str(), static_cast<int>(clipped.size()));
}

bool hovered(int x, int y, int width, int height) {
  return g_mouse_x >= x && g_mouse_x < x + width && g_mouse_y >= y && g_mouse_y < y + height;
}

void button(Display* display, Window window, GC gc, Color foreground, Color fill, Color hover,
            Color accent_hover, int x, int y, int width, const std::string& label) {
  static const Color accent_fill = color(display, DefaultScreen(display), "#3ddc84");
  const bool accent_action = fill.value == accent_fill.value;
  rounded_rect(display, window, gc,
               hovered(x, y, width, 34) ? (accent_action ? accent_hover : hover) : fill,
               x, y, width, 34, 9);
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, x + 10, y + 23, label, 26, 13, true);
}

void tool_icon(Display* display, Window window, GC gc, int index, int center_x, int center_y) {
  XSetLineAttributes(display, gc, 2, LineSolid, CapRound, JoinRound);
  switch (index) {
    case 0:
      XDrawLine(display, window, gc, center_x + 6, center_y, center_x - 5, center_y);
      XDrawLine(display, window, gc, center_x - 5, center_y, center_x, center_y - 5);
      XDrawLine(display, window, gc, center_x - 5, center_y, center_x, center_y + 5);
      break;
    case 1:
      XDrawLine(display, window, gc, center_x - 7, center_y - 1, center_x, center_y - 7);
      XDrawLine(display, window, gc, center_x, center_y - 7, center_x + 7, center_y - 1);
      XDrawLine(display, window, gc, center_x - 5, center_y - 2, center_x - 5, center_y + 6);
      XDrawLine(display, window, gc, center_x + 5, center_y - 2, center_x + 5, center_y + 6);
      XDrawLine(display, window, gc, center_x - 5, center_y + 6, center_x + 5, center_y + 6);
      break;
    case 2:
      XDrawRectangle(display, window, gc, center_x - 6, center_y - 5, 9, 10);
      XDrawRectangle(display, window, gc, center_x - 2, center_y - 3, 9, 10);
      break;
    case 3:
      XDrawArc(display, window, gc, center_x - 6, center_y - 6, 12, 12, 35 * 64, 285 * 64);
      XDrawLine(display, window, gc, center_x + 4, center_y - 6, center_x + 6, center_y - 1);
      XDrawLine(display, window, gc, center_x + 4, center_y - 6, center_x - 1, center_y - 5);
      break;
    case 4:
      XDrawLine(display, window, gc, center_x - 6, center_y - 2, center_x - 6, center_y - 6);
      XDrawLine(display, window, gc, center_x - 6, center_y - 6, center_x - 2, center_y - 6);
      XDrawLine(display, window, gc, center_x + 2, center_y - 6, center_x + 6, center_y - 6);
      XDrawLine(display, window, gc, center_x + 6, center_y - 6, center_x + 6, center_y - 2);
      XDrawLine(display, window, gc, center_x - 6, center_y + 2, center_x - 6, center_y + 6);
      XDrawLine(display, window, gc, center_x - 6, center_y + 6, center_x - 2, center_y + 6);
      XDrawLine(display, window, gc, center_x + 2, center_y + 6, center_x + 6, center_y + 6);
      XDrawLine(display, window, gc, center_x + 6, center_y + 6, center_x + 6, center_y + 2);
      break;
    case 5:
      XDrawRectangle(display, window, gc, center_x - 6, center_y - 5, 10, 10);
      XDrawLine(display, window, gc, center_x, center_y + 1, center_x + 7, center_y - 6);
      XDrawLine(display, window, gc, center_x + 3, center_y - 6, center_x + 7, center_y - 6);
      XDrawLine(display, window, gc, center_x + 7, center_y - 6, center_x + 7, center_y - 2);
      break;
    case 6:
      XDrawRectangle(display, window, gc, center_x - 8, center_y - 6, 16, 12);
      for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 3; ++column) {
          XDrawPoint(display, window, gc, center_x - 4 + column * 4, center_y - 2 + row * 4);
        }
      }
      break;
    case 7:
      XDrawArc(display, window, gc, center_x - 8, center_y - 8, 8, 8, 0, 360 * 64);
      XDrawArc(display, window, gc, center_x + 1, center_y - 5, 8, 8, 0, 360 * 64);
      XDrawArc(display, window, gc, center_x - 4, center_y + 2, 8, 8, 0, 360 * 64);
      XDrawLine(display, window, gc, center_x - 1, center_y - 4, center_x + 2, center_y - 2);
      XDrawLine(display, window, gc, center_x + 2, center_y + 2, center_x, center_y + 4);
      break;
    case 8:
      XDrawArc(display, window, gc, center_x - 7, center_y - 7, 14, 14, 0, 360 * 64);
      XDrawLine(display, window, gc, center_x, center_y - 3, center_x, center_y + 1);
      XDrawPoint(display, window, gc, center_x, center_y + 4);
      break;
  }
  XSetLineAttributes(display, gc, 1, LineSolid, CapButt, JoinMiter);
}

std::string farm_state_label(const std::string& state) {
  if (state == "online") return "running";
  if (state == "starting" || state == "booting") return "booting";
  if (state == "error") return "failed";
  if (state == "stopped" || state == "offline") return "stopped";
  return state.empty() ? "stopped" : state;
}

// Draw a raw RGB thumbnail into an XImage with nearest-neighbor scaling.
void draw_rgb_thumbnail(Display* display, Window window, GC gc, int x, int y, int w, int h,
                        const std::vector<unsigned char>& rgb, int sw, int sh) {
  if (sw <= 0 || sh <= 0 || rgb.size() < static_cast<size_t>(sw) * sh * 3 || w <= 0 || h <= 0)
    return;
  std::vector<unsigned char> pixels(static_cast<size_t>(w) * h * 4, 0);
  XImage* image = XCreateImage(display, DefaultVisual(display, DefaultScreen(display)),
                               static_cast<unsigned int>(DefaultDepth(display, DefaultScreen(display))),
                               ZPixmap, 0, reinterpret_cast<char*>(pixels.data()), w, h, 32, 0);
  if (!image) return;
  const int bytes = image->bits_per_pixel / 8;
  if (image->byte_order == LSBFirst && (bytes == 3 || bytes == 4)) {
    for (int py = 0; py < h; ++py) {
      const int sy = std::min(sh - 1, py * sh / h);
      unsigned char* row = pixels.data() + static_cast<size_t>(py) * image->bytes_per_line;
      for (int px = 0; px < w; ++px) {
        const int sx = std::min(sw - 1, px * sw / w);
        const unsigned char* src = rgb.data() + (static_cast<size_t>(sy) * sw + sx) * 3;
        unsigned char* dst = row + px * bytes;
        dst[0] = src[2];  // B
        dst[1] = src[1];  // G
        dst[2] = src[0];  // R
        if (bytes == 4) dst[3] = 0;
      }
    }
    XPutImage(display, window, gc, image, 0, 0, x, y,
              static_cast<unsigned int>(w), static_cast<unsigned int>(h));
  }
  image->data = nullptr;  // the vector owns the pixels
  XDestroyImage(image);
}

void draw_modern(Display* display, Window window, GC gc, int width, int height, Color background,
                 Color foreground, Color muted, Color accent, Color selected) {
  static const Color sidebar = color(display, DefaultScreen(display), "#10131a");
  static const Color surface = color(display, DefaultScreen(display), "#1c212b");
  static const Color raised = color(display, DefaultScreen(display), "#262c38");
  static const Color input = color(display, DefaultScreen(display), "#0d1016");
  static const Color line = color(display, DefaultScreen(display), "#252b38");
  static const Color faint = color(display, DefaultScreen(display), "#7f8799");
  static const Color hover = color(display, DefaultScreen(display), "#212733");
  static const Color accent_hover = color(display, DefaultScreen(display), "#5ae497");
  static const Color bright = color(display, DefaultScreen(display), "#fafbfe");
  static const Color on_accent = color(display, DefaultScreen(display), "#0a1f12");
  static const Color error_color = color(display, DefaultScreen(display), "#ff6b6b");
  const int left = 260;
  const int bottom = 100;
  const int right_x = std::max(left + 340, width - 300);
  const int main_x = left + 28;
  const int main_w = std::max(280, right_x - main_x - 16);
  const int rail_x = right_x + 16;
  const int rail_w = std::max(180, width - rail_x - 24);
  const int content_y = 216;

  XSetForeground(display, gc, background.value);
  XFillRectangle(display, window, gc, 0, 0, static_cast<unsigned int>(width),
                 static_cast<unsigned int>(height));
  XSetForeground(display, gc, sidebar.value);
  XFillRectangle(display, window, gc, 0, 0, left, static_cast<unsigned int>(height));
  XSetForeground(display, gc, line.value);
  XDrawLine(display, window, gc, left, 0, left, height - bottom);

  rounded_rect(display, window, gc, accent, 20, 19, 30, 30, 9);
  XSetForeground(display, gc, on_accent.value);
  text(display, window, gc, 28, 41, "S", 1, 18, true);
  XSetForeground(display, gc, bright.value);
  text(display, window, gc, 60, 42, "StackLinux", 24, 20, true);
  XSetForeground(display, gc, faint.value);
  text(display, window, gc, 20, 80, "INSTANCES", 14, 11, true);

  const std::vector<int> matches = filtered_instances();
  const int row_height = 74;
  const int list_y = 94;
  const int max_rows = std::max(0, (height - bottom - 250) / row_height);
  const int visible_rows = std::min(max_rows, std::max(0, static_cast<int>(matches.size()) -
                                                               g_instance_scroll));
  for (int row = 0; row < visible_rows; ++row) {
    const int index = matches[static_cast<size_t>(g_instance_scroll + row)];
    const int y = list_y + row * row_height;
    const Instance& item = g_instances[static_cast<size_t>(index)];
    const Color fill = index == g_selected ? selected :
                       (hovered(10, y, left - 20, 66) ? hover : surface);
    rounded_rect(display, window, gc, fill, 10, y, left - 20, 66, 10);
    rounded_border(display, window, gc, line, 10, y, left - 20, 66, 10);
    phone_thumbnail(display, window, gc, raised, input, accent, line, 20, y + 10, 44, 44,
                    item.name.empty() ? "?" : item.name.substr(0, 1));
    XSetForeground(display, gc, bright.value);
    text(display, window, gc, 76, y + 29, item.name, 22, 14, true);
    XSetForeground(display, gc, item.state == "online" ? accent.value : faint.value);
    XFillArc(display, window, gc, 77, y + 41, 7, 7, 0, 360 * 64);
    XSetForeground(display, gc, muted.value);
    const std::string status = item.state == "online"
                                   ? "Running" + (item.width > 0 && item.height > 0
                                                      ? " - " + std::to_string(item.width) + "x" +
                                                            std::to_string(item.height)
                                                      : "")
                                   : item.state == "error" ? "Error"
                                   : item.state == "starting" ? "Starting"
                                   : item.state == "booting" ? "Booting" : "Off";
    text(display, window, gc, 90, y + 50, status, 22, 11, false);
  }
  const int nav_y = std::max(list_y + visible_rows * row_height + 14, height - bottom - 176);
  XSetForeground(display, gc, muted.value);
  XDrawRectangle(display, window, gc, 21, nav_y - 13, 12, 12);
  XDrawLine(display, window, gc, 24, nav_y - 9, 30, nav_y - 9);
  XDrawLine(display, window, gc, 24, nav_y - 5, 30, nav_y - 5);
  XSetForeground(display, gc, g_show_instances && g_tab == 0 && !g_farm_view ? accent.value : muted.value);
  text(display, window, gc, 46, nav_y - 2, "All instances", 22, 13, true);
  XSetForeground(display, gc, (!g_farm_view && g_tab == 3 && !g_show_instances) ? accent.value : muted.value);
  text(display, window, gc, 46, nav_y + 27, "Game list", 22, 13, true);
  XSetForeground(display, gc, muted.value);
  XDrawArc(display, window, gc, 20, nav_y + 10, 14, 14, 35 * 64, 285 * 64);
  XDrawLine(display, window, gc, 30, nav_y + 21, 36, nav_y + 27);
  // Farm view entry: a small 2x2 grid icon next to the label.
  XSetForeground(display, gc, g_farm_view ? accent.value : muted.value);
  for (int row = 0; row < 2; ++row) {
    for (int column = 0; column < 2; ++column) {
      XDrawRectangle(display, window, gc, 20 + column * 8, nav_y + 40 + row * 8, 5, 5);
    }
  }
  text(display, window, gc, 46, nav_y + 56, "Farm", 22, 13, true);

  const int search_y = height - bottom - 76;
  rounded_rect(display, window, gc, input, 12, search_y, left - 24, 36, 10);
  rounded_border(display, window, gc, g_search_focused ? accent : line, 12, search_y,
                 left - 24, 36, 10);
  XSetForeground(display, gc, g_search_focused ? foreground.value : faint.value);
  text(display, window, gc, 22, search_y + 23,
       g_search.empty() ? "Search everything" : g_search, 26, 12, false);
  button(display, window, gc, foreground, raised, hover, accent_hover, 12,
         height - bottom - 34, 106, "Start");
  button(display, window, gc, foreground, raised, hover, accent_hover, 130,
         height - bottom - 34, 106, "Stop");

  int running_count = 0;
  for (const Instance& item : g_instances) if (item.state == "online") ++running_count;
  XSetForeground(display, gc, bright.value);
  text(display, window, gc, main_x, 58, g_farm_view ? "Farm" : "Instances", 18, 28, true);
  XSetForeground(display, gc, muted.value);
  text(display, window, gc, main_x, 84,
       g_farm_view
           ? std::to_string(g_instances.size()) + " instances  |  " +
                 std::to_string(running_count) +
                 " running  |  1 vCPU and 1.5 GB RAM each by default"
           : std::to_string(g_instances.size()) + " instances  |  " +
                 std::to_string(running_count) +
                 " running  |  Android version varies by instance",
       100, 13, false);
  const int action_y = 103;
  const int new_w = 126, action_w = 94, refresh_w = 92, gap = 10;
  if (g_farm_view) {
    for (int i = 0; i < 4; ++i) {
      const bool active = g_farm_count == i + 1;
      button(display, window, gc, active ? on_accent : foreground, active ? accent : raised,
             active ? accent_hover : hover, accent_hover, main_x + i * 40, action_y, 34,
             std::to_string(i + 1));
    }
    const int farm_x = main_x + 4 * 40 + 10;
    button(display, window, gc, on_accent, accent, accent_hover, accent_hover, farm_x, action_y,
           110, "Start farm");
    button(display, window, gc, foreground, raised, hover, accent_hover, farm_x + 118,
           action_y, 94, "Stop all");
    button(display, window, gc, foreground, raised, hover, accent_hover, farm_x + 220,
           action_y, refresh_w, "Refresh");
  } else {
    const std::string new_label = !g_name_focused ? "New instance" :
                                  (g_name.empty() ? "Type a name..." : g_name.substr(0, 12) + "...");
    button(display, window, gc, g_name_focused ? foreground : on_accent,
           g_name_focused ? input : accent, g_name_focused ? hover : accent_hover, accent_hover,
           main_x, action_y, new_w, new_label);
    button(display, window, gc, foreground, raised, hover, accent_hover,
           main_x + new_w + gap, action_y, action_w, "Start all");
    button(display, window, gc, foreground, raised, hover, accent_hover,
           main_x + new_w + gap * 2 + action_w, action_y, action_w, "Stop all");
    button(display, window, gc, foreground, raised, hover, accent_hover,
           main_x + new_w + gap * 3 + action_w * 2, action_y, refresh_w, "Refresh");
  }

  const char* tabs[] = {"Screen", "Game controls", "Macros", "Apps", "Settings"};
  const int tab_y = 158;
  const int tab_width = std::max(84, main_w / 5);
  XSetForeground(display, gc, line.value);
  XDrawLine(display, window, gc, main_x, 184, right_x - 16, 184);
  for (int i = 0; i < 5; ++i) {
    const int x = main_x + i * tab_width;
    const bool active = i == g_tab && !g_farm_view;
    XSetForeground(display, gc, active ? bright.value : muted.value);
    text(display, window, gc, x + 7, tab_y, tabs[i], 20, 13, active);
    if (active) {
      XSetForeground(display, gc, accent.value);
      rounded_rect(display, window, gc, accent, x + 4, 179, 54, 3, 2);
    }
  }

  if (g_farm_view) {
    const int columns = main_w >= 620 ? 2 : 1;
    const int tile_gap = 14, tile_h = 210;
    const int tile_w = (main_w - tile_gap * (columns - 1)) / columns;
    const int available_h = std::max(0, height - bottom - content_y - 16);
    const int rows = (available_h + tile_gap) / (tile_h + tile_gap);
    for (int row = 0; row < rows; ++row) {
      for (int column = 0; column < columns; ++column) {
        const int offset = row * columns + column;
        const int index = g_instance_scroll + offset;
        if (index >= static_cast<int>(g_instances.size())) continue;
        const Instance& item = g_instances[static_cast<size_t>(index)];
        const int x = main_x + column * (tile_w + tile_gap);
        const int y = content_y + row * (tile_h + tile_gap);
        const Color fill = hovered(x, y, tile_w, tile_h) ? hover : surface;
        rounded_rect(display, window, gc, fill, x, y, tile_w, tile_h, 12);
        rounded_border(display, window, gc, line, x, y, tile_w, tile_h, 12);
        rounded_rect(display, window, gc, input, x + 12, y + 12, kThumbWidth, kThumbHeight, 8);
        rounded_border(display, window, gc, line, x + 12, y + 12, kThumbWidth, kThumbHeight, 8);
        std::vector<unsigned char> thumb;
        int thumb_w = 0, thumb_h = 0;
        {
          std::lock_guard<std::mutex> lock(g_thumb_mutex);
          auto found = g_thumbs.find(item.id);
          if (found != g_thumbs.end()) {
            thumb = found->second.rgb;
            thumb_w = found->second.width;
            thumb_h = found->second.height;
          }
        }
        if (!thumb.empty()) {
          draw_rgb_thumbnail(display, window, gc, x + 12, y + 12, kThumbWidth, kThumbHeight,
                             thumb, thumb_w, thumb_h);
        } else {
          XSetForeground(display, gc, faint.value);
          text(display, window, gc, x + 22, y + 74,
               item.state == "online" ? "Waiting for frame" : "No live preview", 24, 12, false);
        }
        const int info_x = x + kThumbWidth + 22;
        const std::string state_label = farm_state_label(item.state);
        XSetForeground(display, gc, bright.value);
        text(display, window, gc, info_x, y + 32, item.name, 18, 15, true);
        XSetForeground(display, gc, state_label == "running" ? accent.value :
                                   state_label == "failed" ? error_color.value : muted.value);
        XFillArc(display, window, gc, info_x, y + 43, 8, 8, 0, 360 * 64);
        text(display, window, gc, info_x + 14, y + 51, state_label, 14, 12, true);
        const int progress = std::max(0, std::min(100, item.boot_progress));
        rounded_rect(display, window, gc, raised, info_x, y + 62, 112, 6, 3);
        if (progress > 0) {
          rounded_rect(display, window, gc, accent, info_x, y + 62,
                       std::max(6, 112 * progress / 100), 6, 3);
        }
        XSetForeground(display, gc, muted.value);
        text(display, window, gc, info_x, y + 88,
             "PID " + std::to_string(item.pid) + "  ADB " + std::to_string(item.adb_port), 22, 11,
             false);
        const std::string mem = item.rss_kb >= 0
                                    ? std::to_string(item.rss_kb / 1024) + " MB RAM"
                                    : "no process";
        char cpu[32];
        std::snprintf(cpu, sizeof cpu, "%.0f%% CPU", item.cpu_pct);
        text(display, window, gc, info_x, y + 106, mem + "  " + cpu, 22, 11, false);
        text(display, window, gc, info_x, y + 124,
             item.last_frame_age_ms >= 0
                 ? "Frame " + std::to_string(item.last_frame_age_ms) + " ms ago"
                 : "No frame yet",
             22, 11, false);
        button(display, window, gc, foreground, raised, hover, accent_hover, x + 12, y + 156,
               110, "Open window");
        button(display, window, gc, state_label == "running" ? foreground : on_accent,
               state_label == "running" ? raised : accent,
               state_label == "running" ? hover : accent_hover, accent_hover, x + 130, y + 156,
               66, "Start");
        button(display, window, gc, foreground, raised, hover, accent_hover, x + 204, y + 156,
               62, "Stop");
      }
    }
    if (g_instances.empty()) {
      XSetForeground(display, gc, muted.value);
      text(display, window, gc, main_x + 8, content_y + 30,
           "No instances yet. Use Start farm to boot several at once.", 70, 14, false);
    }
  } else if (g_show_instances && g_tab == 0) {
    const int columns = main_w >= 620 ? 2 : 1;
    const int card_gap = 16, card_h = 186;
    const int card_w = (main_w - card_gap * (columns - 1)) / columns;
    const int available_h = std::max(0, height - bottom - content_y - 16);
    const int rows = (available_h + card_gap) / (card_h + card_gap);
    for (int row = 0; row < rows; ++row) {
      for (int column = 0; column < columns; ++column) {
        const int offset = row * columns + column;
        if (g_instance_scroll + offset >= static_cast<int>(matches.size())) continue;
        const int index = matches[static_cast<size_t>(g_instance_scroll + offset)];
        const Instance& item = g_instances[static_cast<size_t>(index)];
        const int x = main_x + column * (card_w + card_gap);
        const int y = content_y + row * (card_h + card_gap);
        const Color fill = index == g_selected ? selected :
                           (hovered(x, y, card_w, card_h) ? hover : surface);
        rounded_rect(display, window, gc, fill, x, y, card_w, card_h, 12);
        rounded_border(display, window, gc, line, x, y, card_w, card_h, 12);
        phone_thumbnail(display, window, gc, raised, input, accent, line, x + 16, y + 18, 58, 94,
                        item.name.empty() ? "?" : item.name.substr(0, 1));
        XSetForeground(display, gc, bright.value);
        text(display, window, gc, x + 90, y + 38, item.name, 28, 17, true);
        XSetForeground(display, gc, item.state == "online" ? accent.value :
                                   item.state == "error" ? error_color.value : faint.value);
        XFillArc(display, window, gc, x + 91, y + 50, 8, 8, 0, 360 * 64);
        XSetForeground(display, gc, muted.value);
        const std::string status = item.state == "online" ? "Running" :
                                   item.state == "error" ? "Error" :
                                   item.state == "starting" ? "Starting" :
                                   item.state == "booting" ? "Booting" : "Off";
        text(display, window, gc, x + 105, y + 59, status,
             18, 12, false);
        std::string details = item.backend;
        if (item.width > 0 && item.height > 0) {
          details += "  |  " + std::to_string(item.width) + " x " + std::to_string(item.height);
        }
        text(display, window, gc, x + 90, y + 88, details, 50, 12, false);
        std::string resources;
        if (item.cpus > 0) resources = std::to_string(item.cpus) + " cores";
        if (item.mem_mb > 0) {
          if (!resources.empty()) resources += "  |  ";
          resources += item.mem_mb >= 1024
                           ? std::to_string(item.mem_mb / 1024) + " GB RAM"
                           : std::to_string(item.mem_mb) + " MB RAM";
        }
        if (resources.empty()) resources = "Resources not reported";
        XSetForeground(display, gc, item.state == "error" ? error_color.value : faint.value);
        if (item.state == "error") {
          text(display, window, gc, x + 90, y + 111, item.boot_error.substr(0, 30), 30, 11, false);
          if (item.boot_error.size() > 30) {
            text(display, window, gc, x + 90, y + 125, item.boot_error.substr(30, 30), 30, 11, false);
          }
        } else {
          text(display, window, gc, x + 90, y + 111, resources, 46, 11, false);
        }
        const int primary_w = 76, open_w = 72, menu_w = 42;
        const int buttons_x = x + card_w - primary_w - open_w - menu_w - 28;
        const int buttons_y = y + 140;
        button(display, window, gc, item.state == "online" ? foreground : on_accent,
               item.state == "online" ? raised : accent,
               item.state == "online" ? hover : accent_hover, accent_hover,
               buttons_x, buttons_y, primary_w, item.state == "online" ? "Stop" : "Start");
        button(display, window, gc, foreground, raised, hover, accent_hover,
               buttons_x + primary_w + 8, buttons_y, open_w, "Open");
        button(display, window, gc, foreground, raised, hover, accent_hover,
               buttons_x + primary_w + open_w + 16, buttons_y, menu_w, "...");
        if (g_menu_instance == index) {
          const int mx = x + card_w - 198, my = y + 80;
          rounded_rect(display, window, gc, raised, mx, my, 186, 104, 9);
          rounded_border(display, window, gc, line, mx, my, 186, 104, 9);
          XSetForeground(display, gc, foreground.value);
          text(display, window, gc, mx + 12, my + 25, "Open viewer", 20, 12, false);
          text(display, window, gc, mx + 12, my + 50, "Settings", 20, 12, false);
          text(display, window, gc, mx + 12, my + 77, "Create desktop shortcut", 28, 12, false);
        }
      }
    }
    if (matches.empty()) {
      XSetForeground(display, gc, muted.value);
      text(display, window, gc, main_x + 8, content_y + 30,
           g_instances.empty() ? "No instances yet. Create one to get started."
                              : "No instances match your search.",
           70, 14, false);
    }
  } else if (g_tab == 3) {
    XSetForeground(display, gc, bright.value);
    text(display, window, gc, main_x + 8, content_y + 20, "Installed apps", 24, 17, true);
    const int app_rows = std::max(0, (height - bottom - content_y - 40) / 54);
    for (int row = 0; row < app_rows; ++row) {
      const int index = g_app_scroll + row;
      if (index >= static_cast<int>(g_apps.size())) break;
      const int y = content_y + 34 + row * 54;
      const Color fill = index == g_selected_app ? selected :
                         (hovered(main_x, y, main_w, 48) ? hover : surface);
      rounded_rect(display, window, gc, fill, main_x, y, main_w, 48, 10);
      rounded_border(display, window, gc, line, main_x, y, main_w, 48, 10);
      XSetForeground(display, gc, bright.value);
      text(display, window, gc, main_x + 16, y + 20, g_apps[index].label, 32, 14, true);
      XSetForeground(display, gc, muted.value);
      text(display, window, gc, main_x + 16, y + 39, g_apps[index].package, 48, 11, false);
    }
  } else if (g_tab == 4) {
    rounded_rect(display, window, gc, surface, main_x, content_y, main_w, 192, 12);
    rounded_border(display, window, gc, line, main_x, content_y, main_w, 192, 12);
    XSetForeground(display, gc, bright.value);
    text(display, window, gc, main_x + 18, content_y + 34, "App window behavior", 28, 17, true);
    XSetForeground(display, gc, muted.value);
    text(display, window, gc, main_x + 18, content_y + 60,
         "Open supported apps in separate desktop windows.", 48, 13, false);
    button(display, window, gc, foreground, raised, hover, accent_hover, main_x + 18,
           content_y + 76, 188, g_own_window_mode ? "Own-window apps: On" : "Own-window apps: Off");
    button(display, window, gc, foreground, raised, hover, accent_hover, main_x + 18,
           content_y + 116, 280, std::string("Game window size: ") +
                                    window_size_preset_name(g_window_size_preset));
    XSetForeground(display, gc, faint.value);
    text(display, window, gc, main_x + 18, content_y + 183,
         "Own-window apps work with Waydroid and QEMU.", 52, 11, false);
  } else {
    const int phone_w = std::max(180, std::min(280, main_w - 100));
    const int phone_h = std::max(180, std::min(440, height - bottom - content_y - 60));
    const int phone_x = main_x + (main_w - phone_w) / 2;
    const int phone_y = content_y + 18 + std::max(0, (height - bottom - content_y - 60 - phone_h) / 2);
    rounded_rect(display, window, gc, raised, phone_x - 8, phone_y - 8,
                 phone_w + 16, phone_h + 16, 14);
    rounded_border(display, window, gc, line, phone_x - 8, phone_y - 8,
                   phone_w + 16, phone_h + 16, 14);
    rounded_rect(display, window, gc, input, phone_x, phone_y, phone_w, phone_h, 10);
    rounded_border(display, window, gc, line, phone_x, phone_y, phone_w, phone_h, 10);
    XSetForeground(display, gc, faint.value);
    text(display, window, gc, phone_x + 24, phone_y + phone_h / 2,
         g_tab == 2 ? "Record a sequence in the viewer."
                    : (g_selected >= 0 && g_selected < static_cast<int>(g_instances.size()) &&
                       g_instances[static_cast<size_t>(g_selected)].state == "online"
                           ? "Android screen preview" : "Start an instance to view"),
         42, 13, false);
    if (g_tab == 1) {
      XSetForeground(display, gc, accent.value);
      text(display, window, gc, phone_x + 22, phone_y + 32, "Add control      Clear      Done", 34, 13, true);
      XSetForeground(display, gc, muted.value);
      text(display, window, gc, phone_x + 24, phone_y + phone_h - 30,
           "WASD      Space      LMB      RMB", 36, 12, false);
    }
  }

  const int card_y[] = {24, 230, 378, 526};
  const int card_h[] = {190, 132, 132, 132};
  const char* titles[] = {"Saved states", "Automation", "Network", "Macros"};
  const char* descriptions[] = {"Keep a snapshot of this instance.",
                                "Automate repetitive tasks.",
                                "Instance connectivity at a glance.",
                                "Record a sequence in the viewer."};
  for (int i = 0; i < 4; ++i) {
    rounded_rect(display, window, gc, surface, rail_x, card_y[i], rail_w, card_h[i], 12);
    rounded_border(display, window, gc, line, rail_x, card_y[i], rail_w, card_h[i], 12);
    XSetForeground(display, gc, bright.value);
    text(display, window, gc, rail_x + 16, card_y[i] + 30, titles[i], 22, 16, true);
    XSetForeground(display, gc, muted.value);
    text(display, window, gc, rail_x + 16, card_y[i] + 53, descriptions[i],
         static_cast<size_t>(std::max(16, rail_w / 7)), 12, false);
  }
  XSetForeground(display, gc, faint.value);
  text(display, window, gc, rail_x + 16, card_y[0] + 78, "No saved states yet", 24, 12, false);
  button(display, window, gc, faint, raised, hover, accent_hover, rail_x + 16,
         card_y[0] + 92, 58, "Load");
  button(display, window, gc, faint, raised, hover, accent_hover, rail_x + 82,
         card_y[0] + 92, 68, "Delete");
  button(display, window, gc, faint, raised, hover, accent_hover, rail_x + 16,
         card_y[0] + 138, rail_w - 32, "Save current state");
  XSetForeground(display, gc, faint.value);
  text(display, window, gc, rail_x + 16, card_y[1] + 84, "No automation running", 24, 11, false);
  button(display, window, gc, faint, raised, hover, accent_hover, rail_x + 16,
         card_y[1] + 92, 82, "Unavailable");
  text(display, window, gc, rail_x + 16, card_y[2] + 84, "No active connection data", 28, 11, false);
  button(display, window, gc, faint, raised, hover, accent_hover, rail_x + 16,
         card_y[2] + 92, 72, "Details");
  text(display, window, gc, rail_x + 16, card_y[3] + 84, "Open Macros to configure controls.", 34, 11, false);
  button(display, window, gc, foreground, raised, hover, accent_hover, rail_x + 16,
         card_y[3] + 92, 92, "Open Macros");

  XSetForeground(display, gc, g_status.find("not supported") != std::string::npos ? accent.value : muted.value);
  std::string status_line = g_status;
  if (g_selected >= 0 && g_selected < static_cast<int>(g_instances.size())) {
    const Instance& instance = g_instances[static_cast<size_t>(g_selected)];
    if (instance.backend == "qemu" && !instance.renderer.empty())
      status_line = "Renderer: " + instance.renderer + " | " + status_line;
  }
  text(display, window, gc, main_x, height - bottom - 10, status_line, 110, 11, false);
  rounded_rect(display, window, gc, surface, 10, height - 88, width - 20, 64, 14);
  rounded_border(display, window, gc, line, 10, height - 88, width - 20, 64, 14);
  XSetForeground(display, gc, line.value);
  XDrawLine(display, window, gc, 0, height - bottom, width, height - bottom);
  const char* tools[] = {"Back", "Home", "Recents", "Rotate", "Fullscreen",
                         "Open", "Keyboard", "Macro", "Info"};
  const int start_x = left + 20;
  const int own_x = width - 158;
  const int tool_width = std::max(56, (own_x - start_x - 12) / 9);
  for (int i = 0; i < 9; ++i) {
    const int x = start_x + i * tool_width;
    if (x + tool_width > own_x - 8) break;
    if (hovered(x, height - 84, tool_width - 4, 54)) {
      rounded_rect(display, window, gc, hover, x + 2, height - 82, tool_width - 8, 50, 10);
    }
    XSetForeground(display, gc, muted.value);
    tool_icon(display, window, gc, i, x + tool_width / 2 - 2, height - 60);
    text(display, window, gc, x + 4, height - 34, tools[i], 14, 11, false);
  }
  rounded_rect(display, window, gc, accent, own_x, height - 76, 142, 40, 10);
  XSetForeground(display, gc, on_accent.value);
  text(display, window, gc, own_x + 15, height - 51, "Own window", 14, 12, true);
  XSetForeground(display, gc, faint.value);
  text(display, window, gc, 12, height - 7,
       "Launcher design based on AndroidBox by Wolklaw, MIT", 60, 10, false);
}

void select_instance(int index) {
  if (index < 0 || index >= static_cast<int>(g_instances.size())) return;
  g_selected = index;
  g_own_window_mode = false;
  g_app_scroll = 0;
  g_action_reported = false;
  load_apps(true);
  if (!g_action_pending) g_status = "Selected " + g_instances[static_cast<size_t>(index)].id;
}

bool take_action_result(std::string& message) {
  if (!g_action_pending || !g_action_result) return false;
  std::shared_ptr<ActionResult> result_state = g_action_result;
  {
    std::lock_guard<std::mutex> lock(result_state->mutex);
    if (!result_state->ready) return false;
    message = std::move(result_state->message);
  }
  g_action_result.reset();
  g_action_pending = false;
  return true;
}

bool take_apps_result() {
  if (!g_apps_pending || !g_apps_result) return false;
  std::shared_ptr<AppsResult> result_state = g_apps_result;
  std::vector<App> apps;
  std::string error;
  bool success = false;
  std::string instance_id;
  {
    std::lock_guard<std::mutex> lock(result_state->mutex);
    if (!result_state->ready) return false;
    apps = std::move(result_state->apps);
    error = std::move(result_state->error);
    success = result_state->success;
    instance_id = std::move(result_state->instance_id);
  }
  g_apps_result.reset();
  g_apps_pending = false;
  if (g_selected < 0 || g_selected >= static_cast<int>(g_instances.size()) ||
      g_instances[static_cast<size_t>(g_selected)].id != instance_id ||
      g_instances[static_cast<size_t>(g_selected)].state != "online") {
    g_apps_attempted_id.clear();
    return true;
  }
  if (success) {
    g_apps = std::move(apps);
    g_apps_attempted_id = instance_id;
    if (!g_action_pending && !g_action_reported) {
      g_status = "Loaded " + std::to_string(g_apps.size()) + " app(s)";
    }
  } else {
    g_apps.clear();
    if (!g_action_pending) g_status = std::move(error);
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  if (const char* port = std::getenv("SL_PORT")) g_port = std::atoi(port);
  for (int i = 1; i < argc; ++i) {
    std::string argument = argv[i];
    if (argument == "--host" && i + 1 < argc) g_host = argv[++i];
    else if (argument == "--port" && i + 1 < argc) g_port = std::atoi(argv[++i]);
    else if (argument == "--view" && i + 1 < argc) {
      const std::string view = argv[++i];
      if (view == "farm") g_farm_view = true;
      else if (view != "instances" && view != "all") {
        std::fprintf(stderr, "stacklinux-launcher: unknown view\n");
        return 2;
      }
    } else if (argument == "--help") {
      std::printf("usage: stacklinux-launcher [--host 127.0.0.1] [--port 19400] [--view <instances|farm>]\n");
      return 0;
    }
  }
  if (g_port < 1 || g_port > 65535) {
    std::fprintf(stderr, "stacklinux-launcher: invalid port\n");
    return 2;
  }
  load_window_size_preset();
  Display* display = XOpenDisplay(nullptr);
  if (!display) {
    std::fprintf(stderr, "stacklinux-launcher: cannot open X display\n");
    return 1;
  }
  int screen = DefaultScreen(display);
  Window window = XCreateSimpleWindow(display, RootWindow(display, screen), 20, 20, 1280, 800, 1,
                                      BlackPixel(display, screen), BlackPixel(display, screen));
  XStoreName(display, window, "StackLinux Launcher");
  Atom wm_delete = XInternAtom(display, "WM_DELETE_WINDOW", False);
  XSetWMProtocols(display, window, &wm_delete, 1);
  XSelectInput(display, window, ExposureMask | ButtonPressMask | KeyPressMask |
                                PointerMotionMask | StructureNotifyMask);
  XMapWindow(display, window);
  GC gc = XCreateGC(display, window, 0, nullptr);
#ifdef HAVE_XFT
  g_xft_draw = XftDrawCreate(display, window, DefaultVisual(display, screen),
                             DefaultColormap(display, screen));
#endif
  Color background = color(display, screen, "#151921");
  Color foreground = color(display, screen, "#e6e9f0");
  Color muted = color(display, screen, "#a7aebd");
  Color accent = color(display, screen, "#3ddc84");
  Color selected = color(display, screen, "#2a3142");

  XFlush(display);
  refresh_instances();
  int width = 1280, height = 800;
  bool running = true;
  bool dirty = true;
  unsigned int last_refresh = 0;
  unsigned int last_thumb = 0;
  while (running) {
    while (XPending(display)) {
      XEvent event;
      XNextEvent(display, &event);
      if (event.type == ClientMessage && static_cast<Atom>(event.xclient.data.l[0]) == wm_delete) {
        running = false;
      } else if (event.type == ConfigureNotify) {
        width = event.xconfigure.width;
        height = event.xconfigure.height;
        dirty = true;
      } else if (event.type == Expose) {
        dirty = true;
      } else if (event.type == MotionNotify) {
        g_mouse_x = event.xmotion.x;
        g_mouse_y = event.xmotion.y;
        dirty = true;
      } else if (event.type == KeyPress) {
        char chars[16] = {};
        KeySym key = NoSymbol;
        int count = XLookupString(&event.xkey, chars, sizeof(chars), &key, nullptr);
        if ((event.xkey.state & ControlMask) && key == XK_k) {
          g_search_focused = true;
        } else if (g_search_focused && (key == XK_Return || key == XK_KP_Enter)) {
          g_search_focused = false;
        } else if (g_search_focused && key == XK_BackSpace) {
          if (!g_search.empty()) g_search.pop_back();
          g_instance_scroll = 0;
        } else if (g_search_focused && key == XK_Escape) {
          g_search_focused = false;
        } else if (g_search_focused && count > 0 && g_search.size() < 60) {
          for (int i = 0; i < count && g_search.size() < 60; ++i) {
            if (std::isprint(static_cast<unsigned char>(chars[i]))) g_search += chars[i];
          }
          g_instance_scroll = 0;
        } else if (g_name_focused && (key == XK_Return || key == XK_KP_Enter)) {
          create_instance();
        } else if (g_name_focused && key == XK_BackSpace) {
          if (!g_name.empty()) g_name.pop_back();
        } else if (g_name_focused && key == XK_Escape) {
          g_name_focused = false;
        } else if (g_name_focused && count > 0 && g_name.size() < 60) {
          for (int i = 0; i < count && g_name.size() < 60; ++i) {
            if (std::isprint(static_cast<unsigned char>(chars[i]))) g_name += chars[i];
          }
        }
        dirty = true;
      } else if (event.type == ButtonPress) {
        const int x = event.xbutton.x, y = event.xbutton.y;
        const int left = 260, bottom = 100;
        const int right_x = std::max(left + 340, width - 300);
        const int main_x = left + 28;
        const int main_w = std::max(280, right_x - main_x - 16);
        const int content_y = 216;
        const std::vector<int> matches = filtered_instances();
        const int visible_rows = std::min(std::max(0, (height - bottom - 250) / 74),
                                          std::max(0, static_cast<int>(matches.size()) -
                                                         g_instance_scroll));
        const int nav_y = std::max(94 + visible_rows * 74 + 14, height - bottom - 176);
        if (g_shortcut_pending &&
            !(g_tab == 3 && x >= main_x && x < right_x - 16 && y >= content_y + 34)) {
          g_shortcut_pending = false;
        }
        if (event.xbutton.button == Button4 || event.xbutton.button == Button5) {
          const int delta = event.xbutton.button == Button4 ? -1 : 1;
          if (x < left || g_farm_view || (g_show_instances && g_tab == 0)) {
            int page_size = std::max(0, (height - bottom - 250) / 74);
            int step = 1;
            if ((g_farm_view || (g_show_instances && g_tab == 0)) && x >= left) {
              const int columns = main_w >= 620 ? 2 : 1;
              const int rows = std::max(1, (height - bottom - content_y) / (g_farm_view ? 224 : 202));
              page_size = rows * columns;
              step = columns;
            }
            const int max_scroll = std::max(0, static_cast<int>(matches.size()) - page_size);
            g_instance_scroll = std::max(0, std::min(max_scroll, g_instance_scroll + delta * step));
          } else {
            const int max_scroll = std::max(0, static_cast<int>(g_apps.size()) -
                                                 std::max(0, (height - bottom - content_y - 40) / 54));
            g_app_scroll = std::max(0, std::min(max_scroll, g_app_scroll + delta));
          }
        } else if (y >= 103 && y <= 137 && x >= main_x) {
          if (g_farm_view) {
            const int farm_x = main_x + 4 * 40 + 10;
            if (x < main_x + 4 * 40 && x >= main_x) {
              const int slot = (x - main_x) / 40;
              if (slot >= 0 && slot < 4) {
                g_farm_count = slot + 1;
                g_status = "Farm size: " + std::to_string(g_farm_count);
              }
            } else if (x >= farm_x && x < farm_x + 110) {
              start_farm(g_farm_count);
            } else if (x >= farm_x + 118 && x < farm_x + 212) {
              action_request("POST", "/api/farm/stop", "{}", "Stop all",
                             "Stopped all instances");
            } else if (x >= farm_x + 220 && x < farm_x + 312) {
              refresh_instances(true);
            }
          } else if (x < main_x + 126) {
            g_name.clear();
            g_name_focused = true;
          } else if (x >= main_x + 136 && x < main_x + 230) {
            action_all_instances(true);
          } else if (x >= main_x + 240 && x < main_x + 334) {
            action_all_instances(false);
          } else if (x >= main_x + 344 && x < main_x + 436) {
            refresh_instances(true);
          }
        } else if (y >= height - bottom - 34 && y <= height - bottom &&
                   x >= 12 && x <= 118 && g_selected >= 0) {
          std::string id = url_encode(g_instances[static_cast<size_t>(g_selected)].id);
          action_request("POST", "/api/instances/" + id + "/start", "{}", "Start");
        } else if (y >= height - bottom - 34 && y <= height - bottom &&
                   x >= 130 && x <= 236 && g_selected >= 0) {
          std::string id = url_encode(g_instances[static_cast<size_t>(g_selected)].id);
          action_request("POST", "/api/instances/" + id + "/stop", "{}", "Stop");
        } else if (y >= height - 88 && y < height - 24) {
          const int tool_start = left + 20;
          const int own_x = width - 158;
          const int tool_width = std::max(56, (own_x - tool_start - 12) / 9);
          if (x >= own_x && x < own_x + 142 &&
              y >= height - 76 && y < height - 36) {
            open_selected_app_window();
          } else if (y >= height - 84 && y < height - 29 &&
                     x >= tool_start && x < own_x - 8) {
            const int tool = (x - tool_start) / tool_width;
            const int tool_x = tool_start + tool * tool_width;
            if (tool >= 0 && tool < 9 && x < tool_x + tool_width - 4 &&
                tool_x + tool_width <= own_x - 8 && tool == 5) {
              run_viewer();
            }
          }
        } else if (x < left && y >= 94 && y < 94 + visible_rows * 74) {
          const int row = (y - 94) / 74;
          const int match_index = g_instance_scroll + row;
          if (match_index >= 0 && match_index < static_cast<int>(matches.size())) {
            select_instance(matches[static_cast<size_t>(match_index)]);
          }
        } else if (x < left && y >= height - bottom - 76 && y < height - bottom - 40) {
          g_search_focused = true;
          g_name_focused = false;
        } else if (x < left && y >= nav_y - 16 && y < nav_y + 5) {
          g_tab = 0;
          g_show_instances = true;
          g_farm_view = false;
          g_instance_scroll = 0;
        } else if (x < left && y >= nav_y + 6 && y < nav_y + 34) {
          g_tab = 3;
          g_show_instances = false;
          g_farm_view = false;
          g_app_scroll = 0;
        } else if (x < left && y >= nav_y + 35 && y < nav_y + 64) {
          g_farm_view = true;
          g_instance_scroll = 0;
          g_status = "Farm view";
        } else if (x >= right_x + 32 && x < right_x + 124 &&
                   y >= 526 + 92 && y < 526 + 126) {
          g_tab = 2;
          g_show_instances = false;
        } else if (y >= 140 && y <= 184 && x >= main_x && x < right_x - 16) {
          const int tab_width = std::max(84, main_w / 5);
          g_tab = std::max(0, std::min(4, (x - main_x) / tab_width));
          g_show_instances = false;
          g_farm_view = false;
        } else if (g_tab == 4 && y >= content_y + 116 && y <= content_y + 150 &&
                   x >= main_x + 18 && x <= main_x + 298) {
          g_window_size_preset = (g_window_size_preset + 1) % 3;
          if (save_window_size_preset())
            g_status = std::string("Game window size: ") +
                       window_size_preset_name(g_window_size_preset);
          else
            g_status = "Could not save game window size";
        } else if (g_tab == 4 && y >= content_y + 76 && y <= content_y + 110 &&
                   x >= main_x + 18 && x <= main_x + 206 && g_selected >= 0) {
          const Instance& instance = g_instances[static_cast<size_t>(g_selected)];
          if (!g_own_window_mode) {
            g_own_window_mode = true;
            if (instance.backend == "waydroid") {
              std::string id = url_encode(instance.id);
              action_request("POST", "/api/instances/" + id + "/freeform", "{}", "Enable own-window apps");
            } else {
              g_status = "Own-window app launch enabled in launcher";
            }
          } else {
            g_own_window_mode = false;
            g_status = "Own-window app launch disabled in launcher";
          }
        } else if (g_tab == 3 && y >= content_y + 34 && x >= main_x && x < right_x - 16) {
          const int row = (y - content_y - 34) / 54;
          const int app_rows = std::max(0, (height - bottom - content_y - 40) / 54);
          const int row_y = content_y + 34 + row * 54;
          const int index = g_app_scroll + row;
          if (row >= 0 && row < app_rows && y < row_y + 48 &&
              index >= 0 && index < static_cast<int>(g_apps.size()) && g_selected >= 0) {
            g_selected_app = index;
            if (g_shortcut_pending) {
              g_shortcut_pending = false;
              create_desktop_shortcut();
            } else {
              const std::string id = url_encode(g_instances[static_cast<size_t>(g_selected)].id);
              const std::string package = g_apps[static_cast<size_t>(index)].package;
              action_request("POST", "/api/instances/" + id + "/launch",
                             "{\"package\":\"" + json_escape(package) + "\"}", "Launch " + package);
            }
          }
        } else if (g_farm_view && y >= content_y && x >= main_x && x < right_x - 16 &&
                   !g_instances.empty()) {
          const int columns = main_w >= 620 ? 2 : 1;
          const int tile_gap = 14, tile_h = 210;
          const int tile_w = (main_w - tile_gap * (columns - 1)) / columns;
          const int column = std::min(columns - 1, (x - main_x) / (tile_w + tile_gap));
          const int row = (y - content_y) / (tile_h + tile_gap);
          const int index = g_instance_scroll + row * columns + column;
          const int tile_x = main_x + column * (tile_w + tile_gap);
          const int tile_y = content_y + row * (tile_h + tile_gap);
          if (index >= 0 && index < static_cast<int>(g_instances.size()) &&
              x < tile_x + tile_w && y < tile_y + tile_h) {
            const std::string id = url_encode(g_instances[static_cast<size_t>(index)].id);
            if (y >= tile_y + 156 && y < tile_y + 190) {
              if (x >= tile_x + 12 && x < tile_x + 122) {
                run_viewer_by_id(g_instances[static_cast<size_t>(index)].id);
              } else if (x >= tile_x + 130 && x < tile_x + 196) {
                action_request("POST", "/api/instances/" + id + "/start", "{}", "Start");
              } else if (x >= tile_x + 204 && x < tile_x + 266) {
                action_request("POST", "/api/instances/" + id + "/stop", "{}", "Stop");
              }
            } else {
              select_instance(index);
            }
          }
        } else if (!g_farm_view && g_show_instances && g_tab == 0 && y >= content_y &&
                   x >= main_x && x < right_x - 16) {
          const int columns = main_w >= 620 ? 2 : 1;
          const int card_gap = 16, card_h = 186;
          const int card_w = (main_w - card_gap * (columns - 1)) / columns;
          const int column = std::min(columns - 1, (x - main_x) / (card_w + card_gap));
          const int row = (y - content_y) / (card_h + card_gap);
          const int offset = row * columns + column;
          const int index_pos = g_instance_scroll + offset;
          const int card_x = main_x + column * (card_w + card_gap);
          const int card_y = content_y + row * (card_h + card_gap);
          if (index_pos >= 0 && index_pos < static_cast<int>(matches.size()) &&
              x < card_x + card_w && y < card_y + card_h) {
            const int index = matches[static_cast<size_t>(index_pos)];
            const int primary_w = 76, open_w = 72, menu_w = 42;
            const int buttons_x = card_x + card_w - primary_w - open_w - menu_w - 28;
            const int buttons_y = card_y + 140;
            if (g_menu_instance == index && x >= card_x + card_w - 198 &&
                y >= card_y + 80 && y < card_y + 184) {
              if (y < card_y + 112) {
                select_instance(index);
                run_viewer();
              } else if (y < card_y + 146) {
                select_instance(index);
                g_tab = 4;
                g_show_instances = false;
              } else {
                if (index == g_selected &&
                    g_apps_attempted_id == g_instances[static_cast<size_t>(index)].id &&
                    g_selected_app >= 0 && g_selected_app < static_cast<int>(g_apps.size())) {
                  g_shortcut_pending = false;
                  create_desktop_shortcut();
                } else {
                  select_instance(index);
                  g_tab = 3;
                  g_show_instances = false;
                  g_shortcut_pending = true;
                  g_status = "Select an app to create its desktop shortcut";
                }
              }
              g_menu_instance = -1;
            } else if (y >= buttons_y && y < buttons_y + 34 && x >= buttons_x &&
                       x < buttons_x + primary_w) {
              select_instance(index);
              const std::string id = url_encode(g_instances[static_cast<size_t>(index)].id);
              const bool start = g_instances[static_cast<size_t>(index)].state != "online";
              action_request("POST", "/api/instances/" + id + (start ? "/start" : "/stop"),
                             "{}", start ? "Start" : "Stop");
            } else if (y >= buttons_y && y < buttons_y + 34 &&
                       x >= buttons_x + primary_w + 8 &&
                       x < buttons_x + primary_w + 8 + open_w) {
              select_instance(index);
              run_viewer();
            } else if (y >= buttons_y && y < buttons_y + 34 &&
                       x >= buttons_x + primary_w + open_w + 16) {
              g_menu_instance = g_menu_instance == index ? -1 : index;
              select_instance(index);
              g_menu_instance = index;
            } else {
              g_menu_instance = -1;
              select_instance(index);
            }
          }
        } else {
          g_name_focused = false;
          if (!(x >= 12 && x < left && y >= height - bottom - 76 && y < height - bottom - 40)) {
            g_search_focused = false;
          }
        }
        dirty = true;
      }
    }
    std::string action_message;
    if (take_action_result(action_message)) {
      g_status = std::move(action_message);
      g_action_reported = true;
      refresh_instances();
      dirty = true;
    }
    if (take_apps_result()) dirty = true;
    unsigned int now = static_cast<unsigned int>(time(nullptr));
    if (g_farm_view && now - last_thumb >= 1 && !g_thumb_fetch_active.load()) {
      last_thumb = now;
      std::vector<std::string> ids;
      for (const Instance& item : g_instances) {
        if (item.state == "online" || item.state == "booting" || item.state == "starting")
          ids.push_back(item.id);
      }
      if (!ids.empty()) {
        g_thumb_fetch_active = true;
        const std::string host = g_host;
        const int port = g_port;
        std::thread([ids, host, port]() { fetch_thumbnails(ids, host, port); }).detach();
      }
    }
    if (g_thumb_updated.exchange(false)) dirty = true;
    if (now - last_refresh >= 2) {
      refresh_instances();
      last_refresh = now;
      dirty = true;
    }
    if (dirty) {
      draw_modern(display, window, gc, width, height, background, foreground, muted, accent, selected);
      XFlush(display);
      dirty = false;
    }
    usleep(30000);
  }
#ifdef HAVE_XFT
  free_xft_resources(display);
#endif
  XFreeGC(display, gc);
  XCloseDisplay(display);
  return 0;
}
