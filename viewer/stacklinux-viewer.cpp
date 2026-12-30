// StackLinux host viewer: shows an Android instance frame in a native X11 window
// and forwards keyboard / mouse input to the stacklinuxd HTTP API.
//
// Usage: stacklinux-viewer --instance <id> [--host 127.0.0.1] [--port 19400] [--title <title>] [--window-size <WxH>]
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#if defined(__has_include)
#  if __has_include(<X11/extensions/XShm.h>)
#    include <X11/extensions/XShm.h>
#    include <sys/ipc.h>
#    include <sys/shm.h>
#    define SL_HAVE_XSHM 1
#  endif
#endif
#ifndef SL_HAVE_XSHM
#  define SL_HAVE_XSHM 0
#endif
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include "keymap_profile.hpp"
#include "own_window_geometry.hpp"
#include "../daemon/src/frame_shm.hpp"
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

static std::string g_host = "127.0.0.1";
static int g_port = 19400;
static std::string g_inst = "beta";
static std::string g_package;
static std::string g_profile_path;
static sl::KeymapProfile g_profile;
static bool g_editing = false;
static bool g_own_window = false;
static bool g_aim_active = false;
static double g_aim_x = 0.5, g_aim_y = 0.5;
static int g_selected = -1;
static size_t g_dpad_key_index = 0;
static bool g_dragging = false, g_resizing = false;
static int g_drag_x = 0, g_drag_y = 0;
static std::map<std::string, std::chrono::steady_clock::time_point> g_repeats;

struct HttpResponse {
  int status = 0;
  std::string headers;
  std::string body;
};

static bool http_request(const std::string& method, const std::string& path, const std::string& body,
                         HttpResponse& out) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_port = htons((uint16_t)g_port);
  inet_pton(AF_INET, g_host.c_str(), &sa.sin_addr);
  struct timeval tv{10, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  if (connect(fd, (sockaddr*)&sa, sizeof(sa)) != 0) {
    close(fd);
    return false;
  }
  std::string req = method + " " + path + " HTTP/1.1\r\nHost: " + g_host + ":" + std::to_string(g_port) +
                    "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
                    "\r\nConnection: close\r\n\r\n" + body;
  size_t off = 0;
  while (off < req.size()) {
    ssize_t k = send(fd, req.data() + off, req.size() - off, MSG_NOSIGNAL);
    if (k <= 0) { close(fd); return false; }
    off += (size_t)k;
  }
  std::string raw;
  char buf[65536];
  for (;;) {
    ssize_t k = recv(fd, buf, sizeof(buf), 0);
    if (k <= 0) break;
    raw.append(buf, (size_t)k);
  }
  close(fd);
  auto he = raw.find("\r\n\r\n");
  if (he == std::string::npos) return false;
  out.headers = raw.substr(0, he);
  out.body = raw.substr(he + 4);
  out.status = atoi(out.headers.c_str() + 9);
  return true;
}

static long header_num(const std::string& headers, const std::string& name) {
  std::string low;
  for (char c : headers) low += (char)tolower((unsigned char)c);
  std::string key = "\r\n" + name + ":";
  for (char& c : key) c = (char)tolower((unsigned char)c);
  auto p = low.find(key);
  if (p == std::string::npos) return 0;
  p += key.size();
  return atol(headers.c_str() + p);
}

static std::string json_escape(const std::string& s) {
  std::string o;
  for (char c : s) {
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if (c == '\n') o += "\\n";
    else o += c;
  }
  return o;
}

// X keysym -> StackLinux key name (matches keymap profiles).
static std::string key_name(Display* dpy, XKeyEvent& ev) {
  char buf[8] = {0};
  KeySym ks = NoSymbol;
  int n = XLookupString(&ev, buf, sizeof(buf) - 1, &ks, nullptr);
  if (n == 1) {
    unsigned char c = (unsigned char)buf[0];
    if (c >= 'a' && c <= 'z') return std::string(1, (char)toupper(c));
    if (c >= 'A' && c <= 'Z') return std::string(1, (char)c);
    if (c >= '0' && c <= '9') return std::string(1, (char)c);
    if (c == ' ') return "Space";
  }
  switch (ks) {
    case XK_Return: case XK_KP_Enter: return "Enter";
    case XK_Escape: return "Esc";
    case XK_BackSpace: return "Backspace";
    case XK_Tab: case XK_ISO_Left_Tab: return "Tab";
    case XK_Delete: return "Del";
    case XK_Up: return "Up";
    case XK_Down: return "Down";
    case XK_Left: return "Left";
    case XK_Right: return "Right";
    case XK_Home: return "Home";
    case XK_End: return "MoveEnd";
    case XK_Page_Up: return "PageUp";
    case XK_Page_Down: return "PageDown";
    case XK_Shift_L: return "ShiftLeft";
    case XK_Control_L: return "CtrlLeft";
    case XK_Alt_L: return "AltLeft";
    case XK_F1: return "F1"; case XK_F2: return "F2"; case XK_F3: return "F3"; case XK_F4: return "F4";
    case XK_F5: return "F5"; case XK_F6: return "F6"; case XK_F7: return "F7"; case XK_F8: return "F8";
    case XK_F9: return "F9"; case XK_F10: return "F10"; case XK_F11: return "F11"; case XK_F12: return "F12";
    default: break;
  }
  const char* nm = XKeysymToString(ks);
  if (nm) return nm;
  (void)dpy;
  return "";
}

