#pragma once
#include <cstdint>

namespace scv_mic {
struct Settings {
  uint16_t gain = 100;
  uint16_t sensitivity = 3;
  uint16_t silenceMs = 1000;
  uint16_t waitStartMs = 4000;
  uint16_t maxRecordMs = 8000;
};
inline bool valid(int gain, int sensitivity, int silenceMs, int waitStartMs = 4000, int maxRecordMs = 8000) {
  return gain >= 50 && gain <= 300 && gain % 25 == 0 && sensitivity >= 1 && sensitivity <= 5 &&
         silenceMs >= 500 && silenceMs <= 5000 && silenceMs % 250 == 0 &&
         waitStartMs >= 1000 && waitStartMs <= 10000 && waitStartMs % 1000 == 0 &&
         maxRecordMs >= 4000 && maxRecordMs <= 20000 && maxRecordMs % 1000 == 0;
}
inline int threshold(uint16_t sensitivity) {
  constexpr int levels[] = {1100, 800, 550, 350, 200};
  return levels[sensitivity >= 1 && sensitivity <= 5 ? sensitivity - 1 : 2];
}
inline int16_t amplify(int16_t sample, uint16_t gain) {
  const int32_t value = static_cast<int32_t>(sample) * gain / 100;
  return static_cast<int16_t>(value > 32767 ? 32767 : value < -32768 ? -32768 : value);
}
// The header has its own action. Gaps and margins must not change settings.
inline int menuRow(int x, int y) {
  if (x < 8 || x >= 312 || y < 30 || y >= 230 || (y - 30) % 40 >= 34) return -1;
  return (y - 30) / 40;
}
}  // namespace scv_mic
