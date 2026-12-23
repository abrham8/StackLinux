// StackLinux host viewer: shows an Android instance frame in a native X11 window
// and forwards keyboard / mouse input to the stacklinuxd HTTP API.
//
// Usage: stacklinux-viewer --instance <id> [--host 127.0.0.1] [--port 19400] [--title <title>]
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

static std::string g_host = "127.0.0.1";
static int g_port = 19400;
static std::string g_inst = "beta";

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

int main(int argc, char** argv) {
  std::string title;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--instance" && i + 1 < argc) g_inst = argv[++i];
    else if (a == "--host" && i + 1 < argc) g_host = argv[++i];
    else if (a == "--port" && i + 1 < argc) g_port = atoi(argv[++i]);
    else if (a == "--title" && i + 1 < argc) title = argv[++i];
    else if (a == "--help") {
      printf("usage: stacklinux-viewer --instance <id> [--host 127.0.0.1] [--port 19400] [--title <t>]\n");
      return 0;
    }
  }
  if (title.empty()) title = "StackLinux - " + g_inst;
  Display* dpy = XOpenDisplay(nullptr);
  if (!dpy) {
    fprintf(stderr, "stacklinux-viewer: cannot open X display (set DISPLAY, start Xvfb or a desktop session)\n");
    return 1;
  }
  int scr = DefaultScreen(dpy);
  int w = 1024, h = 768;
  Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 20, 20, w, h, 1,
                                   BlackPixel(dpy, scr), BlackPixel(dpy, scr));
  XStoreName(dpy, win, title.c_str());
  Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
  XSetWMProtocols(dpy, win, &wm_delete, 1);
  XSelectInput(dpy, win, ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
                            PointerMotionMask | StructureNotifyMask | FocusChangeMask);
  XMapWindow(dpy, win);
  XFlush(dpy);

  std::vector<uint8_t> px;
  int fw = 0, fh = 0;
  long last_seq = -1;
  std::vector<uint8_t> img_buf;
  XImage* img = nullptr;
  double last_w = 0, last_h = 0;
  auto t_last = std::chrono::steady_clock::now();
  int frames = 0, last_fps_frames = 0;
  auto fps_t0 = t_last;
  bool fetch_now = true;
  int last_mx = -1, last_my = -1;
  int key_flush = 0;
  (void)key_flush;

  for (;;) {
    while (XPending(dpy)) {
      XEvent ev;
      XNextEvent(dpy, &ev);
      if (ev.type == ClientMessage && (Atom)ev.xclient.data.l[0] == wm_delete) {
        XCloseDisplay(dpy);
        return 0;
      }
      if (ev.type == ConfigureNotify) {
        if (ev.xconfigure.width != w || ev.xconfigure.height != h) {
          w = ev.xconfigure.width; h = ev.xconfigure.height;
          fetch_now = true;
        }
      } else if (ev.type == KeyPress) {
        std::string k = key_name(dpy, ev.xkey);
        if (!k.empty()) post_input("{\"type\":\"key\",\"key\":\"" + json_escape(k) + "\",\"action\":\"down\"}");
      } else if (ev.type == KeyRelease) {
        std::string k = key_name(dpy, ev.xkey);
        if (!k.empty()) post_input("{\"type\":\"key\",\"key\":\"" + json_escape(k) + "\",\"action\":\"up\"}");
      } else if (ev.type == ButtonPress) {
        std::string btn = ev.xbutton.button == Button1 ? "Mouse1" : (ev.xbutton.button == Button3 ? "Mouse2" : "");
        if (!btn.empty()) {
          post_input("{\"type\":\"mouse_button\",\"key\":\"" + btn + "\",\"action\":\"down\"}");
          if (btn == "Mouse1") {
            double nx = fw > 0 ? std::min(1.0, std::max(0.0, (double)ev.xbutton.x / (w - 1))) : 0.5;
            double ny = fh > 0 ? std::min(1.0, std::max(0.0, (double)ev.xbutton.y / (h - 1))) : 0.5;
            char b[160];
            snprintf(b, sizeof(b), "{\"type\":\"tap\",\"x\":%.4f,\"y\":%.4f,\"duration_ms\":40}", nx, ny);
            post_input(b);
          }
        }
      } else if (ev.type == ButtonRelease) {
        std::string btn = ev.xbutton.button == Button1 ? "Mouse1" : (ev.xbutton.button == Button3 ? "Mouse2" : "");
        if (!btn.empty()) post_input("{\"type\":\"mouse_button\",\"key\":\"" + btn + "\",\"action\":\"up\"}");
      } else if (ev.type == MotionNotify) {
        if (last_mx >= 0) {
          int dx = ev.xmotion.x - last_mx, dy = ev.xmotion.y - last_my;
          if (dx || dy) {
            char b[128];
            snprintf(b, sizeof(b), "{\"type\":\"mouse_move\",\"dx\":%d,\"dy\":%d}", dx, dy);
            post_input(b);
          }
        }
        last_mx = ev.xmotion.x; last_my = ev.xmotion.y;
      }
    }

    auto now = std::chrono::steady_clock::now();
    bool due = std::chrono::duration_cast<std::chrono::milliseconds>(now - t_last).count() >= 40;
    if (due || fetch_now) {
      fetch_now = false;
      t_last = now;
      HttpResponse r;
      if (http_request("GET", "/api/instances/" + g_inst + "/frame?format=rgba", "", r) && r.status == 200) {
        long seq = header_num(r.headers, "x-seq");
        int iw = (int)header_num(r.headers, "x-width");
        int ih = (int)header_num(r.headers, "x-height");
        if (iw > 0 && ih > 0 && r.body.size() >= (size_t)iw * ih * 4 && seq != last_seq) {
          last_seq = seq;
          fw = iw; fh = ih;
          // The device frame is RGBA; X11 32bpp LSBFirst wants BGRX in memory.
          img_buf.resize((size_t)fw * fh * 4);
          const unsigned char* s = (const unsigned char*)r.body.data();
          unsigned char* d = img_buf.data();
          for (long i = 0; i < (long)fw * fh; i++) {
            d[i * 4 + 0] = s[i * 4 + 2];
            d[i * 4 + 1] = s[i * 4 + 1];
            d[i * 4 + 2] = s[i * 4 + 0];
            d[i * 4 + 3] = 0;
          }
          double sx = (double)w / fw, sy = (double)h / fh;
          double fit = std::min(sx, sy);
          int dw = (int)(fw * fit), dh = (int)(fh * fit);
          int ox = (w - dw) / 2, oy = (h - dh) / 2;
          if (!img || img->width != fw || img->height != fh) {
            if (img) { XDestroyImage(img); img = nullptr; }
            img = XCreateImage(dpy, DefaultVisual(dpy, scr), DefaultDepth(dpy, scr), ZPixmap, 0,
                               (char*)img_buf.data(), fw, fh, 32, fw * 4);
            img->byte_order = LSBFirst;
            img->bitmap_bit_order = LSBFirst;
          } else {
            img->data = (char*)img_buf.data();
          }
          if (dw == w && dh == h) {
            XPutImage(dpy, win, DefaultGC(dpy, scr), img, 0, 0, 0, 0, fw, fh);
          } else {
            // Scale with bilinear sampling into the window.
            static std::vector<uint32_t> scaled;
            scaled.resize((size_t)w * h);
            for (int y = 0; y < h; y++) {
              int syi = std::min(fh - 1, std::max(0, (y - oy) * fh / std::max(1, dh)));
              for (int x = 0; x < w; x++) {
                if (x < ox || x >= ox + dw || y < oy || y >= oy + dh) { scaled[(size_t)y * w + x] = 0xff000000u; continue; }
                int sxi = std::min(fw - 1, std::max(0, (x - ox) * fw / std::max(1, dw)));
                const unsigned char* p = img_buf.data() + ((size_t)syi * fw + sxi) * 4;
                scaled[(size_t)y * w + x] = ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
              }
            }
            static XImage* simg = nullptr;
            if (!simg || simg->width != w || simg->height != h) {
              if (simg) XDestroyImage(simg);
              simg = XCreateImage(dpy, DefaultVisual(dpy, scr), DefaultDepth(dpy, scr), ZPixmap, 0,
                                  (char*)scaled.data(), w, h, 32, w * 4);
              simg->byte_order = LSBFirst;
              simg->bitmap_bit_order = LSBFirst;
            } else {
              simg->data = (char*)scaled.data();
            }
            XPutImage(dpy, win, DefaultGC(dpy, scr), simg, 0, 0, 0, 0, w, h);
          }
          XFlush(dpy);
          frames++;
          if (frames == 1 || frames - last_fps_frames >= 5) {
            double secs = std::chrono::duration_cast<std::chrono::milliseconds>(now - fps_t0).count() / 1000.0;
            if (secs > 0) {
              char t[160];
              snprintf(t, sizeof(t), "%s  [%dx%d, %.1f fps]", title.c_str(), fw, fh, (frames - last_fps_frames) / secs);
              XStoreName(dpy, win, t);
            }
            last_fps_frames = frames;
            fps_t0 = now;
          }
        }
      }
    }
    struct pollfd pf{XConnectionNumber(dpy), POLLIN, 0};
    poll(&pf, 1, 30);
  }
}
