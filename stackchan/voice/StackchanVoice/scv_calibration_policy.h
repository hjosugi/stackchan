#pragma once
#include "scv_wake_policy.h"
#include "scv_voice_policy.h"

namespace scv_calibration {
// 読みはひらがなと英小文字に統一済み。名前だけ、挨拶だけ、前後に別の語がある場合は勧めない。
inline bool matches(const char* text, const char* name) {
  size_t prefix = scv_voice::wakePrefixBytes(text, name);
  if (!prefix && !strcmp(name, "すたっくちゃん")) prefix = scv_voice::wakePrefixBytes(text, "stack chan");
  if (!prefix) return false;
  text += prefix;
  while (*text == ',' || scv_voice::separatorBytes(text))
    text += *text == ',' ? 1 : scv_voice::separatorBytes(text);
  return !strcmp(text, "おはよう");
}

// 話し始める閾値が部屋の音量の1.5倍以下なら、周囲の音だけで反応するおそれがある。
inline bool aboveRoom(unsigned sensitivity, uint32_t room) {
  return scv_mic::speechStart(sensitivity, room) * 2 > room * 3;
}

struct Segment {
  size_t offset = 0, length = 0;
  int voiced = 0;
};
struct Comparison {
  Segment chosen;
  unsigned sensitivity = 0, detected = 0;
};

// 同じ録音で通常の呼びかけ判定を5回試す。雑音でも開始しそうな感度は候補から外す。
inline Comparison compare(const int16_t* pcm, size_t count, uint32_t ambient, scv_mic::Settings settings) {
  using namespace scv_wake;
  Segment candidates[5]{};
  int best = 0;
  Comparison result;
  for (unsigned i = 0; i < 5; ++i) {
    settings.sensitivity = i + 1;
    if (!aboveRoom(i + 1, ambient)) continue;
    float noise = ambient;
    Speech speech;
    auto& candidate = candidates[i];
    const size_t frames = count / kSamples;
    for (size_t frame = 0; frame < frames; ++frame) {
      auto event = speech.note(pcm + frame * kSamples, nullptr, nullptr, count, settings, noise);
      // 録音の末尾では無音待ちの途中でも、十分な長さの発話なら実際に録れた範囲だけを使う。
      if (event == Event::Ready || (frame + 1 == frames && speech.voiced >= kMinChunks)) {
        if (speech.voiced > candidate.voiced)
          candidate = {(frame + 1) * kSamples - speech.captured, speech.spoken(), speech.voiced};
      }
      if (event == Event::Discarded || event == Event::Ready) speech = {};
    }
    if (candidate.voiced) result.detected |= 1u << i;
    best = std::max(best, candidate.voiced);
  }
  // 最大の有声時間の85%以上が取れた中で最も低い感度を選ぶ。文字起こしはこの区間だけ。
  for (unsigned i = 0; best && i < 5; ++i) {
    if (100 * candidates[i].voiced < 85 * best) continue;
    result.chosen = candidates[i];
    result.sensitivity = i + 1;
    break;
  }
  return result;
}
}  // namespace scv_calibration
