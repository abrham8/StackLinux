#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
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
int g_instance_scroll = 0;
int g_app_scroll = 0;
std::string g_name;
std::string g_status = "Connecting to daemon...";
bool g_name_focused = false;
bool g_action_pending = false;
bool g_action_reported = false;

struct ActionResult {
  std::mutex mutex;
  bool ready = false;
  std::string message;
};

std::shared_ptr<ActionResult> g_action_result;
std::shared_ptr<AppsResult> g_apps_result;
bool g_apps_pending = false;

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
    g_status = "Daemon not reachable at " + g_host + ":" + std::to_string(g_port);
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

std::string json_string(const Json& value, const std::string& fallback = "") {
  return value.type == 's' ? value.text : fallback;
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
      error = "Daemon not reachable at " + host + ":" + std::to_string(port);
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
                         json_string(item.get("state"), "unknown")});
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
                    const std::string& action) {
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
  std::thread([result_state, method, path, body, action, host, port]() {
    std::string message;
    HttpResponse response;
    Json result;
    if (!http_request(method, path, body, response, 600, host, port)) {
      message = "Daemon not reachable at " + host + ":" + std::to_string(port);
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
          message = action + (state.type == 's' ? ": " + state.text : " succeeded");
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

void create_instance() {
  if (g_name.empty()) {
    g_status = "Enter a name for the new instance";
    return;
  }
  Json result;
  if (request_json("POST", "/api/instances", "{\"name\":\"" + json_escape(g_name) + "\"}", result)) {
    g_name.clear();
    g_status = "Instance created";
    refresh_instances();
  }
}

void run_viewer() {
  if (g_selected < 0 || g_selected >= static_cast<int>(g_instances.size())) return;
  const std::string id = g_instances[g_selected].id;
  pid_t child = fork();
  if (child == 0) {
    execl("build/stacklinux-viewer", "stacklinux-viewer", "--instance", id.c_str(),
          static_cast<char*>(nullptr));
    _exit(127);
  }
  if (child < 0) {
    g_status = "Could not start the viewer";
  } else {
    g_status = "Opening viewer for " + id;
  }
}

struct Color {
  unsigned long value;
};

Color color(Display* display, int screen, const char* hex) {
  XColor parsed{};
  Colormap map = DefaultColormap(display, screen);
  if (XParseColor(display, map, hex, &parsed) && XAllocColor(display, map, &parsed)) {
    return {parsed.pixel};
  }
  return {BlackPixel(display, screen)};
}

void text(Display* display, Window window, GC gc, int x, int y, const std::string& value,
          size_t max_chars = 100) {
  std::string clipped = value.substr(0, max_chars);
  XDrawString(display, window, gc, x, y, clipped.c_str(), static_cast<int>(clipped.size()));
}

void button(Display* display, Window window, GC gc, Color foreground, Color border, int x, int y,
            int width, const std::string& label) {
  XSetForeground(display, gc, border.value);
  XDrawRectangle(display, window, gc, x, y, static_cast<unsigned int>(width), 30);
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, x + 10, y + 20, label, 22);
}

void draw(Display* display, Window window, GC gc, int width, int height, Color background,
          Color foreground, Color muted, Color accent, Color selected, Color border) {
  XSetForeground(display, gc, background.value);
  XFillRectangle(display, window, gc, 0, 0, static_cast<unsigned int>(width),
                 static_cast<unsigned int>(height));
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, 22, 32, "StackLinux Launcher", 40);
  button(display, window, gc, foreground, border, 680, 14, 88, "Refresh");
  XSetForeground(display, gc, muted.value);
  text(display, window, gc, 22, 66, "New instance name:", 24);
  XSetForeground(display, gc, g_name_focused ? accent.value : border.value);
  XDrawRectangle(display, window, gc, 160, 45, 390, 30);
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, 169, 66, g_name + (g_name_focused ? "_" : ""), 46);
  button(display, window, gc, foreground, border, 565, 45, 130, "Create instance");

  XSetForeground(display, gc, border.value);
  XDrawLine(display, window, gc, 445, 92, 445, height - 58);
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, 22, 105, "Instances", 20);
  text(display, window, gc, 470, 105, "Apps", 20);
  XSetForeground(display, gc, muted.value);
  const int row_height = 30;
  const int instance_rows = std::max(0, (height - 240) / row_height);
  for (int row = 0; row < instance_rows; ++row) {
    int index = g_instance_scroll + row;
    if (index >= static_cast<int>(g_instances.size())) break;
    int y = 142 + row * row_height;
    const Instance& instance = g_instances[static_cast<size_t>(index)];
    if (index == g_selected) {
      XSetForeground(display, gc, selected.value);
      XFillRectangle(display, window, gc, 16, y - 18, 414, 26);
    }
    XSetForeground(display, gc, foreground.value);
    text(display, window, gc, 24, y, instance.name + " (" + instance.id + ")", 34);
    XSetForeground(display, gc, muted.value);
    text(display, window, gc, 330, y, instance.state, 12);
  }

  button(display, window, gc, foreground, border, 20, height - 87, 72, "Start");
  button(display, window, gc, foreground, border, 104, height - 87, 72, "Stop");
  button(display, window, gc, foreground, border, 188, height - 87, 132, "Open screen");
  if (g_selected >= 0 && g_selected < static_cast<int>(g_instances.size())) {
    const Instance& instance = g_instances[static_cast<size_t>(g_selected)];
    XSetForeground(display, gc, muted.value);
    text(display, window, gc, 22, height - 102, "Selected: " + instance.id + " - " + instance.state, 55);
  }

  const int app_rows = std::max(0, (height - 240) / row_height);
  for (int row = 0; row < app_rows; ++row) {
    int index = g_app_scroll + row;
    if (index >= static_cast<int>(g_apps.size())) break;
    int y = 137 + row * row_height;
    XSetForeground(display, gc, foreground.value);
    text(display, window, gc, 478, y, g_apps[static_cast<size_t>(index)].label, 22);
    XSetForeground(display, gc, muted.value);
    text(display, window, gc, 665, y, g_apps[static_cast<size_t>(index)].package, 26);
  }
  XSetForeground(display, gc, muted.value);
  text(display, window, gc, 470, height - 88, "Click an app to launch it; use the wheel to scroll", 54);
  XSetForeground(display, gc, border.value);
  XDrawLine(display, window, gc, 16, height - 50, width - 16, height - 50);
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, 22, height - 25, g_status, 115);
}

