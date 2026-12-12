#pragma once
#include <algorithm>
#include <cstddef>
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
// 部屋の雑音の大きさ（塊の RMS）を追う。下がるときは速く、上がるときはゆっくり（32 ms の塊で約8秒）。
inline float nextNoiseFloor(float floor, uint32_t level) {
  const float rate = float(level) < floor ? 0.125f : 1.0f / 256;
  return floor + (float(level) - floor) * rate;
}
// 話し始めとみなす大きさ。静かな部屋では設定の閾値の1/3まで下げるが、雑音の5倍は下回らない。
// 50 cm〜1 m 先の声は塊の RMS が数百〜2600 ほどで、固定の550では多くを取りこぼした。
inline uint32_t speechStart(uint16_t sensitivity, float noiseFloor) {
  const uint32_t setting = uint32_t(threshold(sensitivity));
  const uint32_t relative = uint32_t(noiseFloor * 5);
  return std::min(setting, std::max(setting / 3, relative));
}
// 話している間は、話し始めの半分か雑音の3倍の大きい方を超えれば声と数える。
// 話し始めの閾値は超えない（雑音が大きい部屋で、話し始めた声を続けて数えられなくなるため）。
inline uint32_t speechContinue(uint32_t start, float noiseFloor) {
  return std::min(start, std::max(start / 2, uint32_t(noiseFloor * 3)));
}
// 話し終わりとみなすまでの無音（既定1秒）は送らず、最後に声と数えた位置から少しだけ残す。
// 語尾の小さな音を落とさない長さにして、音声認識へ送る量と時間を減らす。
constexpr uint32_t kSpeechTailMs = 300;
inline size_t spokenSamples(size_t captured, size_t voicedEnd, uint32_t sampleRate) {
  return std::min<size_t>(captured, voicedEnd + size_t(sampleRate) * kSpeechTailMs / 1000);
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
