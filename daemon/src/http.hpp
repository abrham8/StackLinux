// StackLinux daemon - minimal HTTP/1.1 JSON server.
#pragma once
#include "util.hpp"
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

namespace sl {

struct HttpReq {
  std::string method, path, query, body, remote;
  std::map<std::string, std::string> headers;  // lower-case keys
  std::map<std::string, std::string> params;   // route params
  std::string header(const std::string& k) const {
    auto it = headers.find(lower(k));
    return it == headers.end() ? "" : it->second;
  }
  std::map<std::string, std::string> query_params() const {
    std::map<std::string, std::string> m;
    for (auto& kv : split(query, '&')) {
      if (kv.empty()) continue;
      auto p = kv.find('=');
      if (p == std::string::npos) m[kv] = "";
      else m[kv.substr(0, p)] = kv.substr(p + 1);
    }
    return m;
  }
};

struct HttpResp {
  int status = 200;
  std::string ctype = "application/json";
  std::string body;
  std::map<std::string, std::string> headers;
  static HttpResp json(const std::string& body, int status = 200) {
    HttpResp r; r.status = status; r.ctype = "application/json"; r.body = body; return r;
  }
  static HttpResp text(const std::string& body, int status = 200) {
    HttpResp r; r.status = status; r.ctype = "text/plain; charset=utf-8"; r.body = body; return r;
  }
};

class HttpServer {
 public:
  using Handler = std::function<HttpResp(const HttpReq&)>;
  void route(const std::string& method, const std::string& pattern, Handler h) {
    Route r; r.method = method; r.pattern = pattern; r.segs = split(pattern, '/'); r.h = std::move(h);
    routes_.push_back(std::move(r));
  }
  bool start(int port) {
    fd_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd_ < 0) return false;
    int one = 1;
    setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port);
    if (bind(fd_, (sockaddr*)&a, sizeof(a)) != 0) return false;
    if (listen(fd_, 128) != 0) return false;
    return true;
  }
  void run() {
    for (;;) {
      sockaddr_in ca{};
      socklen_t cl = sizeof(ca);
      int c = accept(fd_, (sockaddr*)&ca, &cl);
      if (c < 0) { if (errno == EINTR) continue; break; }
      fcntl(c, F_SETFD, FD_CLOEXEC);
      std::thread([this, c]() { handle(c); }).detach();
    }
  }

 private:
  struct Route {
    std::string method, pattern;
    std::vector<std::string> segs;
    Handler h;
  };
  std::vector<Route> routes_;
  int fd_ = -1;

  static bool read_http_request(int c, HttpReq& req) {
    std::string buf;
    size_t hdr_end = std::string::npos;
    char tmp[16384];
    int64_t deadline = now_ms() + 15000;
    while (hdr_end == std::string::npos) {
      if (now_ms() > deadline) return false;
      struct pollfd pf{c, POLLIN, 0};
      int pr = poll(&pf, 1, 200);
      if (pr <= 0) continue;
      ssize_t k = recv(c, tmp, sizeof(tmp), 0);
      if (k <= 0) return false;
      buf.append(tmp, (size_t)k);
      hdr_end = buf.find("\r\n\r\n");
      if (buf.size() > 1 << 20) return false;
    }
    std::string head = buf.substr(0, hdr_end);
    std::string rest = buf.substr(hdr_end + 4);
    auto lines = split(head, '\n');
    if (lines.empty()) return false;
    auto rl = split(trim(lines[0]), ' ');
    if (rl.size() < 2) return false;
    req.method = rl[0];
    std::string target = rl[1];
    auto q = target.find('?');
    if (q == std::string::npos) req.path = target;
    else { req.path = target.substr(0, q); req.query = target.substr(q + 1); }
    for (size_t i = 1; i < lines.size(); i++) {
      std::string l = trim(lines[i]);
      auto p = l.find(':');
      if (p == std::string::npos) continue;
      req.headers[lower(trim(l.substr(0, p)))] = trim(l.substr(p + 1));
    }
    size_t need = 0;
    auto cl = req.header("content-length");
    if (!cl.empty()) need = (size_t)strtoull(cl.c_str(), nullptr, 10);
    req.body = rest;
    while (req.body.size() < need) {
      if (now_ms() > deadline + 60000) return false;
      struct pollfd pf{c, POLLIN, 0};
      int pr = poll(&pf, 1, 500);
      if (pr <= 0) continue;
      ssize_t k = recv(c, tmp, sizeof(tmp), 0);
      if (k <= 0) break;
      req.body.append(tmp, (size_t)k);
    }
    if (req.body.size() > need) req.body.resize(need);
    return true;
  }

  static void send_all(int c, const std::string& d) {
    size_t off = 0;
    while (off < d.size()) {
      ssize_t k = send(c, d.data() + off, d.size() - off, MSG_NOSIGNAL);
      if (k <= 0) { if (k < 0 && errno == EINTR) continue; break; }
      off += (size_t)k;
    }
  }

  void handle(int c) {
    struct timeval tv{60, 0};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int one = 1;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    HttpReq req;
    HttpResp resp;
    if (!read_http_request(c, req)) { close(c); return; }
    bool matched = false;
    for (auto& r : routes_) {
      if (r.method != req.method && r.method != "*") continue;
      auto segs = split(req.path, '/');
      if (segs.size() != r.segs.size()) continue;
      std::map<std::string, std::string> params;
      bool ok = true;
      for (size_t i = 0; i < segs.size(); i++) {
        if (!r.segs[i].empty() && r.segs[i][0] == ':') params[r.segs[i].substr(1)] = segs[i];
        else if (r.segs[i] != segs[i]) { ok = false; break; }
      }
      if (!ok) continue;
      req.params = params;
      try { resp = r.h(req); }
      catch (const std::exception& e) { resp = HttpResp::json(std::string("{\"error\":\"") + e.what() + "\"}", 500); }
      matched = true;
      break;
    }
    if (!matched) resp = HttpResp::json("{\"error\":\"not found\"}", 404);
    const char* reasons[] = {"OK", "Created", "Accepted", "No Content", "Bad Request", "Unauthorized", "Forbidden", "Not Found", "Conflict", "Internal Server Error"};
    int ri = (resp.status >= 200 && resp.status < 300) ? resp.status - 200 : (resp.status == 400 ? 4 : resp.status == 404 ? 7 : 9);
    std::string out = "HTTP/1.1 " + std::to_string(resp.status) + " " + reasons[ri] + "\r\n";
    out += "Content-Type: " + resp.ctype + "\r\n";
    out += "Content-Length: " + std::to_string(resp.body.size()) + "\r\n";
    out += "Cache-Control: no-store\r\n";
    out += "Access-Control-Allow-Origin: *\r\n";
    for (auto& kv : resp.headers) out += kv.first + ": " + kv.second + "\r\n";
    out += "Connection: close\r\n\r\n";
    send_all(c, out);
    if (req.method != "HEAD") send_all(c, resp.body);
    close(c);
  }
};

}  // namespace sl
