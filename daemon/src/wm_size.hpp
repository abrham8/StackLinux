#pragma once

#include <cstdlib>
#include <string>

namespace sl {

// Read one "Override size: 800x600" or "Physical size: 1024x768" line from a
// "wm size" answer. Returns false when that line is absent or unreadable.
inline bool parse_wm_size_line(const std::string& out, const std::string& key, int* w, int* h) {
  size_t p = out.find(key);
  if (p == std::string::npos) return false;
  p += key.size();
  while (p < out.size() && out[p] == ' ') ++p;
  size_t x = out.find('x', p);
  if (x == std::string::npos) return false;
  std::string ws = out.substr(p, x - p);
  size_t e = x + 1;
  while (e < out.size() && out[e] >= '0' && out[e] <= '9') ++e;
  std::string hs = out.substr(x + 1, e - x - 1);
  if (ws.empty() || hs.empty()) return false;
  for (char c : ws) if (c < '0' || c > '9') return false;
  for (char c : hs) if (c < '0' || c > '9') return false;
  *w = std::atoi(ws.c_str());
  *h = std::atoi(hs.c_str());
  return *w > 0 && *h > 0;
}

// The size Android composes at. An override wins over the physical panel,
// because app pixels follow the override once the display has been resized.
inline bool parse_wm_size(const std::string& out, int* w, int* h) {
  int ow = 0, oh = 0, pw = 0, ph = 0;
  if (parse_wm_size_line(out, "Override size:", &ow, &oh)) {
    *w = ow;
    *h = oh;
    return true;
  }
  if (parse_wm_size_line(out, "Physical size:", &pw, &ph)) {
    *w = pw;
    *h = ph;
    return true;
  }
  return false;
}

}  // namespace sl
