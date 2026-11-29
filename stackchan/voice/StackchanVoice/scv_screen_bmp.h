#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

// The CoreS3 produces top-down BGR24 rows. At this width no row padding is needed.
namespace screen_bmp {
constexpr int width = 320, height = 240;
constexpr size_t headerSize = 54;
constexpr size_t pixelBytes = width * height * 3;
constexpr size_t fileSize = headerSize + pixelBytes;
static_assert((width * 3) % 4 == 0, "BMP rows must be four-byte aligned");

inline void put32(uint8_t* dest, uint32_t value) {
  for (unsigned i = 0; i < 4; ++i) dest[i] = uint8_t(value >> (8 * i));
}

inline void writeHeader(uint8_t* data) {
  std::memset(data, 0, headerSize);
  data[0] = 'B'; data[1] = 'M';
  put32(data + 2, fileSize);
  put32(data + 10, headerSize);
  put32(data + 14, 40);
  put32(data + 18, width);
  put32(data + 22, static_cast<uint32_t>(-height));
  data[26] = 1;   // biPlanes
  data[28] = 24;  // biBitCount
  put32(data + 34, pixelBytes);
}
}  // namespace screen_bmp
