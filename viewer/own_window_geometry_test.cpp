#include "own_window_geometry.hpp"

#include <cassert>
#include <cstdlib>
#include <string>
#include <unistd.h>

int main() {
  auto geometry = sl::own_window_geometry_from_json(sl::json::object(), "org.example.game");
  assert(geometry.x == 50 && geometry.y == 50);
  assert(geometry.width == 900 && geometry.height == 700);

  char home[] = "/tmp/stacklinux-own-window-test-XXXXXX";
  assert(mkdtemp(home));
  assert(setenv("HOME", home, 1) == 0);
  geometry = {120, 80, 1100, 760};
  assert(sl::save_own_window_geometry("org.example.game", geometry));
  sl::OwnWindowGeometry loaded;
  assert(sl::load_own_window_geometry("org.example.game", loaded));
  assert(loaded.x == 120 && loaded.y == 80);
  assert(loaded.width == 1100 && loaded.height == 760);

  auto bounded = sl::own_window_geometry_from_json(
      sl::json{{"own_window", {{"org.example.game",
                                {{"x", -50000}, {"y", 50000}, {"width", 100}, {"height", 20000}}}}}},
      "org.example.game");
  assert(bounded.x == -32768 && bounded.y == 32768);
  assert(bounded.width == 320 && bounded.height == 16384);
  assert(!sl::save_own_window_geometry("../invalid", geometry));

  const std::string path = std::string(home) + "/.config/stacklinux/config.json";
  assert(unlink(path.c_str()) == 0);
  assert(rmdir((std::string(home) + "/.config/stacklinux").c_str()) == 0);
  assert(rmdir((std::string(home) + "/.config").c_str()) == 0);
  assert(rmdir(home) == 0);
}
