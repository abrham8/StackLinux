// Test for daemon-side adb health check and recovery.
// A fake adb binary and a fake server file model the host adb server. The test
// kills the server, checks that the link is unhealthy, runs AdbRecovery::recover,
// and checks that the server/transport is restored in the right order.
#include "adb.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace sl;

static int g_failures = 0;
#define CHECK(cond, msg) do { \
  if (!(cond)) { std::cerr << "FAIL: " << msg << "\n"; ++g_failures; } \
} while (0)

static void write_file_exec(const std::string& path, const std::string& data) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  f << data;
  f.close();
  chmod(path.c_str(), 0755);
}

static std::string read_all(const std::string& path) {
  std::ifstream f(path);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

int main() {
  char tmpl[] = "/tmp/sl-adb-recover-test-XXXXXX";
  char* tmp = mkdtemp(tmpl);
  if (!tmp) {
    std::cerr << "could not create temp dir\n";
    return 1;
  }
  const std::string dir = tmp;
  const std::string state = dir + "/state";
  const std::string adb_path = dir + "/fake-adb";
  const std::string lock_path = dir + "/adb.lock";
  mkdir(state.c_str(), 0755);
  setenv("FAKE_ADB_DIR", state.c_str(), 1);
  setenv("SL_ADB", adb_path.c_str(), 1);

  // Fake adb: a server file is present while the server runs. "offline" and
  // "shell_dead" files model the two failure states.
  const std::string script = R"SH(#!/bin/sh
D="$FAKE_ADB_DIR"
mkdir -p "$D"
while [ "$1" = "-s" ]; do shift 2; done
case "$1" in
  get-state)
    if [ ! -f "$D/server" ]; then echo "error: no server" >&2; exit 1; fi
    if [ -f "$D/offline" ]; then echo offline; exit 0; fi
    echo device
    exit 0
    ;;
  shell)
    if [ ! -f "$D/server" ] || [ -f "$D/offline" ] || [ -f "$D/shell_dead" ]; then
      echo "error: device offline" >&2
      exit 1
    fi
    exit 0
    ;;
  reconnect)
    echo "reconnect $2" >> "$D/calls.log"
    exit 0
    ;;
  kill-server)
    echo "kill-server" >> "$D/calls.log"
    rm -f "$D/server" "$D/offline" "$D/shell_dead"
    exit 0
    ;;
  start-server)
    echo "start-server" >> "$D/calls.log"
    touch "$D/server"
    exit 0
    ;;
  connect)
    echo "connect $2" >> "$D/calls.log"
    if [ -f "$D/server" ]; then
      rm -f "$D/offline" "$D/shell_dead"
      echo "connected to $2"
      exit 0
    fi
    echo "cannot connect to $2" >&2
    exit 1
    ;;
  forward)
    echo "forward $*" >> "$D/calls.log"
    exit 0
    ;;
