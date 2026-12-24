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
}
