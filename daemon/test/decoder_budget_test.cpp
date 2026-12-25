#include "decoder_budget.hpp"

#include <cerrno>
#include <csignal>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>

int main() {
  sl::DecoderBudget budget(2);
  sl::DecoderSlot slots[3];
  pid_t children[3] = {0, 0, 0};
  auto cleanup = [&] {
    for (pid_t& child : children) {
      if (child > 0) {
        kill(child, SIGTERM);
        while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
        child = 0;
      }
    }
    for (auto& slot : slots) slot.release();
  };
  auto start_fake_ffmpeg = [](pid_t& child) {
    child = fork();
    if (child == 0) {
      for (;;) pause();
    }
    return child > 0;
  };
  auto fail = [&] {
    cleanup();
    std::cerr << "FAIL: decoder budget dry-run\n";
    return 1;
  };

  int active = 0, maximum = 0;
  if (!slots[0].acquire(budget, active, maximum) ||
      !start_fake_ffmpeg(children[0]) ||
      !slots[1].acquire(budget, active, maximum) ||
      !start_fake_ffmpeg(children[1])) return fail();
  if (slots[2].acquire(budget, active, maximum)) return fail();
  auto counts = budget.counts();
  if (counts.first != 2 || counts.second != 2 ||
      sl::decoder_limit_message(active, maximum) !=
          "display limit: decoders 2/2, using screencap") return fail();
  std::cout << sl::decoder_limit_message(active, maximum) << "\n";

  kill(children[0], SIGTERM);
  while (waitpid(children[0], nullptr, 0) < 0 && errno == EINTR) {}
  children[0] = 0;
  slots[0].release();
  if (!slots[2].acquire(budget, active, maximum) ||
      !start_fake_ffmpeg(children[2])) return fail();
  counts = budget.counts();
  if (counts.first != 2 || counts.second != 2) return fail();
  cleanup();
  std::cout << "PASS: two fake ffmpeg children use the cap; refusal and slot release verified\n";
}