esac
exit 0
)SH";
  write_file_exec(adb_path, script);

  Adb adb;
  adb.serial = "127.0.0.1:15999";

  // Start with a healthy fake server and link.
  write_file_exec(state + "/server", "");
  CHECK(AdbRecovery::healthy(adb), "healthy link should pass get-state + shell true");

  // A device that reports "device" but fails the cheap shell check is unhealthy.
  write_file_exec(state + "/shell_dead", "");
  CHECK(!AdbRecovery::healthy(adb), "dead shell should fail health check");
  std::remove((state + "/shell_dead").c_str());
  CHECK(AdbRecovery::healthy(adb), "link should be healthy again");

  // Kill the adb server, as an external fault or a wedged server would.
  sl::run({adb_path, "kill-server"}, 5000);
  CHECK(!AdbRecovery::healthy(adb), "killed adb server must fail health check");
  std::remove((state + "/calls.log").c_str());

  std::vector<std::string> logs;
  bool forward_called = false;
  auto log = [&](const std::string& s) { logs.push_back(s); };
  auto repair_forward = [&]() {
    forward_called = true;
    sl::run({adb_path, "-s", adb.serial, "forward", "tcp:27199", "localabstract:scrcpy"}, 5000);
    return true;
  };
  AdbRecovery::Report rep = AdbRecovery::recover(adb, adb.serial, lock_path, log, repair_forward);
  CHECK(rep.ok, "recovery should restore the link after adb server kill");
  CHECK(rep.server_restarted, "recovery should report server restart");
  CHECK(rep.forward_restarted && forward_called, "recovery should restart the daemon-owned forward");
  CHECK(AdbRecovery::healthy(adb), "link should be healthy after recovery");

  const std::string calls = read_all(state + "/calls.log");
  const size_t re_pos = calls.find("reconnect offline");
  const size_t kill_pos = calls.find("kill-server");
  const size_t start_pos = calls.find("start-server");
  const size_t connect_pos = calls.find("connect 127.0.0.1:15999");
  const size_t forward_pos = calls.find("forward tcp:27199");
  CHECK(re_pos != std::string::npos, "recovery must run reconnect offline");
  CHECK(kill_pos != std::string::npos && kill_pos > re_pos, "recovery must run kill-server after reconnect offline");
  CHECK(start_pos != std::string::npos && start_pos > kill_pos, "recovery must run start-server after kill-server");
  CHECK(connect_pos != std::string::npos && connect_pos > start_pos, "recovery must re-add the serial after start-server");
  CHECK(forward_pos != std::string::npos && forward_pos > connect_pos, "recovery must repair the forward last");

  CHECK(!logs.empty(), "recovery must log every step");
  for (const std::string& line : logs) {
    CHECK(line.rfind("adb-recover:", 0) == 0, "every recovery log line must start with adb-recover:");
  }
  bool saw_step1 = false, saw_step2 = false, saw_step3 = false, saw_done = false;
  for (const std::string& line : logs) {
    if (line.find("reconnect offline") != std::string::npos) saw_step1 = true;
    if (line.find("kill-server") != std::string::npos) saw_step2 = true;
    if (line.find("host adb endpoint") != std::string::npos) saw_step3 = true;
    if (line.find("done: adb link is healthy") != std::string::npos) saw_done = true;
  }
  CHECK(saw_step1 && saw_step2 && saw_step3 && saw_done, "logs must show all recovery steps and success");

  // A dead shell with a live server also recovers through the same path.
  write_file_exec(state + "/shell_dead", "");
  CHECK(!AdbRecovery::healthy(adb), "shell dead link should fail before second recovery");
  logs.clear();
  rep = AdbRecovery::recover(adb, adb.serial, lock_path, log, std::function<bool()>());
  CHECK(rep.ok && AdbRecovery::healthy(adb), "recovery should restore a dead shell");
  for (const std::string& line : logs) {
    CHECK(line.rfind("adb-recover:", 0) == 0, "second recovery log must keep adb-recover prefix");
  }

  // Console path: restarting adbd through the guest shell restores the link
  // without restarting the host adb server.
  write_file_exec(state + "/shell_dead", "");
  std::remove((state + "/calls.log").c_str());
  logs.clear();
  int console_calls = 0;
  auto console_restart = [&]() {
    ++console_calls;
    std::remove((state + "/shell_dead").c_str());
    return true;
  };
  rep = AdbRecovery::recover(adb, adb.serial, lock_path, log, std::function<bool()>(), 15000,
                             console_restart);
  CHECK(rep.ok, "console recovery should restore the link");
  CHECK(rep.path == "console", "console recovery should record path=console");
  CHECK(console_calls == 1, "console recovery should call the console restart");
  const std::string console_host_calls = read_all(state + "/calls.log");
  CHECK(console_host_calls.find("kill-server") == std::string::npos,
        "console path must not restart the host adb server when it succeeds");
  bool saw_console_result = false;
  for (const std::string& line : logs) {
    if (line.find("recovery path=console result=healthy") != std::string::npos)
      saw_console_result = true;
  }
  CHECK(saw_console_result, "console recovery must log path=console and result");

  // A failed console path must fall back to the host recovery steps.
  write_file_exec(state + "/shell_dead", "");
  std::remove((state + "/calls.log").c_str());
  logs.clear();
  auto console_fails = []() { return false; };
  rep = AdbRecovery::recover(adb, adb.serial, lock_path, log, std::function<bool()>(), 15000,
                             console_fails);
  CHECK(rep.ok && rep.path == "host", "failed console path must fall back to host recovery");
  bool saw_host_result = false;
  for (const std::string& line : logs) {
    if (line.find("recovery path=host result=healthy") != std::string::npos)
      saw_host_result = true;
  }
  CHECK(saw_host_result, "host fallback must log path=host and result");

  std::string cleanup = "rm -rf '" + dir + "'";
  if (system(cleanup.c_str()) != 0) {}
  if (g_failures == 0) {
    std::cout << "PASS: adb recovery restores link after adb server kill\n";
    return 0;
  }
  std::cerr << g_failures << " checks failed\n";
  return 1;
}
