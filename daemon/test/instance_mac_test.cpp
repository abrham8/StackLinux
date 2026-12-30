#include "../src/instance_mac.hpp"

#include <cassert>
#include <set>
#include <string>

int main() {
  // The same instance id always gives the same address.
  assert(sl::instance_mac("beta") == sl::instance_mac("beta"));

  // The address uses QEMU's 52:54:00 prefix and is 17 characters long.
  const std::string m = sl::instance_mac("beta");
  assert(m.size() == 17);
  assert(m.rfind("52:54:00:", 0) == 0);

  // It is never the QEMU default, which every instance shared before.
  assert(m != "52:54:00:12:34:56");

  // Two different instances get two different addresses.
  assert(sl::instance_mac("beta") != sl::instance_mac("beta2"));
  assert(sl::instance_mac("farm-1") != sl::instance_mac("farm-2"));

  // A room full of instance names collides nowhere.
  std::set<std::string> seen;
  for (int i = 0; i < 200; ++i) {
    seen.insert(sl::instance_mac("farm-" + std::to_string(i)));
  }
  assert(seen.size() == 200);
}
