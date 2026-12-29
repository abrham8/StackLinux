// Test for the guest serial wait and the boot wedge check.
// A socketpair stands in for the QEMU serial socket and a temp file for
// serial.log, so the silence path can be tested without a real boot.
#include "serial_wait.hpp"

using namespace sl;

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

static int g_failures = 0;
#define CHECK(cond, msg) do { \
  if (!(cond)) { std::cerr << "FAIL: " << msg << "\n"; ++g_failures; } \
} while (0)

int main() {
  char tmpl[] = "/tmp/sl-boot-wedge-test-XXXXXX";
  char* tmp = mkdtemp(tmpl);
  if (!tmp) {
    std::cerr << "could not create temp dir\n";
    return 2;
  }
  const std::string log_path = std::string(tmp) + "/serial.log";
  { FILE* f = fopen(log_path.c_str(), "wb"); fclose(f); }

  // Case A: the guest socket ends at once (a guest with no serial console at all,
  // as in run 132). The wait must return at once and not wait out its timeout.
  {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { std::cerr << "socketpair\n"; return 2; }
    SerialConsole sc;
    sc.fd = sv[0];
    std::atomic<bool> run{true};
    std::string tail = "unset";
    BootWedge wedge;
    wedge.log_path = log_path;
    wedge.start();
    close(sv[1]);
    int64_t t0 = now_ms();
    bool ok = serial_wait(sc, "console:/ #", 30000, run, nullptr, &tail, log_path,
                          [&]() { return wedge.check(true); });
    int64_t took = now_ms() - t0;
    CHECK(!ok, "case A: no prompt means no match");
    CHECK(!wedge.fired, "case A: a socket that ends is not called wedged");
    CHECK(took < 5000, "case A: the wait returns when the socket ends, not at the timeout");
    CHECK(tail.empty(), "case A: tail is empty");
    sc.fd = -1;
    close(sv[0]);
  }

  // Case A2: the socket stays open and says nothing. The wait must end at its
  // own timeout, not hang, and must not call the guest wedged.
  {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { std::cerr << "socketpair\n"; return 2; }
    SerialConsole sc;
    sc.fd = sv[0];
    std::atomic<bool> run{true};
    std::string tail;
    BootWedge wedge;
    wedge.log_path = log_path;
    wedge.quiet_ms = 60000;
    wedge.start();
    int64_t t0 = now_ms();
    bool ok = serial_wait(sc, "console:/ #", 2000, run, nullptr, &tail, log_path,
                          [&]() { return wedge.check(true); });
    int64_t took = now_ms() - t0;
    CHECK(!ok, "case A2: no prompt means no match");
    CHECK(!wedge.fired, "case A2: the 3 min silence window did not pass");
    CHECK(took >= 1800 && took < 10000, "case A2: the wait ends at its timeout");
    close(sv[1]);
    sc.fd = -1;
    close(sv[0]);
  }

  // Case B: the guest prints a few early lines then stops. The wedge check must
  // turn true after quiet_ms and the wait must give up with those bytes in tail.
  {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { std::cerr << "socketpair\n"; return 2; }
    { FILE* f = fopen(log_path.c_str(), "wb"); fclose(f); }
    SerialConsole sc;
    sc.fd = sv[0];
    std::atomic<bool> run{true};
    std::thread peer([&]() {
      const std::string early = "Detecting Android-x86...\n";
      if (write(sv[1], early.data(), early.size()) < 0) return;
      std::this_thread::sleep_for(std::chrono::seconds(5));
      close(sv[1]);
    });
    std::string tail;
    BootWedge wedge;
    wedge.log_path = log_path;
    wedge.quiet_ms = 1500;
    wedge.start();
    int64_t t0 = now_ms();
    bool ok = serial_wait(sc, "console:/ #", 30000, run, nullptr, &tail, log_path,
                              [&]() { return wedge.check(true); });
    int64_t took = now_ms() - t0;
    CHECK(!ok, "case B: no prompt means no match");
    CHECK(wedge.fired, "case B: silence after early output marks the guest wedged");
    CHECK(took >= 1500, "case B: the wedge needs the full quiet window");
    CHECK(took < 12000, "case B: the wedge ends the wait well before the timeout");
    CHECK(tail.find("Detecting Android-x86") != std::string::npos,
          "case B: tail keeps the early console output");
    peer.join();
    sc.fd = -1;
    close(sv[0]);
  }

  // Case C: a normal guest prints the root prompt. No wedge, match found.
  {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { std::cerr << "socketpair\n"; return 2; }
    { FILE* f = fopen(log_path.c_str(), "wb"); fclose(f); }
    SerialConsole sc;
    sc.fd = sv[0];
    std::atomic<bool> run{true};
    std::thread peer([&]() {
      const std::string out = "Detecting Android-x86...\nconsole:/ # ";
      if (write(sv[1], out.data(), out.size()) < 0) return;
      std::this_thread::sleep_for(std::chrono::seconds(3));
      close(sv[1]);
    });
    std::string tail;
    BootWedge wedge;
    wedge.log_path = log_path;
    wedge.quiet_ms = 1500;
    wedge.start();
    bool ok = serial_wait(sc, "console:/ #", 20000, run, nullptr, &tail, log_path,
                              [&]() { return wedge.check(true); });
    CHECK(ok, "case C: the console prompt is found");
    CHECK(!wedge.fired, "case C: a guest that reached the prompt is not wedged");
    peer.join();
    sc.fd = -1;
    close(sv[0]);
  }

  // Case D: a dead qemu is never called wedged; the process check owns that.
  {
    BootWedge wedge;
    wedge.log_path = log_path;
    wedge.quiet_ms = 0;
    wedge.start();
    CHECK(!wedge.check(false), "case D: no qemu means no wedge");
  }

  unlink(log_path.c_str());
  rmdir(tmp);
  if (g_failures) {
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "boot wedge test: all checks passed\n";
  return 0;
}