void select_instance(int index) {
  if (index < 0 || index >= static_cast<int>(g_instances.size())) return;
  g_selected = index;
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
    else if (argument == "--help") {
      std::printf("usage: stacklinux-launcher [--host 127.0.0.1] [--port 19400]\n");
      return 0;
    }
  }
  if (g_port < 1 || g_port > 65535) {
    std::fprintf(stderr, "stacklinux-launcher: invalid port\n");
    return 2;
  }
  Display* display = XOpenDisplay(nullptr);
  if (!display) {
    std::fprintf(stderr, "stacklinux-launcher: cannot open X display\n");
    return 1;
  }
  int screen = DefaultScreen(display);
  Window window = XCreateSimpleWindow(display, RootWindow(display, screen), 20, 20, 900, 600, 1,
                                      BlackPixel(display, screen), BlackPixel(display, screen));
  XStoreName(display, window, "StackLinux Launcher");
  Atom wm_delete = XInternAtom(display, "WM_DELETE_WINDOW", False);
  XSetWMProtocols(display, window, &wm_delete, 1);
  XSelectInput(display, window, ExposureMask | ButtonPressMask | KeyPressMask | StructureNotifyMask);
  XMapWindow(display, window);
  GC gc = XCreateGC(display, window, 0, nullptr);
  Color background = color(display, screen, "#171b24");
  Color foreground = color(display, screen, "#e7eaf0");
  Color muted = color(display, screen, "#9aa4b2");
  Color accent = color(display, screen, "#66aaff");
  Color selected = color(display, screen, "#293b55");
  Color border = color(display, screen, "#526174");

  XFlush(display);
  refresh_instances();
  int width = 900, height = 600;
  bool running = true;
  bool dirty = true;
  unsigned int last_refresh = 0;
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
      } else if (event.type == KeyPress && g_name_focused) {
        char chars[16] = {};
        KeySym key = NoSymbol;
        int count = XLookupString(&event.xkey, chars, sizeof(chars), &key, nullptr);
        if (key == XK_Return || key == XK_KP_Enter) {
          create_instance();
        } else if (key == XK_BackSpace) {
          if (!g_name.empty()) g_name.pop_back();
        } else if (key == XK_Escape) {
          g_name_focused = false;
        } else if (count > 0 && g_name.size() < 60) {
          for (int i = 0; i < count && g_name.size() < 60; ++i) {
            if (std::isprint(static_cast<unsigned char>(chars[i]))) g_name += chars[i];
          }
        }
        dirty = true;
      } else if (event.type == ButtonPress) {
        int x = event.xbutton.x, y = event.xbutton.y;
        if (event.xbutton.button == Button4 || event.xbutton.button == Button5) {
          int delta = event.xbutton.button == Button4 ? -1 : 1;
          if (x < 445) {
            int max_scroll = std::max(0, static_cast<int>(g_instances.size()) - std::max(0, (height - 240) / 30));
            g_instance_scroll = std::max(0, std::min(max_scroll, g_instance_scroll + delta));
          } else {
            int max_scroll = std::max(0, static_cast<int>(g_apps.size()) - std::max(0, (height - 240) / 30));
            g_app_scroll = std::max(0, std::min(max_scroll, g_app_scroll + delta));
          }
        } else if (y >= 45 && y <= 76 && x >= 160 && x <= 550) {
          g_name_focused = true;
        } else if (y >= 45 && y <= 76 && x >= 565 && x <= 695) {
          create_instance();
        } else if (y >= 14 && y <= 44 && x >= 680 && x <= 768) {
          refresh_instances(true);
        } else if (y >= height - 87 && y <= height - 57 && x >= 20 && x <= 92 &&
                   g_selected >= 0) {
          std::string id = url_encode(g_instances[static_cast<size_t>(g_selected)].id);
          action_request("POST", "/api/instances/" + id + "/start", "{}", "Start");
        } else if (y >= height - 87 && y <= height - 57 && x >= 104 && x <= 176 &&
                   g_selected >= 0) {
          std::string id = url_encode(g_instances[static_cast<size_t>(g_selected)].id);
          action_request("POST", "/api/instances/" + id + "/stop", "{}", "Stop");
        } else if (y >= height - 87 && y <= height - 57 && x >= 188 && x <= 320) {
          run_viewer();
        } else if (y >= 124) {
          if (x < 445) {
            int rows = std::max(0, (height - 240) / 30);
            if (y < 124 + rows * 30) {
              int index = g_instance_scroll + (y - 124) / 30;
              select_instance(index);
            }
          } else {
            int rows = std::max(0, (height - 240) / 30);
            int index = g_app_scroll + (y - 124) / 30;
            if (y < 124 + rows * 30 && index >= 0 &&
                index < static_cast<int>(g_apps.size()) && g_selected >= 0) {
              const std::string id = url_encode(g_instances[static_cast<size_t>(g_selected)].id);
              const std::string package = g_apps[static_cast<size_t>(index)].package;
              action_request("POST", "/api/instances/" + id + "/launch",
                             "{\"package\":\"" + json_escape(package) + "\"}", "Launch " + package);
            }
          }
        } else {
          g_name_focused = false;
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
    if (now - last_refresh >= 2) {
      refresh_instances();
      last_refresh = now;
      dirty = true;
    }
    if (dirty) {
      draw(display, window, gc, width, height, background, foreground, muted, accent, selected, border);
      XFlush(display);
      dirty = false;
    }
    usleep(30000);
  }
  XFreeGC(display, gc);
  XCloseDisplay(display);
  return 0;
}
