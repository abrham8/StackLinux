#include "own_window_geometry.hpp"

#include <cassert>
#include <cstdlib>
#include <string>
#include <unistd.h>

int main() {
  auto geometry = sl::own_window_geometry_from_json(sl::json::object(), "org.example.game");
  assert(geometry.x == 50 && geometry.y == 50);
  assert(geometry.width == 900 && geometry.height == 700);

  auto small = sl::own_window_geometry_from_size("640x480");
  auto defaulted = sl::own_window_geometry_from_json(
      sl::json::object(), "org.example.game", small.width, small.height);
  assert(defaulted.x == 50 && defaulted.y == 50);
  assert(defaulted.width == 640 && defaulted.height == 480);
  auto invalid_size = sl::own_window_geometry_from_size("320x200");
  assert(invalid_size.width == 900 && invalid_size.height == 700);
  invalid_size = sl::own_window_geometry_from_size("not-a-size");
  assert(invalid_size.width == 900 && invalid_size.height == 700);
  auto saved_wins = sl::own_window_geometry_from_json(
      sl::json{{"own_window", {{"org.example.game",
                                {{"x", 120}, {"y", 80}, {"width", 1100}, {"height", 760}}}}}},
      "org.example.game", small.width, small.height);
  assert(saved_wins.x == 120 && saved_wins.y == 80);
  assert(saved_wins.width == 1100 && saved_wins.height == 760);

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
