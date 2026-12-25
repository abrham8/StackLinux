#include <cstdlib>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <unistd.h>

#include "util.hpp"

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const std::string path = std::string(argv[1]) + "/instance.log";
  const std::string oversized(1024 * 1024 + 1, 'x');
  if (!sl::write_file(path, oversized + "\nold lines\n") ||
      !sl::append_file(path, "newest lines\n")) {
    std::cerr << "could not append oversized test log\n";
    return 1;
  }
  const std::string old_copy = sl::read_file(path + ".1");
  if (old_copy.find("old lines\n") == std::string::npos ||
      sl::read_file(path) != "newest lines\n") {
    std::cerr << "over-limit log was not rotated before append\n";
    return 1;
  }
  if (!sl::append_file(path, oversized) || !sl::append_file(path, "latest lines\n")) {
    std::cerr << "could not trigger replacement rotation\n";
    return 1;
  }
  if (sl::read_file(path) != "latest lines\n" ||
      sl::read_file(path + ".1").find("newest lines\n") == std::string::npos) {
    std::cerr << "rotation did not retain the newest lines and replace .1\n";
    return 1;
  }
  if (!sl::append_file(path, oversized)) return 1;
  const int child_log = open(path.c_str(), O_WRONLY | O_APPEND);
  if (child_log < 0 || !sl::rotate_log_file(path)) {
    std::cerr << "could not rotate a log with an open child descriptor\n";
    return 1;
  }
  const std::string child_line = "child continues writing\n";
  if (write(child_log, child_line.data(), child_line.size()) !=
          static_cast<ssize_t>(child_line.size()) ||
      close(child_log) != 0 || !sl::append_file(path, "fresh append\n") ||
      sl::read_file(path + ".1").find(child_line) == std::string::npos ||
      sl::read_file(path) != "fresh append\n") {
    std::cerr << "rotation interrupted a child write or did not recreate the log\n";
    return 1;
  }
  std::cout << "PASS: over-limit log rotated and newest lines survived\n";
  return 0;
}
