#include "../src/guest_cpu.hpp"

#include <cassert>

int main() {
  // TCG always gets the named model, so Houdini sees GenuineIntel.
  assert(sl::select_guest_cpu(false, false, "Skylake-Client", false) == "Skylake-Client");
  assert(sl::select_guest_cpu(false, true, "Skylake-Client", true) == "Skylake-Client");

  // KVM on an Intel host: the host CPU itself.
  assert(sl::select_guest_cpu(true, true, "Skylake-Client", false) == "host");

  // KVM on an AMD host: the Intel vendor override, unless this is a retry.
  assert(sl::select_guest_cpu(true, false, "Skylake-Client", false) ==
         "Skylake-Client,vendor=GenuineIntel");
  assert(sl::select_guest_cpu(true, false, "Skylake-Client", true) == "host");
}
