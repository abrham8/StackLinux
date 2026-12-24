#pragma once

#include "../daemon/third_party/json.hpp"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

namespace sl {

using json = nlohmann::json;

struct KeymapItem {
  std::string type = "tap";
  std::string key;
  std::vector<std::string> keys;
  double x = 0.5, y = 0.5, w = 0.06, h = 0.06;
  int interval_ms = 80, duration_ms = 40;
};

struct KeymapProfile {
  std::string package;
  std::vector<KeymapItem> items;
};

inline bool valid_package(const std::string& package) {
  return !package.empty() &&
         std::all_of(package.begin(), package.end(), [](unsigned char c) {
           return std::isalnum(c) || c == '.' || c == '_' || c == '-';
         });
}

inline std::string keymap_profile_path(const std::string& package) {
  const char* home = std::getenv("HOME");
  if (!home || !*home || !valid_package(package)) return {};
  return std::string(home) + "/.config/stacklinux/keymaps/" + package + ".json";
}

inline KeymapProfile keymap_profile_from_json(const json& value) {
  KeymapProfile profile;
  profile.package = value.value("package", "");
  if (!value.contains("items") || !value["items"].is_array()) return profile;
  for (const auto& entry : value["items"]) {
    if (!entry.is_object()) continue;
    KeymapItem item;
    item.type = entry.value("type", "tap");
    item.key = entry.value("key", "");
    item.x = std::clamp(entry.value("x", 0.5), 0.0, 1.0);
    item.y = std::clamp(entry.value("y", 0.5), 0.0, 1.0);
    item.w = std::clamp(entry.value("w", 0.06), 0.01, 1.0);
    item.h = std::clamp(entry.value("h", 0.06), 0.01, 1.0);
    item.interval_ms = std::clamp(entry.value("interval_ms", 80), 20, 2000);
    item.duration_ms = std::clamp(entry.value("duration_ms", 40), 10, 1000);
    if (entry.contains("keys") && entry["keys"].is_array()) {
      for (const auto& key : entry["keys"])
        if (key.is_string()) item.keys.push_back(key.get<std::string>());
    }
    profile.items.push_back(std::move(item));
  }
  return profile;
}

inline json keymap_profile_to_json(const KeymapProfile& profile) {
  json result{{"package", profile.package}, {"items", json::array()}};
  for (const auto& item : profile.items) {
    json entry{{"type", item.type}, {"key", item.key}, {"x", item.x}, {"y", item.y},
               {"w", item.w}, {"h", item.h}, {"interval_ms", item.interval_ms},
               {"duration_ms", item.duration_ms}};
    if (!item.keys.empty()) entry["keys"] = item.keys;
    result["items"].push_back(std::move(entry));
  }
  return result;
}

inline bool load_keymap_profile(const std::string& path, KeymapProfile& profile) {
  std::ifstream input(path);
  if (!input) return false;
  try {
    json value;
    input >> value;
    profile = keymap_profile_from_json(value);
    return true;
  } catch (...) {
    return false;
  }
}

inline bool save_keymap_profile(const std::string& path, const KeymapProfile& profile) {
  const auto slash = path.find_last_of('/');
  if (slash == std::string::npos) return false;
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
  output << keymap_profile_to_json(profile).dump(2) << '\n';
  return static_cast<bool>(output);
}

}  // namespace sl
