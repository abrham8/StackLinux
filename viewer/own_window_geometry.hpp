#pragma once

#include "keymap_profile.hpp"

#include <cstdlib>
#include <fstream>
#include <string>

namespace sl {

struct OwnWindowGeometry {
  int x = 50;
  int y = 50;
  int width = 900;
  int height = 700;
};

inline OwnWindowGeometry own_window_geometry_from_size(const std::string& value) {
  OwnWindowGeometry geometry;
  const auto separator = value.find('x');
  if (separator == std::string::npos || separator == 0 || separator + 1 >= value.size() ||
      value.find('x', separator + 1) != std::string::npos)
    return geometry;
  try {
    size_t width_end = 0;
    size_t height_end = 0;
    const int width = std::stoi(value.substr(0, separator), &width_end);
    const int height = std::stoi(value.substr(separator + 1), &height_end);
    if (width_end != separator || height_end != value.size() - separator - 1 ||
        width < 320 || width > 16384 || height < 240 || height > 16384)
      return geometry;
    geometry.width = width;
    geometry.height = height;
  } catch (...) {
  }
  return geometry;
}

inline std::string own_window_config_path() {
  const char* home = std::getenv("HOME");
  if (!home || !*home) return {};
  return std::string(home) + "/.config/stacklinux/config.json";
}

inline OwnWindowGeometry own_window_geometry_from_json(const json& value,
                                                        const std::string& package,
                                                        int default_width = 900,
                                                        int default_height = 700) {
  OwnWindowGeometry geometry;
  if (default_width >= 320 && default_width <= 16384 &&
      default_height >= 240 && default_height <= 16384) {
    geometry.width = default_width;
    geometry.height = default_height;
  }
  if (!valid_package(package) || !value.is_object() || !value.contains("own_window") ||
      !value["own_window"].is_object() || !value["own_window"].contains(package) ||
      !value["own_window"][package].is_object())
    return geometry;
  try {
    const auto& saved = value["own_window"][package];
    geometry.x = std::clamp(saved.value("x", geometry.x), -32768, 32768);
    geometry.y = std::clamp(saved.value("y", geometry.y), -32768, 32768);
    geometry.width = std::clamp(saved.value("width", geometry.width), 320, 16384);
    geometry.height = std::clamp(saved.value("height", geometry.height), 240, 16384);
  } catch (...) {
  }
  return geometry;
}

inline bool load_own_window_geometry(const std::string& package, OwnWindowGeometry& geometry) {
  const std::string path = own_window_config_path();
  if (path.empty() || !valid_package(package)) return false;
  std::ifstream input(path);
  if (!input) return false;
  try {
    json value;
    input >> value;
    geometry = own_window_geometry_from_json(value, package, geometry.width, geometry.height);
    return true;
  } catch (...) {
    return false;
  }
}

inline bool save_own_window_geometry(const std::string& package,
                                     const OwnWindowGeometry& geometry) {
  const std::string path = own_window_config_path();
  if (path.empty() || !valid_package(package)) return false;
  json config = json::object();
  {
    std::ifstream input(path);
    if (input) {
      try {
        input >> config;
        if (!config.is_object()) config = json::object();
      } catch (...) {
        config = json::object();
      }
    }
  }
  if (!config.contains("own_window") || !config["own_window"].is_object())
    config["own_window"] = json::object();
  config["own_window"][package] = {
      {"x", std::clamp(geometry.x, -32768, 32768)},
      {"y", std::clamp(geometry.y, -32768, 32768)},
      {"width", std::clamp(geometry.width, 320, 16384)},
      {"height", std::clamp(geometry.height, 240, 16384)}};

  const auto slash = path.find_last_of('/');
  const std::string directory = path.substr(0, slash);
  std::string current;
  for (char c : directory) {
    current += c;
    if (c == '/' || current.size() == directory.size()) {
      if (current.empty() || current == "/") continue;
      if (mkdir(current.c_str(), 0700) != 0 && errno != EEXIST) return false;
    }
  }
  std::ofstream output(path, std::ios::trunc);
  if (!output) return false;
  output << config.dump(2) << '\n';
  return static_cast<bool>(output);
}

}  // namespace sl
