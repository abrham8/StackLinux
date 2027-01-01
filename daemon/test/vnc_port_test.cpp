// Two farm instances start at the same moment, so two threads pick a VNC display
// at the same time. They must never get the same port (boot check 212 on 6417f2c
// gave farm-1 and farm-2 both 127.0.0.1:5901, and farm-1 failed to start).
#include "../src/vnc_port.hpp"

#include <cassert>
#include <cstdio>
#include <thread>
#include <vector>

int main() {
  // A pick comes back reserved: the same call twice gives two different ports.
  int a = 0, b = 0;
  int da = sl::pick_free_vnc_display(0, 0, &a);
  int db = sl::pick_free_vnc_display(0, 0, &b);
  assert(da >= 0 && db >= 0);
  assert(a != b);
  assert(da != db);

  // Releasing a port makes it available again.
  sl::release_vnc_port(a);
  int c = 0;
  int dc = sl::pick_free_vnc_display(0, 0, &c);
  assert(dc >= 0);
  assert(c == a);

  // Ports to avoid are never picked.
  int d = 0;
  int dd = sl::pick_free_vnc_display(5901, 5902, &d);
  assert(dd >= 0);
  assert(d != 5901 && d != 5902);

  // Many threads at once: every port is unique.
  sl::release_vnc_port(b);
  sl::release_vnc_port(c);
  sl::release_vnc_port(d);
  std::vector<int> ports;
  std::mutex pmu;
  std::vector<std::thread> th;
  for (int i = 0; i < 8; ++i) {
    th.emplace_back([&]() {
      int p = 0;
      if (sl::pick_free_vnc_display(0, 0, &p) >= 0) {
        std::lock_guard<std::mutex> lk(pmu);
        ports.push_back(p);
      }
    });
  }
  for (auto& t : th) t.join();
  assert(ports.size() == 8);
  for (size_t i = 0; i < ports.size(); ++i)
    for (size_t j = i + 1; j < ports.size(); ++j)
      assert(ports[i] != ports[j]);
  for (int p : ports) sl::release_vnc_port(p);

  std::puts("vnc_port_test: ok");
  return 0;
}