static void post_input(const std::string& json) {
  std::thread([json]() {
    HttpResponse r;
    http_request("POST", "/api/instances/" + g_inst + "/input", json, r);
  }).detach();
}

static double norm(int value, int extent) {
  return extent > 1 ? std::clamp((double)value / (extent - 1), 0.0, 1.0) : 0.5;
}

static void post_tap(double x, double y, int duration) {
  char body[160];
  snprintf(body, sizeof(body), "{\"type\":\"tap\",\"x\":%.5f,\"y\":%.5f,\"duration_ms\":%d}",
           std::clamp(x, 0.0, 1.0), std::clamp(y, 0.0, 1.0), duration);
  post_input(body);
}

static void draw_label(Display* dpy, Window win, GC gc, int x, int y, const std::string& text) {
  XDrawString(dpy, win, gc, x, y, text.c_str(), (int)text.size());
}

static void draw_keymap(Display* dpy, Window win, GC gc, int width, int height,
                        unsigned long normal, unsigned long selected) {
  const unsigned long white = WhitePixel(dpy, DefaultScreen(dpy));
  auto button = [&](int x, int button_width, const char* text) {
    XSetForeground(dpy, gc, white);
    XDrawRectangle(dpy, win, gc, x, 6, button_width, 24);
    draw_label(dpy, win, gc, x + 7, 23, text);
  };
  button(8, 92, g_editing ? "Editing [F2]" : "Keymap [F2]");
  if (g_editing) {
    button(108, 78, "Add tap");
    button(194, 92, "Add D-pad");
    button(294, 92, "Add repeat");
    button(394, 92, "Add aim");
    button(494, 80, "Add fire");
    button(582, 100, "Add right");
  }
  for (size_t i = 0; i < g_profile.items.size(); ++i) {
    const auto& item = g_profile.items[i];
    int cx = (int)(item.x * width), cy = (int)(item.y * height);
    int iw = std::max(24, (int)(item.w * width)), ih = std::max(24, (int)(item.h * height));
    XSetForeground(dpy, gc, (int)i == g_selected ? selected : normal);
    XDrawRectangle(dpy, win, gc, cx - iw / 2, cy - ih / 2, iw, ih);
    XDrawLine(dpy, win, gc, cx - 5, cy, cx + 5, cy);
    XDrawLine(dpy, win, gc, cx, cy - 5, cx, cy + 5);
    if (item.type == "dpad") {
      XDrawLine(dpy, win, gc, cx - iw / 2, cy, cx + iw / 2, cy);
      XDrawLine(dpy, win, gc, cx, cy - ih / 2, cx, cy + ih / 2);
    }
    std::string label = item.type + (item.key.empty() ? "" : ":" + item.key);
    if (item.type == "dpad" && !item.keys.empty()) {
      label += ":";
      for (size_t j = 0; j < item.keys.size(); ++j) {
        if (j) label += ",";
        label += item.keys[j];
      }
    }
    XDrawString(dpy, win, gc, cx - iw / 2, cy - ih / 2 - 3, label.c_str(), (int)label.size());
    if (g_editing && (int)i == g_selected)
      XFillRectangle(dpy, win, gc, cx + iw / 2 - 8, cy + ih / 2 - 8, 8, 8);
  }
  if (g_editing && g_selected >= 0 && g_selected < (int)g_profile.items.size())
    draw_label(dpy, win, gc, 10, height - 12,
               "Select a marker; press keys to bind (four for D-pad), drag to move, corner to resize, Delete to remove.");
}

