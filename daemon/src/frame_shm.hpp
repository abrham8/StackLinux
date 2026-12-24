// StackLinux shared-memory frame transport between daemon and viewer.
//
// Layout: one POSIX shm object per daemon port + instance. A fixed header is
// followed by two frame slots. The daemon writes into the slot that is not
// published, then stores the slot index and increments seq (release). The
// viewer reads seq, copies the published slot, and checks that seq did not
// change while copying. This avoids HTTP round trips and gives the viewer the
// newest frame without a poll gate. HTTP /frame stays as the fallback.
#pragma once
#include <cctype>
#include <cstdint>
#include <string>
#include <unistd.h>

namespace sl {

constexpr uint32_t FRAME_SHM_MAGIC = 0x534C4652u;  // "SLFR"
constexpr uint32_t FRAME_SHM_VERSION = 1u;
constexpr uint32_t FRAME_SHM_SLOTS = 2u;

struct FrameShmHeader {
  uint32_t magic;
  uint32_t version;
  uint32_t header_size;
  uint32_t width;
  uint32_t height;
  uint32_t format;      // 0 = RGBA8888
  uint32_t slot_count;  // 2
  uint32_t slot_bytes;  // width * height * 4
  uint64_t seq;         // incremented after every published frame
  uint32_t slot;        // index of the published slot
  uint32_t reserved;
  uint64_t slot_seq[FRAME_SHM_SLOTS];
  uint64_t reserved2[4];
};

static_assert(sizeof(FrameShmHeader) == 96, "FrameShmHeader layout changed");

inline std::string frame_shm_name(int port, const std::string& instance_id) {
  std::string s = "/stacklinux-frame-" + std::to_string((unsigned long)geteuid()) + "-" +
                  std::to_string(port) + "-";
  for (char c : instance_id) {
    s.push_back((std::isalnum((unsigned char)c) || c == '-' || c == '_') ? c : '_');
  }
  return s;
}

}  // namespace sl
