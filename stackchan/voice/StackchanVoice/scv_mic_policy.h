#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace scv_mic {
enum class Source : uint16_t { Internal, PdmB };
inline const char* sourceName(Source source) { return source == Source::PdmB ? "pdm_b" : "internal"; }
inline bool parseSource(const char* name, Source& source) {
  if (!name) return false;
  if (!strcmp(name, "pdm_b")) source = Source::PdmB;
  else if (!strcmp(name, "internal")) source = Source::Internal;
  else return false;
  return true;
}

struct Settings {
  uint16_t gain = 100;
  uint16_t sensitivity = 3;
  uint16_t silenceMs = 1000;
  uint16_t waitStartMs = 4000;
  uint16_t maxRecordMs = 8000;
  Source source = Source::Internal;
};
constexpr size_t kV2Bytes = 5 * sizeof(uint16_t);
static_assert(offsetof(Settings, source) == kV2Bytes && sizeof(Settings) == 12);
// 旧版の感度・音量・録音時間をそのまま移す。未設定の入力は内蔵マイク。
inline Settings restore(const uint16_t* words, size_t count) {
  if (count != 3 && count != 5 && count != 6) return {};
  Settings value{words[0], words[1], words[2]};
  if (count >= 5) {
    value.waitStartMs = words[3];
    value.maxRecordMs = words[4];
  }
  if (count == 6 && words[5] == static_cast<uint16_t>(Source::PdmB)) value.source = Source::PdmB;
  return value;
}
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
// 周囲の音に合わせる。高感度でも標準と同じ雑音の5倍にすると、静かな部屋で感度を上げても差が出ない。
// 大きな雑音が続くときは、設定値だけで録音が繰り返されないよう周囲の1.5倍を下限にする。
constexpr uint32_t kPdmQuietFloor = 24;
inline uint32_t speechStart(uint16_t sensitivity, float noiseFloor, Source source = Source::Internal) {
  const uint32_t setting = uint32_t(threshold(sensitivity));
  const float ratio = sensitivity == 5 ? 2.5f : sensitivity == 4 ? 3.0f : 5.0f;
  const uint32_t relative = uint32_t(noiseFloor * ratio);
  // PORT.B の静かな部屋では周囲が 5〜15、呼びかけ時も最大 73 程度。感度5だけ
  // 下限を下げる。周囲の2.5倍が従来の下限 (66) に達すれば元の判定と同じ。
  const uint32_t minimum = source == Source::PdmB && sensitivity == 5 ? kPdmQuietFloor : setting / 3;
  return std::max(uint32_t(noiseFloor * 1.5f), std::min(setting, std::max(minimum, relative)));
}
// 最初の音節より小さな語尾も数える。周囲の音だけで延長しない。
inline uint32_t speechContinue(uint32_t start, float noiseFloor) {
  return std::min(start, std::max(start / 2, uint32_t(noiseFloor * 1.75f)));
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