static void add_item(const std::string& type) {
  sl::KeymapItem item;
  item.type = type;
  item.x = 0.5;
  item.y = 0.5;
  if (type == "dpad") {
    item.keys = {"W", "S", "A", "D"};
    item.w = item.h = 0.16;
    g_dpad_key_index = 0;
  } else if (type == "repeat") {
    item.key = "R";
  } else if (type == "aimtank") {
    item.key = "ShiftLeft";
  } else if (type == "fire") {
    item.key = "Mouse1";
  } else if (type == "right_click") {
    item.key = "Mouse2";
  } else {
    item.key = "A";
  }
  g_profile.items.push_back(item);
  g_selected = (int)g_profile.items.size() - 1;
}

static bool inside(int x, int y, int left, int top, int width, int height) {
  return x >= left && y >= top && x <= left + width && y <= top + height;
}

static void handle_key_press(Display* dpy, XKeyEvent& event) {
  const KeySym symbol = XLookupKeysym(&event, 0);
  if (symbol == XK_F2) {
    g_editing = !g_editing;
    g_dragging = g_resizing = false;
    if (g_editing) XGrabKeyboard(dpy, event.window, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    else {
      XUngrabKeyboard(dpy, CurrentTime);
      if (!g_profile_path.empty()) sl::save_keymap_profile(g_profile_path, g_profile);
    }
    return;
  }
  if (g_editing) {
    if (symbol == XK_Delete || symbol == XK_BackSpace) {
      if (g_selected >= 0 && g_selected < (int)g_profile.items.size()) {
        g_profile.items.erase(g_profile.items.begin() + g_selected);
        g_selected = -1;
      }
    } else if (g_selected >= 0 && g_selected < (int)g_profile.items.size()) {
      std::string key = key_name(dpy, event);
      if (!key.empty()) {
        auto& item = g_profile.items[g_selected];
        if (item.type == "dpad") {
          if (item.keys.size() < 4) item.keys.resize(4);
          item.keys[g_dpad_key_index++ % 4] = key;
        } else {
          item.key = key;
        }
      }
    }
    return;
  }

  const std::string key = key_name(dpy, event);
  for (const auto& item : g_profile.items) {
    if (item.type == "dpad") {
      for (size_t direction = 0; direction < item.keys.size() && direction < 4; ++direction) {
        if (item.keys[direction] != key) continue;
        const double dx[] = {0, 0, -item.w * 0.35, item.w * 0.35};
        const double dy[] = {-item.h * 0.35, item.h * 0.35, 0, 0};
        post_tap(item.x + dx[direction], item.y + dy[direction], item.duration_ms);
        return;
      }
    } else if ((item.type == "tap" || item.type == "repeat" || item.type == "fire") && item.key == key) {
      if (item.type == "repeat") {
        g_repeats[key] = std::chrono::steady_clock::now() +
                         std::chrono::milliseconds(item.interval_ms);
      }
      post_tap(item.x, item.y, item.duration_ms);
      return;
    } else if (item.type == "aimtank" && item.key == key) {
      g_aim_active = !g_aim_active;
      if (g_aim_active) { g_aim_x = item.x; g_aim_y = item.y; }
      return;
    }
  }
  if (!key.empty()) post_input("{\"type\":\"key\",\"key\":\"" + json_escape(key) + "\",\"action\":\"down\"}");
}

int main(int argc, char** argv) {
  std::string title;
  sl::OwnWindowGeometry geometry;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--instance" && i + 1 < argc) g_inst = argv[++i];
    else if (a == "--package" && i + 1 < argc) g_package = argv[++i];
    else if (a == "--own-window") g_own_window = true;
    else if (a == "--host" && i + 1 < argc) g_host = argv[++i];
    else if (a == "--port" && i + 1 < argc) g_port = atoi(argv[++i]);
    else if (a == "--title" && i + 1 < argc) title = argv[++i];
    else if (a == "--window-size" && i + 1 < argc)
      geometry = sl::own_window_geometry_from_size(argv[++i]);
    else if (a == "--help") {
      printf("usage: stacklinux-viewer --instance <id> [--package <package>] [--own-window] [--window-size <WxH>] [--host 127.0.0.1] [--port 19400] [--title <t>]\n");
      return 0;
    }
  }
  if (g_own_window && !sl::valid_package(g_package)) {
    fprintf(stderr, "stacklinux-viewer: --own-window requires a valid --package\n");
    return 2;
  }
  if (g_own_window) sl::load_own_window_geometry(g_package, geometry);
  if (!g_package.empty() && sl::valid_package(g_package)) {
    g_profile.package = g_package;
    g_profile_path = sl::keymap_profile_path(g_package);
    sl::load_keymap_profile(g_profile_path, g_profile);
    g_profile.package = g_package;
  }
  if (title.empty()) title = "StackLinux - " + g_inst;
  Display* dpy = XOpenDisplay(nullptr);
  if (!dpy) {
    fprintf(stderr, "stacklinux-viewer: cannot open X display (set DISPLAY, start Xvfb or a desktop session)\n");
    return 1;
  }
  int scr = DefaultScreen(dpy);
  int w = g_own_window ? geometry.width : 1024;
  int h = g_own_window ? geometry.height : 768;
  int x = g_own_window ? geometry.x : 20;
  int y = g_own_window ? geometry.y : 20;
  Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), x, y, w, h, 1,
                                   BlackPixel(dpy, scr), BlackPixel(dpy, scr));
  XStoreName(dpy, win, title.c_str());
  if (g_own_window) {
    XClassHint class_hint;
    class_hint.res_name = const_cast<char*>("stacklinux-app");
    class_hint.res_class = const_cast<char*>("StackLinuxApp");
    XSetClassHint(dpy, win, &class_hint);
  }
  Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
  XSetWMProtocols(dpy, win, &wm_delete, 1);
  XSelectInput(dpy, win, ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
                            PointerMotionMask | StructureNotifyMask | FocusChangeMask);
  XMapWindow(dpy, win);
  XFlush(dpy);

  GC gc = DefaultGC(dpy, scr);
  unsigned long normal = WhitePixel(dpy, scr), selected = WhitePixel(dpy, scr);
  {
    XColor color, exact;
    if (XAllocNamedColor(dpy, DefaultColormap(dpy, scr), "#55ff88", &color, &exact)) normal = color.pixel;
    if (XAllocNamedColor(dpy, DefaultColormap(dpy, scr), "#ff6655", &color, &exact)) selected = color.pixel;
  }
  int fw = 0, fh = 0;
  long last_http_seq = -1;
  std::vector<unsigned char> out_buf;
  XImage* ximg = nullptr;
  int out_w = 0, out_h = 0;
  bool out_shm = false;
