// StackLinux daemon - dependency-free PNG encoder (RGBA8, stored deflate blocks).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sl {

inline uint32_t png_crc32(const uint8_t* d, size_t n, uint32_t crc = 0xFFFFFFFFu) {
  static uint32_t table[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
    init = true;
  }
  for (size_t i = 0; i < n; i++) crc = table[(crc ^ d[i]) & 0xFF] ^ (crc >> 8);
  return crc;
}
inline uint32_t png_adler32(const uint8_t* d, size_t n) {
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < n; i++) { a = (a + d[i]) % 65521; b = (b + a) % 65521; }
  return (b << 16) | a;
}
inline void png_be32(std::string& s, uint32_t v) {
  s.push_back(char((v >> 24) & 0xFF)); s.push_back(char((v >> 16) & 0xFF));
  s.push_back(char((v >> 8) & 0xFF)); s.push_back(char(v & 0xFF));
}
inline void png_chunk(std::string& out, const char* type, const std::string& data) {
  png_be32(out, (uint32_t)data.size());
  std::string td = std::string(type, 4) + data;
  out += td;
  png_be32(out, png_crc32((const uint8_t*)td.data(), td.size()) ^ 0xFFFFFFFFu);
}

// rgba: w*h*4 bytes. Produces a valid PNG (zlib stored blocks; ~size + 5%).
inline std::string encode_png(const uint8_t* rgba, int w, int h) {
  std::string raw;
  raw.reserve((size_t)(w * 4 + 1) * h);
  for (int y = 0; y < h; y++) {
    raw.push_back('\0');
    raw.append((const char*)rgba + (size_t)y * w * 4, (size_t)w * 4);
  }
  std::string z;
  z.push_back(char(0x78)); z.push_back(char(0x01));
  size_t pos = 0;
  while (pos < raw.size()) {
    size_t n = std::min<size_t>(65535, raw.size() - pos);
    bool last = pos + n >= raw.size();
    z.push_back(char(last ? 1 : 0));
    z.push_back(char(n & 0xFF)); z.push_back(char((n >> 8) & 0xFF));
    z.push_back(char(~n & 0xFF)); z.push_back(char((~n >> 8) & 0xFF));
    z.append(raw, pos, n);
    pos += n;
  }
  png_be32(z, png_adler32((const uint8_t*)raw.data(), raw.size()));
  std::string out = "\x89PNG\r\n\x1a\n";
  std::string ihdr;
  png_be32(ihdr, (uint32_t)w); png_be32(ihdr, (uint32_t)h);
  ihdr.push_back(8); ihdr.push_back(6); ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
  png_chunk(out, "IHDR", ihdr);
  png_chunk(out, "IDAT", z);
  png_chunk(out, "IEND", "");
  return out;
}

}  // namespace sl
