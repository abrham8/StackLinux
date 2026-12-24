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
  std::string backend = "qemu";
  std::string renderer;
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
int g_instance_scroll = 0;
int g_app_scroll = 0;
std::string g_name;
std::string g_search;
std::string g_status = "Connecting to daemon...";
bool g_name_focused = false;
bool g_search_focused = false;
bool g_own_window_mode = false;
int g_tab = 0;
bool g_action_pending = false;
bool g_action_reported = false;
int g_mouse_x = -1;
int g_mouse_y = -1;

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
                         json_string(item.get("backend"), "qemu"),
                         json_string(item.get("renderer"))});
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
  if (instance.backend != "waydroid") {
    g_status = "Not supported by this backend (QEMU)";
    return;
  }
  if (!g_own_window_mode) {
    g_status = "Enable own-window mode in Settings first";
    return;
  }
  if (g_selected_app < 0 || g_selected_app >= static_cast<int>(g_apps.size())) {
    g_status = "Select an app from the Apps tab first";
    return;
  }
  const std::string id = url_encode(instance.id);
  const std::string package = g_apps[static_cast<size_t>(g_selected_app)].package;
  action_request("POST", "/api/instances/" + id + "/launch",
                 "{\"package\":\"" + json_escape(package) + "\"}",
                 "Open " + package + " in its own window");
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
               hovered(x, y, width, 30) ? (accent_action ? accent_hover : hover) : fill,
               x, y, width, 30, 6);
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, x + 8, y + 20, label, 26);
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
  }
  XSetLineAttributes(display, gc, 1, LineSolid, CapButt, JoinMiter);
}