#if SL_HAVE_XSHM
  bool xshm_ok = XShmQueryExtension(dpy) != 0;
  XShmSegmentInfo shminfo{};
  bool shm_attached = false;
  XImage* shmimg = nullptr;
#endif
  auto destroy_output = [&]() {
#if SL_HAVE_XSHM
    if (shmimg) {
      if (shm_attached) XShmDetach(dpy, &shminfo);
      XDestroyImage(shmimg);
      shmimg = nullptr;
    }
    if (shm_attached) {
      if (shminfo.shmaddr && shminfo.shmaddr != (char*)-1) shmdt(shminfo.shmaddr);
      if (shminfo.shmid >= 0) shmctl(shminfo.shmid, IPC_RMID, nullptr);
      shminfo = XShmSegmentInfo{};
      shm_attached = false;
    }
#endif
    if (ximg) { XDestroyImage(ximg); ximg = nullptr; }
    out_w = out_h = 0;
    out_shm = false;
  };
  auto ensure_output = [&]() -> bool {
    if (out_w == w && out_h == h && (out_shm || ximg)) return true;
    destroy_output();
    if (w <= 0 || h <= 0) return false;
#if SL_HAVE_XSHM
    if (xshm_ok) {
      shminfo = XShmSegmentInfo{};
      shminfo.shmid = -1;
      XImage* im = XShmCreateImage(dpy, DefaultVisual(dpy, scr), (unsigned)DefaultDepth(dpy, scr),
                                   ZPixmap, nullptr, &shminfo, w, h);
      if (im) {
        shminfo.shmid = shmget(IPC_PRIVATE, (size_t)im->bytes_per_line * (size_t)im->height, IPC_CREAT | 0600);
        if (shminfo.shmid >= 0) {
          void* addr = shmat(shminfo.shmid, nullptr, 0);
          if (addr != (void*)-1 && addr != nullptr) {
            shminfo.shmaddr = im->data = (char*)addr;
            shminfo.readOnly = False;
            if (XShmAttach(dpy, &shminfo)) {
              XSync(dpy, False);
              shmimg = im;
              shm_attached = true;
              out_w = w; out_h = h; out_shm = true;
              return true;
            }
            shmdt(addr);
          }
          shmctl(shminfo.shmid, IPC_RMID, nullptr);
        }
        XDestroyImage(im);
      }
      shminfo = XShmSegmentInfo{};
      xshm_ok = false;
      fprintf(stderr, "stacklinux-viewer: MIT-SHM setup failed, using XPutImage\n");
    }
#endif
    out_buf.resize((size_t)w * (size_t)h * 4);
    ximg = XCreateImage(dpy, DefaultVisual(dpy, scr), (unsigned)DefaultDepth(dpy, scr), ZPixmap, 0,
                        (char*)out_buf.data(), (unsigned)w, (unsigned)h, 32, w * 4);
    if (!ximg) return false;
    ximg->byte_order = LSBFirst;
    ximg->bitmap_bit_order = LSBFirst;
    out_w = w; out_h = h; out_shm = false;
    return true;
  };
  // Scaling state: maps are rebuilt only when source or window size changes.
  std::vector<int> xmap, ymap;
  int map_sw = 0, map_sh = 0, map_ww = 0, map_wh = 0;
  int map_dw = 0, map_dh = 0, map_ox = 0, map_oy = 0;
  auto prepare_scaling = [&](int sw, int sh) {
    if (map_sw == sw && map_sh == sh && map_ww == w && map_wh == h) return;
    map_sw = sw; map_sh = sh; map_ww = w; map_wh = h;
    double fit = std::min((double)w / sw, (double)h / sh);
    map_dw = std::max(1, (int)(sw * fit));
    map_dh = std::max(1, (int)(sh * fit));
    map_ox = (w - map_dw) / 2;
    map_oy = (h - map_dh) / 2;
    xmap.assign((size_t)map_dw, 0);
    for (int x = 0; x < map_dw; x++) xmap[(size_t)x] = std::min(sw - 1, (x * sw) / map_dw);
    ymap.assign((size_t)map_dh, 0);
    for (int y = 0; y < map_dh; y++) ymap[(size_t)y] = std::min(sh - 1, (y * sh) / map_dh);
  };
  unsigned char* dst = nullptr;
  int dst_stride = 0;
  auto convert_rows = [&](const unsigned char* s, int sw, int sh) {
    for (int y = 0; y < h; y++) {
      unsigned char* row = dst + (size_t)y * dst_stride;
      if (sw == w && sh == h) {
        const unsigned char* sr = s + (size_t)y * sw * 4;
        for (int x = 0; x < w; x++) {
          row[x * 4 + 0] = sr[x * 4 + 2];
          row[x * 4 + 1] = sr[x * 4 + 1];
          row[x * 4 + 2] = sr[x * 4 + 0];
          row[x * 4 + 3] = 0;
        }
      } else {
        if (y < map_oy || y >= map_oy + map_dh) { memset(row, 0, (size_t)w * 4); continue; }
        int sy = ymap[(size_t)(y - map_oy)];
        const unsigned char* sr = s + (size_t)sy * sw * 4;
        memset(row, 0, (size_t)map_ox * 4);
        for (int x = 0; x < map_dw; x++) {
          const unsigned char* p = sr + (size_t)xmap[(size_t)x] * 4;
          unsigned char* q = row + (size_t)(map_ox + x) * 4;
          q[0] = p[2]; q[1] = p[1]; q[2] = p[0]; q[3] = 0;
        }
        int tail = map_ox + map_dw;
        if (tail < w) memset(row + (size_t)tail * 4, 0, (size_t)(w - tail) * 4);
      }
    }
  };
  auto render_frame = [&](const unsigned char* s, int sw, int sh) -> bool {
    if (sw <= 0 || sh <= 0 || sw > 4096 || sh > 4096) return false;
    if (!ensure_output()) return false;
    if (!(sw == w && sh == h)) prepare_scaling(sw, sh);
    if (out_shm) {
#if SL_HAVE_XSHM
      dst = (unsigned char*)shmimg->data;
      dst_stride = shmimg->bytes_per_line;
#endif
    } else {
      dst = out_buf.data();
      dst_stride = w * 4;
    }
    convert_rows(s, sw, sh);
    return true;
  };
  auto blit_frame = [&]() {
    if (out_shm) {
#if SL_HAVE_XSHM
      XShmPutImage(dpy, win, gc, shmimg, 0, 0, 0, 0, (unsigned)w, (unsigned)h, False);
      XSync(dpy, False);
#endif
    } else if (ximg) {
      ximg->data = (char*)out_buf.data();
      XPutImage(dpy, win, gc, ximg, 0, 0, 0, 0, (unsigned)w, (unsigned)h);
      XFlush(dpy);
    }
  };
  // Shared-memory frame ring with HTTP /frame as the fallback.
  int shm_fd = -1;
  void* shm_base = nullptr;
  size_t shm_len = 0;
  uint64_t shm_last_seq = 0;
  bool announced_shm = false, announced_http = false;
  auto close_frame_shm = [&]() {
    if (shm_base) { munmap(shm_base, shm_len); shm_base = nullptr; }
    if (shm_fd >= 0) { close(shm_fd); shm_fd = -1; }
    shm_len = 0;
  };
  auto open_frame_shm = [&]() -> bool {
    if (shm_base) return true;
    if (g_host != "127.0.0.1" && g_host != "localhost") return false;
    std::string name = sl::frame_shm_name(g_port, g_inst);
    int fd = shm_open(name.c_str(), O_RDONLY, 0);
    if (fd < 0) return false;
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(sl::FrameShmHeader)) { close(fd); return false; }
    void* p = mmap(nullptr, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { close(fd); return false; }
    shm_fd = fd; shm_base = p; shm_len = (size_t)st.st_size;
    return true;
  };
  auto t_last_http = std::chrono::steady_clock::now();
  auto t_last_shm = t_last_http;
  auto fps_t0 = t_last_http;
  int frames = 0;
  std::string transport = "http";
  auto update_title = [&]() {
    auto now = std::chrono::steady_clock::now();
    double secs = std::chrono::duration_cast<std::chrono::milliseconds>(now - fps_t0).count() / 1000.0;
    if (secs < 0.5 || frames == 0) return;
    char t[200];
    if (g_own_window)
      snprintf(t, sizeof(t), "%s", title.c_str());
    else
      snprintf(t, sizeof(t), "%s  [%dx%d, %.1f fps, %s]", title.c_str(), fw, fh,
               frames / secs, transport.c_str());
    XStoreName(dpy, win, t);
    XFlush(dpy);
    frames = 0;
    fps_t0 = now;
  };
  bool fetch_now = true;
  int last_mx = -1, last_my = -1;
  int key_flush = 0;
  (void)key_flush;

  for (;;) {
    while (XPending(dpy)) {
      XEvent ev;
      XNextEvent(dpy, &ev);
      if (ev.type == ClientMessage && (Atom)ev.xclient.data.l[0] == wm_delete) {
        if (!g_profile_path.empty()) sl::save_keymap_profile(g_profile_path, g_profile);
        if (g_own_window) sl::save_own_window_geometry(g_package, {x, y, w, h});
        XCloseDisplay(dpy);
        return 0;
      }
      if (ev.type == ConfigureNotify) {
        if (g_own_window) {
          Window child = None;
          XTranslateCoordinates(dpy, win, RootWindow(dpy, scr), 0, 0, &x, &y, &child);
          sl::save_own_window_geometry(g_package, {x, y, ev.xconfigure.width, ev.xconfigure.height});
        }
        if (ev.xconfigure.width != w || ev.xconfigure.height != h) {
          w = ev.xconfigure.width; h = ev.xconfigure.height;
          fetch_now = true;
        }
      } else if (ev.type == KeyPress) {
        handle_key_press(dpy, ev.xkey);
      } else if (ev.type == KeyRelease) {
        std::string k = key_name(dpy, ev.xkey);
        auto repeat = g_repeats.find(k);
        if (repeat != g_repeats.end()) g_repeats.erase(repeat);
        bool mapped = false;
        for (const auto& item : g_profile.items)
          if (item.key == k || std::find(item.keys.begin(), item.keys.end(), k) != item.keys.end()) mapped = true;
        if (!g_editing && !mapped && !k.empty())
          post_input("{\"type\":\"key\",\"key\":\"" + json_escape(k) + "\",\"action\":\"up\"}");
      } else if (ev.type == ButtonPress) {
        std::string btn = ev.xbutton.button == Button1 ? "Mouse1" : (ev.xbutton.button == Button3 ? "Mouse2" : "");
        if (ev.xbutton.button == Button1 && inside(ev.xbutton.x, ev.xbutton.y, 8, 6, 92, 24)) {
          g_editing = !g_editing;
          g_dragging = g_resizing = false;
          last_mx = -1;
          if (g_editing) XGrabKeyboard(dpy, win, False, GrabModeAsync, GrabModeAsync, CurrentTime);
          else {
            XUngrabKeyboard(dpy, CurrentTime);
            if (!g_profile_path.empty()) sl::save_keymap_profile(g_profile_path, g_profile);
          }
        } else if (g_editing && ev.xbutton.button == Button1) {
          int x = ev.xbutton.x, y = ev.xbutton.y;
          if (inside(x, y, 108, 6, 78, 24)) {
            add_item("tap");
          } else if (inside(x, y, 194, 6, 92, 24)) {
            add_item("dpad");
          } else if (inside(x, y, 294, 6, 92, 24)) {
            add_item("repeat");
          } else if (inside(x, y, 394, 6, 92, 24)) {
            add_item("aimtank");
          } else if (inside(x, y, 494, 6, 80, 24)) {
            add_item("fire");
          } else if (inside(x, y, 582, 6, 100, 24)) {
            add_item("right_click");
          } else {
            g_selected = -1;
            for (size_t i = 0; i < g_profile.items.size(); ++i) {
              const auto& item = g_profile.items[i];
              int cx = (int)(item.x * w), cy = (int)(item.y * h);
              int iw = std::max(24, (int)(item.w * w)), ih = std::max(24, (int)(item.h * h));
              if (!inside(x, y, cx - iw / 2, cy - ih / 2, iw, ih)) continue;
              g_selected = (int)i;
              g_drag_x = x;
              g_drag_y = y;
              g_resizing = x >= cx + iw / 2 - 12 && y >= cy + ih / 2 - 12;
              g_dragging = !g_resizing;
              if (g_profile.items[i].type == "dpad") g_dpad_key_index = 0;
              if (g_dragging || g_resizing)
                XGrabPointer(dpy, win, False, PointerMotionMask | ButtonReleaseMask, GrabModeAsync,
                             GrabModeAsync, None, None, CurrentTime);
              break;
            }
          }
        } else if (g_editing && ev.xbutton.button == Button3) {
          g_selected = -1;
          for (size_t i = 0; i < g_profile.items.size(); ++i) {
            const auto& item = g_profile.items[i];
            if (inside(ev.xbutton.x, ev.xbutton.y, (int)(item.x * w) - 12, (int)(item.y * h) - 12, 24, 24))
              g_selected = (int)i;
          }
          if (g_selected >= 0) {
            g_profile.items.erase(g_profile.items.begin() + g_selected);
            g_selected = -1;
          }
        } else if (!btn.empty() && !g_editing) {
          bool mapped = false;
          if (btn == "Mouse1" && g_aim_active) {
            post_tap(g_aim_x, g_aim_y, 40);
            mapped = true;
          }
          if (!mapped) {
            for (const auto& item : g_profile.items) {
              if ((item.type == "right_click" && btn == "Mouse2") ||
                  (item.type == "fire" && item.key == btn)) {
                post_tap(item.x, item.y, item.duration_ms);
                mapped = true;
                break;
              }
            }
          }
          if (!mapped) {
            post_input("{\"type\":\"mouse_button\",\"key\":\"" + btn + "\",\"action\":\"down\"}");
            if (btn == "Mouse1")
              post_tap(norm(ev.xbutton.x, w), norm(ev.xbutton.y, h), 40);
          }
        }
      } else if (ev.type == ButtonRelease) {
        std::string btn = ev.xbutton.button == Button1 ? "Mouse1" : (ev.xbutton.button == Button3 ? "Mouse2" : "");
        if (g_editing && ev.xbutton.button == Button1) {
          g_dragging = g_resizing = false;
          XUngrabPointer(dpy, CurrentTime);
        } else if (!g_editing && !btn.empty()) {
          bool mapped = false;
          for (const auto& item : g_profile.items)
            if ((item.type == "right_click" && btn == "Mouse2") ||
                (item.type == "fire" && item.key == btn)) mapped = true;
          if (!mapped) post_input("{\"type\":\"mouse_button\",\"key\":\"" + btn + "\",\"action\":\"up\"}");
        }
      } else if (ev.type == MotionNotify) {
        if (g_editing && g_selected >= 0 && g_selected < (int)g_profile.items.size() && (g_dragging || g_resizing)) {
          auto& item = g_profile.items[g_selected];
          if (g_dragging) {
            item.x = norm((int)(item.x * w) + ev.xmotion.x - g_drag_x, w);
            item.y = norm((int)(item.y * h) + ev.xmotion.y - g_drag_y, h);
          } else {
            item.w = std::clamp(item.w + (double)(ev.xmotion.x - g_drag_x) / std::max(1, w), 0.02, 1.0);
            item.h = std::clamp(item.h + (double)(ev.xmotion.y - g_drag_y) / std::max(1, h), 0.02, 1.0);
          }
          g_drag_x = ev.xmotion.x;
          g_drag_y = ev.xmotion.y;
        } else if (!g_editing && last_mx >= 0) {
          int dx = ev.xmotion.x - last_mx, dy = ev.xmotion.y - last_my;
          double old_aim_x = g_aim_x, old_aim_y = g_aim_y;
          if (g_aim_active) {
            g_aim_x = std::clamp(g_aim_x + (double)dx / std::max(1, w), 0.0, 1.0);
            g_aim_y = std::clamp(g_aim_y + (double)dy / std::max(1, h), 0.0, 1.0);
          }
          bool has_aim = std::any_of(g_profile.items.begin(), g_profile.items.end(),
                                     [](const sl::KeymapItem& item) { return item.type == "aimtank"; });
          if ((dx || dy) && has_aim && g_aim_active) {
            post_input("{\"type\":\"swipe\",\"x\":" + std::to_string(old_aim_x) +
                       ",\"y\":" + std::to_string(old_aim_y) +
                       ",\"x2\":" + std::to_string(g_aim_x) +
                       ",\"y2\":" + std::to_string(g_aim_y) + ",\"duration_ms\":25}");
          }
        }
        last_mx = ev.xmotion.x; last_my = ev.xmotion.y;
      }
    }

    auto now = std::chrono::steady_clock::now();
    for (auto& repeat : g_repeats) {
      if (now < repeat.second) continue;
      auto item = std::find_if(g_profile.items.begin(), g_profile.items.end(), [&](const sl::KeymapItem& entry) {
        return entry.type == "repeat" && entry.key == repeat.first;
      });
      if (item != g_profile.items.end()) {
        post_tap(item->x, item->y, item->duration_ms);
        repeat.second = now + std::chrono::milliseconds(item->interval_ms);
      }
    }
    draw_keymap(dpy, win, gc, w, h, normal, selected);
    XFlush(dpy);
    bool got = false;
    if (open_frame_shm()) {
      auto* hdr = (sl::FrameShmHeader*)shm_base;
      uint32_t magic = __atomic_load_n(&hdr->magic, __ATOMIC_ACQUIRE);
      if (magic == sl::FRAME_SHM_MAGIC && hdr->version == sl::FRAME_SHM_VERSION &&
          hdr->header_size == sizeof(sl::FrameShmHeader)) {
        uint64_t s1 = __atomic_load_n(&hdr->seq, __ATOMIC_ACQUIRE);
        if (s1 != 0 && s1 != shm_last_seq) {
          uint32_t slot = __atomic_load_n(&hdr->slot, __ATOMIC_RELAXED);
          int sw = (int)hdr->width, sh = (int)hdr->height;
          uint32_t sb = hdr->slot_bytes;
          size_t total = sizeof(sl::FrameShmHeader) + (size_t)sb * sl::FRAME_SHM_SLOTS;
          if (total > shm_len) {
            close_frame_shm();
          } else if (slot < sl::FRAME_SHM_SLOTS && sw > 0 && sh > 0 &&
                     sb == (uint32_t)((size_t)sw * (size_t)sh * 4)) {
            const unsigned char* s = (const unsigned char*)shm_base + sizeof(sl::FrameShmHeader) + (size_t)slot * sb;
            if (render_frame(s, sw, sh)) {
              uint64_t s2 = __atomic_load_n(&hdr->seq, __ATOMIC_ACQUIRE);
              if (s2 == s1) {
                blit_frame();
                shm_last_seq = s1;
                fw = sw; fh = sh;
                transport = "shm";
                if (!announced_shm) {
                  announced_shm = true;
                  fprintf(stderr, "stacklinux-viewer: frame transport: shared memory\n");
                }
                frames++;
                got = true;
                t_last_shm = now;
                update_title();
              }
            }
          }
        }
      }
    }
    bool shm_stale = !shm_base ||
                     std::chrono::duration_cast<std::chrono::milliseconds>(now - t_last_shm).count() > 1000;
    bool due = std::chrono::duration_cast<std::chrono::milliseconds>(now - t_last_http).count() >= 40;
    if (!got && shm_stale && (due || fetch_now)) {
      fetch_now = false;
      t_last_http = now;
      HttpResponse r;
      if (http_request("GET", "/api/instances/" + g_inst + "/frame?format=rgba", "", r) && r.status == 200) {
        long seq = header_num(r.headers, "x-seq");
        int iw = (int)header_num(r.headers, "x-width");
        int ih = (int)header_num(r.headers, "x-height");
        if (iw > 0 && ih > 0 && r.body.size() >= (size_t)iw * ih * 4 && seq != last_http_seq) {
          last_http_seq = seq;
          if (render_frame((const unsigned char*)r.body.data(), iw, ih)) {
            blit_frame();
            fw = iw; fh = ih;
            transport = "http";
            if (!announced_http) {
              announced_http = true;
              fprintf(stderr, "stacklinux-viewer: frame transport: HTTP fallback\n");
            }
            frames++;
            got = true;
            update_title();
          }
        }
      }
    }
    struct pollfd pf{XConnectionNumber(dpy), POLLIN, 0};
    poll(&pf, 1, shm_base ? 1 : 5);
  }
}
