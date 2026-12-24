#pragma once

#include <cctype>
#include <string>

namespace sl {

inline bool qemu_has_virtio_vga_gl(const std::string& device_help) {
  const std::string device = "virtio-vga-gl";
  size_t pos = device_help.find(device);
  while (pos != std::string::npos) {
    bool left_boundary = pos == 0 ||
                         (!std::isalnum(static_cast<unsigned char>(device_help[pos - 1])) &&
                          device_help[pos - 1] != '-');
    size_t end = pos + device.size();
    bool right_boundary = end == device_help.size() ||
                          (!std::isalnum(static_cast<unsigned char>(device_help[end])) &&
                           device_help[end] != '-');
    if (left_boundary && right_boundary) return true;
    pos = device_help.find(device, pos + 1);
  }
  return false;
}

inline std::string select_qemu_renderer(const std::string& requested, bool render_node,
                                        const std::string& device_help) {
  if (!render_node || requested == "software") return "software";
  if (requested == "virtio") return "virtio";
  return qemu_has_virtio_vga_gl(device_help) ? "virgl" : "software";
}

inline bool renderer_start_error(const std::string& message) {
  return message.find("not a valid device model name") != std::string::npos ||
         message.find("failed to create gbm device") != std::string::npos ||
         message.find("gralloc-alloc is missing") != std::string::npos;
}

}  // namespace sl
