#include "keymap_profile.hpp"

#include <cassert>
#include <cstdlib>
#include <string>
#include <unistd.h>

int main() {
  const auto source = sl::json::parse(R"({
    "package":"com.example.game",
    "items":[
      {"type":"tap","key":"Space","x":0.25,"y":0.75,"w":0.1,"h":0.08},
      {"type":"dpad","keys":["W","S","A","D"],"x":0.2,"y":0.6}
    ]
  })");
  auto profile = sl::keymap_profile_from_json(source);
  assert(profile.package == "com.example.game");
  assert(profile.items.size() == 2);
  assert(profile.items[0].key == "Space");
  assert(profile.items[0].x == 0.25);
  assert(profile.items[1].keys.size() == 4);
  profile.items[0].x = 2.0;
  auto round_trip = sl::keymap_profile_from_json(sl::keymap_profile_to_json(profile));
  assert(round_trip.items[0].x == 1.0);
  assert(sl::valid_package(profile.package));
  assert(!sl::valid_package("../other"));

  char home[] = "/tmp/stacklinux-keymap-test-XXXXXX";
  assert(mkdtemp(home));
  assert(setenv("HOME", home, 1) == 0);
  const auto path = sl::keymap_profile_path(profile.package);
  assert(sl::save_keymap_profile(path, profile));
  sl::KeymapProfile loaded;
  assert(sl::load_keymap_profile(path, loaded));
  assert(loaded.package == profile.package);
  assert(loaded.items.size() == profile.items.size());
  assert(unlink(path.c_str()) == 0);
  std::string directory = std::string(home) + "/.config/stacklinux/keymaps";
  assert(rmdir(directory.c_str()) == 0);
  directory = std::string(home) + "/.config/stacklinux";
  assert(rmdir(directory.c_str()) == 0);
  directory = std::string(home) + "/.config";
  assert(rmdir(directory.c_str()) == 0);
  assert(rmdir(home) == 0);
}
