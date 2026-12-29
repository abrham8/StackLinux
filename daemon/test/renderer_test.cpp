#include "../src/renderer.hpp"

#include <cassert>

int main() {
  const std::string no_gl_devices =
      "name \"virtio-vga\", bus PCI\n"
      "name \"vmware-svga\", bus PCI\n";
  assert(sl::select_qemu_renderer("auto", true, no_gl_devices) == "software");
  assert(sl::select_qemu_renderer("virgl", true, no_gl_devices) == "software");

  const std::string gl_devices = "name \"virtio-vga-gl\", bus PCI\n";
  assert(sl::select_qemu_renderer("auto", true, gl_devices) == "virgl");
  assert(sl::select_qemu_renderer("virtio", true, no_gl_devices) == "virtio");
  assert(sl::select_qemu_renderer("auto", false, gl_devices) == "software");
  assert(!sl::qemu_has_virtio_vga_gl("name \"virtio-vga-gl-pci\", bus PCI\n"));

  // A software guest keeps plain -display none and may use VNC.
  assert(sl::select_qemu_display("software", "", true).args == "-display none");
  assert(sl::select_qemu_display("software", "", true).vnc);
  assert(sl::select_qemu_display("virtio", "/dev/dri/renderD128", true).args == "-display none");

  // virtio-vga-gl needs an EGL display, and then VNC cannot join it.
  const auto gl = sl::select_qemu_display("virgl", "/dev/dri/renderD128", true);
  assert(gl.args == "-display egl-headless,rendernode=/dev/dri/renderD128");
  assert(!gl.vnc);
  // No render node: virgl cannot work, so the display stays as it is.
  assert(sl::select_qemu_display("virgl", "", true).args == "-display none");
  assert(sl::select_qemu_display("virgl", "", true).vnc);
}
