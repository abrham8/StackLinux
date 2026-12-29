#include "../src/wm_size.hpp"

#include <cassert>

int main() {
  int w = 0, h = 0;

  // A guest that was never resized reports the panel only.
  assert(sl::parse_wm_size("Physical size: 1024x768\n", &w, &h));
  assert(w == 1024 && h == 768);

  // After a resize Android prints both, and the override is what apps draw at.
  assert(sl::parse_wm_size("Physical size: 1024x768\nOverride size: 800x600\n", &w, &h));
  assert(w == 800 && h == 600);

  // Order does not matter.
  assert(sl::parse_wm_size("Override size: 640x480\nPhysical size: 1024x768\n", &w, &h));
  assert(w == 640 && h == 480);

  // Odd spacing still parses.
  assert(sl::parse_wm_size("Physical size:   1280x720\n", &w, &h));
  assert(w == 1280 && h == 720);

  // Garbage is refused instead of giving a half size.
  assert(!sl::parse_wm_size("", &w, &h));
  assert(!sl::parse_wm_size("Physical size: x768\n", &w, &h));
  assert(!sl::parse_wm_size("Physical size: 1024x\n", &w, &h));
  assert(!sl::parse_wm_size("Physical size: bigxsmall\n", &w, &h));
}