void draw(Display* display, Window window, GC gc, int width, int height, Color background,
          Color foreground, Color muted, Color accent, Color selected) {
  static const Color sidebar = color(display, DefaultScreen(display), "#10131a");
  static const Color surface = color(display, DefaultScreen(display), "#1c212b");
  static const Color raised = color(display, DefaultScreen(display), "#262c38");
  static const Color input = color(display, DefaultScreen(display), "#0d1016");
  static const Color line = color(display, DefaultScreen(display), "#252b38");
  static const Color faint = color(display, DefaultScreen(display), "#7f8799");
  static const Color hover = color(display, DefaultScreen(display), "#212733");
  static const Color accent_hover = color(display, DefaultScreen(display), "#5ae497");
  const int left = 230, right = 285, bottom = 64;
  const int right_x = std::max(left + 350, width - right);

  XSetForeground(display, gc, background.value);
  XFillRectangle(display, window, gc, 0, 0, static_cast<unsigned int>(width),
                 static_cast<unsigned int>(height));
  XSetForeground(display, gc, sidebar.value);
  XFillRectangle(display, window, gc, 0, 0, left, static_cast<unsigned int>(height));
  XSetForeground(display, gc, line.value);
  XDrawLine(display, window, gc, left, 0, left, height - bottom);
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, 20, 34, "StackLinux", 24, 15, true);
  XSetForeground(display, gc, faint.value);
  text(display, window, gc, 20, 60, "INSTANCES", 14, 11, true);

  const int row_height = 68;
  const int list_top = 76;
  const int instance_rows = std::max(0, (height - bottom - 230) / row_height);
  for (int row = 0; row < instance_rows; ++row) {
    int index = g_instance_scroll + row;
    if (index >= static_cast<int>(g_instances.size())) break;
    int y = list_top + row * row_height;
    const Instance& instance = g_instances[static_cast<size_t>(index)];
    const Color row_fill = index == g_selected ? selected :
                           (hovered(10, y, left - 20, 58) ? hover : surface);
    rounded_rect(display, window, gc, row_fill, 10, y, left - 20, 58, 9);
    XSetForeground(display, gc, accent.value);
    rounded_rect(display, window, gc, accent, 18, y + 10, 36, 36, 10);
    XSetForeground(display, gc, sidebar.value);
    text(display, window, gc, 25, y + 33, "A", 2);
    XSetForeground(display, gc, foreground.value);
    text(display, window, gc, 64, y + 23, instance.name, 20, 13, true);
    XSetForeground(display, gc, muted.value);
    text(display, window, gc, 64, y + 44,
         instance.state == "online" ? "Running - Android" : "Off", 22);
  }
  const int nav_y = std::max(list_top + instance_rows * row_height + 12, height - bottom - 158);
  XSetForeground(display, gc, g_tab == 3 ? accent.value : muted.value);
  text(display, window, gc, 20, nav_y, "All instances", 22);
  XSetForeground(display, gc, muted.value);
  text(display, window, gc, 20, nav_y + 30, "Game list", 22);
  XSetForeground(display, gc, input.value);
  rounded_rect(display, window, gc, input, 12, height - bottom - 72, left - 24, 34, 8);
  XSetForeground(display, gc, g_search_focused ? accent.value : faint.value);
  text(display, window, gc, 20, height - bottom - 50,
       g_search.empty() ? "Search everything - Ctrl+K" : g_search, 28);
  button(display, window, gc, foreground, raised, hover, accent_hover, 12,
         height - bottom - 30, 66, "Start");
  button(display, window, gc, foreground, raised, hover, accent_hover, 86,
         height - bottom - 30, 66, "Stop");

  const Instance* instance = g_selected >= 0 && g_selected < static_cast<int>(g_instances.size())
                                 ? &g_instances[static_cast<size_t>(g_selected)] : nullptr;
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, left + 26, 34,
       g_name_focused ? "New instance: " + g_name + "_" :
                        (instance ? instance->name : "Welcome to StackLinux"), 52, 15, true);
  XSetForeground(display, gc, muted.value);
  std::string package = g_selected_app >= 0 && g_selected_app < static_cast<int>(g_apps.size())
                            ? g_apps[static_cast<size_t>(g_selected_app)].package
                            : (instance ? "Select an app to get started" : "Choose an instance to continue");
  text(display, window, gc, left + 26, 58, package, 46);
  button(display, window, gc, foreground, raised, hover, accent_hover,
         right_x - 196, 18, 92, "New instance");
  button(display, window, gc, foreground, raised, hover, accent_hover,
         right_x - 92, 18, 82, "Refresh");

  const char* tabs[] = {"Screen", "Game controls", "Macros", "Apps", "Settings"};
  int tab_width = std::max(90, (right_x - left - 40) / 5);
  XSetForeground(display, gc, line.value);
  XDrawLine(display, window, gc, left + 20, 95, right_x - 16, 95);
  for (int i = 0; i < 5; ++i) {
    int x = left + 24 + i * tab_width;
    XSetForeground(display, gc, i == g_tab ? accent.value : muted.value);
    text(display, window, gc, x, 84, tabs[i], 20);
    if (i == g_tab) XFillRectangle(display, window, gc, x, 92, 62, 3);
  }

  if (g_tab == 3) {
    XSetForeground(display, gc, muted.value);
    text(display, window, gc, left + 28, 126, "Installed apps", 24);
    int app_rows = std::max(0, (height - bottom - 158) / 52);
    for (int row = 0; row < app_rows; ++row) {
      int index = g_app_scroll + row;
      if (index >= static_cast<int>(g_apps.size())) break;
      int y = 140 + row * 52;
      const Color row_fill = index == g_selected_app ? selected :
                             (hovered(left + 24, y, right_x - left - 48, 44) ? hover : surface);
      rounded_rect(display, window, gc, row_fill, left + 24, y, right_x - left - 48, 44, 8);
      XSetForeground(display, gc, foreground.value);
      text(display, window, gc, left + 38, y + 19, g_apps[index].label, 32);
      XSetForeground(display, gc, muted.value);
      text(display, window, gc, left + 38, y + 37, g_apps[index].package, 48);
    }
  } else if (g_tab == 4) {
    rounded_rect(display, window, gc, surface, left + 24, 126, right_x - left - 48, 112, 10);
    XSetForeground(display, gc, foreground.value);
    text(display, window, gc, left + 40, 154, "App window behavior", 28);
    XSetForeground(display, gc, muted.value);
    text(display, window, gc, left + 40, 178, "Open apps in their own windows", 34);
    button(display, window, gc, foreground, raised, hover, accent_hover, left + 40, 190, 188,
           g_own_window_mode ? "Own-window apps: On" : "Own-window apps: Off");
    XSetForeground(display, gc, faint.value);
    text(display, window, gc, left + 40, 262,
         instance && instance->backend == "waydroid" ? "Waydroid supports app windows." :
                                                       "QEMU shows one shared Android screen.", 48);
  } else {
    int phone_w = std::min(280, right_x - left - 130);
    int phone_h = std::min(440, height - bottom - 190);
    int phone_x = left + (right_x - left - phone_w) / 2;
    int phone_y = 132 + std::max(0, (height - bottom - 190 - phone_h) / 2);
    rounded_rect(display, window, gc, raised, phone_x - 8, phone_y - 8,
                 phone_w + 16, phone_h + 16, 14);
    rounded_rect(display, window, gc, input, phone_x, phone_y, phone_w, phone_h, 10);
    XSetForeground(display, gc, faint.value);
    text(display, window, gc, phone_x + 24, phone_y + phone_h / 2,
         instance && instance->state == "online" ? "Android screen preview" : "Start an instance to view", 34);
    if (g_tab == 1) {
      XSetForeground(display, gc, accent.value);
      text(display, window, gc, phone_x + 22, phone_y + 32, "Add control     Clear     Done", 32);
      XSetForeground(display, gc, muted.value);
      text(display, window, gc, phone_x + 24, phone_y + phone_h - 30, "WASD      Space      LMB      RMB", 36);
    }
  }

  const int card_x = right_x + 12, card_w = std::max(180, width - card_x - 12);
  rounded_rect(display, window, gc, surface, card_x, 20, card_w, 210, 10);
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, card_x + 18, 48, "Saved states", 20, 15, true);
  XSetForeground(display, gc, muted.value);
  text(display, window, gc, card_x + 18, 74, "No saved states yet", 24);
  button(display, window, gc, foreground, raised, hover, accent_hover,
         card_x + 16, 90, 52, "Load");
  button(display, window, gc, foreground, raised, hover, accent_hover,
         card_x + 76, 90, 62, "Delete");
  button(display, window, gc, sidebar, accent, hover, accent_hover, card_x + 16, 130,
         std::max(140, card_w - 32), "Save current state");
  rounded_rect(display, window, gc, surface, card_x, 248, card_w, 76, 10);
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, card_x + 18, 276, "Automation", 22, 15, true);
  XSetForeground(display, gc, muted.value);
  text(display, window, gc, card_x + 18, 302, "No automation running", 24);
  rounded_rect(display, window, gc, surface, card_x, 342, card_w, 76, 10);
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, card_x + 18, 370, "Network", 22, 15, true);
  XSetForeground(display, gc, muted.value);
  text(display, window, gc, card_x + 18, 396, "Instance network status", 24);
  rounded_rect(display, window, gc, surface, card_x, 436, card_w, 102, 10);
  XSetForeground(display, gc, foreground.value);
  text(display, window, gc, card_x + 18, 464, "Macros", 22, 15, true);
  XSetForeground(display, gc, muted.value);
  text(display, window, gc, card_x + 18, 492, "Record a sequence in the viewer.", 34);
  XSetForeground(display, gc, line.value);
  XDrawLine(display, window, gc, 0, height - bottom, width, height - bottom);
  const char* tools[] = {"Back", "Home", "Recent", "Rotate", "Full", "Popout", "Controls", "Keys", "Macro", "Camera", "Record", "Info", "Own window"};
  const int tool_start = left + 6, tool_width = std::max(56, (width - tool_start) / 13);
  for (int i = 0; i < 13; ++i) {
    int x = tool_start + i * tool_width;
    if (x + 50 >= width) break;
    if (i == 12) {
      const int action_width = std::max(52, tool_width - 8);
      rounded_rect(display, window, gc, accent, x + 2, height - 54, action_width, 38, 6);
      XSetForeground(display, gc, sidebar.value);
      text(display, window, gc, x + 6, height - 30, tools[i], 12, 11, true);
    } else {
      XSetForeground(display, gc, muted.value);
      if (i < 6) tool_icon(display, window, gc, i, x + tool_width / 2, height - 47);
      text(display, window, gc, x + 3, height - 26, tools[i], 12, 11);
    }
  }
  XSetForeground(display, gc, faint.value);
  text(display, window, gc, 12, height - 10, "Launcher design based on AndroidBox by Wolklaw, MIT", 60);
  XSetForeground(display, gc, g_status.find("not supported") != std::string::npos ? accent.value : muted.value);
  std::string status_line = g_status;
  if (g_selected >= 0 && g_selected < static_cast<int>(g_instances.size())) {
    const Instance& instance = g_instances[static_cast<size_t>(g_selected)];
    if (instance.backend == "qemu" && !instance.renderer.empty())
      status_line = "Renderer: " + instance.renderer + " | " + status_line;
  }
  text(display, window, gc, left + 24, height - bottom - 12, status_line, 120);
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
        } else if (g_search_focused && key == XK_Escape) {
          g_search_focused = false;
        } else if (g_search_focused && count > 0 && g_search.size() < 60) {
          for (int i = 0; i < count && g_search.size() < 60; ++i) {
            if (std::isprint(static_cast<unsigned char>(chars[i]))) g_search += chars[i];
          }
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
        int x = event.xbutton.x, y = event.xbutton.y;
        const int left = 230, right = 285, bottom = 64;
        const int right_x = std::max(left + 350, width - right);
        if (event.xbutton.button == Button4 || event.xbutton.button == Button5) {
          int delta = event.xbutton.button == Button4 ? -1 : 1;
          if (x < left) {
            int max_scroll = std::max(0, static_cast<int>(g_instances.size()) -
                                             std::max(0, (height - bottom - 230) / 68));
            g_instance_scroll = std::max(0, std::min(max_scroll, g_instance_scroll + delta));
          } else {
            int max_scroll = std::max(0, static_cast<int>(g_apps.size()) -
                                             std::max(0, (height - bottom - 158) / 52));
            g_app_scroll = std::max(0, std::min(max_scroll, g_app_scroll + delta));
          }
        } else if (y >= 18 && y <= 48 && x >= right_x - 196 && x < right_x - 104) {
          g_name.clear();
          g_name_focused = true;
        } else if (y >= 18 && y <= 48 && x >= right_x - 92 && x < right_x - 10) {
          refresh_instances(true);
        } else if (y >= height - bottom - 30 && y <= height - bottom &&
                   x >= 12 && x <= 78 && g_selected >= 0) {
          std::string id = url_encode(g_instances[static_cast<size_t>(g_selected)].id);
          action_request("POST", "/api/instances/" + id + "/start", "{}", "Start");
        } else if (y >= height - bottom - 30 && y <= height - bottom &&
                   x >= 86 && x <= 152 && g_selected >= 0) {
          std::string id = url_encode(g_instances[static_cast<size_t>(g_selected)].id);
          action_request("POST", "/api/instances/" + id + "/stop", "{}", "Stop");
        } else if (y >= height - bottom && x >= left) {
          const int tool_start = left + 6, tool_width = std::max(56, (width - tool_start) / 13);
          int tool = (x - tool_start) / tool_width;
          if (tool == 5) run_viewer();
          else if (tool == 12) open_selected_app_window();
        } else if (x < left && y >= 76 && y < height - bottom - 158) {
          int index = g_instance_scroll + (y - 76) / 68;
          select_instance(index);
        } else if (y >= 68 && y <= 100 && x >= left && x < right_x) {
          int tab_width = std::max(90, (right_x - left - 40) / 5);
          g_tab = std::max(0, std::min(4, (x - left - 24) / tab_width));
        } else if (g_tab == 4 && y >= 190 && y <= 220 && x >= left + 40 &&
                 x <= left + 228 && g_selected >= 0) {
          const Instance& instance = g_instances[static_cast<size_t>(g_selected)];
          if (instance.backend != "waydroid") {
            g_status = "Not supported by this backend (QEMU)";
          } else if (!g_own_window_mode) {
            g_own_window_mode = true;
            std::string id = url_encode(instance.id);
            action_request("POST", "/api/instances/" + id + "/freeform", "{}", "Enable own-window apps");
          } else {
            g_own_window_mode = false;
            g_status = "Own-window app launch disabled in launcher";
          }
        } else if (g_tab == 3 && y >= 140 && x >= left + 24 && x < right_x - 24) {
          int index = g_app_scroll + (y - 140) / 52;
          if (index >= 0 && index < static_cast<int>(g_apps.size()) && g_selected >= 0) {
            g_selected_app = index;
            const std::string id = url_encode(g_instances[static_cast<size_t>(g_selected)].id);
            const std::string package = g_apps[static_cast<size_t>(index)].package;
            action_request("POST", "/api/instances/" + id + "/launch",
                           "{\"package\":\"" + json_escape(package) + "\"}", "Launch " + package);
          }
        } else {
          g_name_focused = false;
          if (!(x >= 12 && x < left && y >= height - bottom - 72 && y < height - bottom - 38)) {
            g_search_focused = false;
          } else {
            g_search_focused = true;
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
    if (now - last_refresh >= 2) {
      refresh_instances();
      last_refresh = now;
      dirty = true;
    }
    if (dirty) {
      draw(display, window, gc, width, height, background, foreground, muted, accent, selected);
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
