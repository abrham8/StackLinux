#include "../src/guest_cpu.hpp"

#include <cassert>

int main() {
  // TCG always gets the named model, so Houdini sees GenuineIntel.
  assert(sl::select_guest_cpu(false, "Skylake-Client") == "Skylake-Client");
  assert(sl::select_guest_cpu(false, "Skylake-Client") != "host");

  // KVM always gets the real host CPU, on an Intel host and on an AMD host.
  assert(sl::select_guest_cpu(true, "Skylake-Client") == "host");
}
