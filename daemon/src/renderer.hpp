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

// The QEMU display to pair with the guest GPU. A software or plain virtio 2D
// adapter draws into the emulated frame buffer, so -display none is enough.
// virtio-vga-gl sends guest GLES to the host GPU and needs an EGL display for
// that, so it uses egl-headless. egl-headless also owns the display slot, and
// QEMU allows one display, so -vnc cannot join it: the instance keeps the
// scrcpy stream as its frame source and VNC stays off.
struct QemuDisplay {
  std::string args;  // the -display flag and its value, ready for argv
  bool vnc;          // whether -vnc may still be added
};

inline QemuDisplay select_qemu_display(const std::string& renderer,
                                       const std::string& render_node,
                                       bool vnc_wanted) {
  if (renderer == "virgl" && !render_node.empty())
    return {"-display egl-headless,rendernode=" + render_node, false};
  return {"-display none", vnc_wanted};
}

inline bool renderer_start_error(const std::string& message) {
  return message.find("not a valid device model name") != std::string::npos ||
         message.find("failed to create gbm device") != std::string::npos ||
         message.find("gralloc-alloc is missing") != std::string::npos;
}

}  // namespace sl
