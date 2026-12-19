#pragma once
#include <cstring>
#include "scv_timer_policy.h"

namespace scv_lights {
// K151の左右に同じ数を点灯。低輝度のRGB565で、色だけでなく灯数でも区別する。
struct Pattern {
  uint16_t color;
  unsigned count;
  bool operator==(const Pattern& other) const { return color == other.color && count == other.count; }
};

inline Pattern choose(scv_timer::State timer, unsigned remaining, bool voiceLights, const char* stage) {
  using scv_timer::State;
  if (timer == State::Done) return {0x2104, 6};
  if (voiceLights) {
    if (!strcmp(stage, "record") || !strcmp(stage, "mic_record")) return {0x0180, 2};
    if (!strcmp(stage, "transcribe") || !strcmp(stage, "mic_transcribe")) return {0x0087, 4};
    if (!strcmp(stage, "reply")) return {0x2006, 6};
  }
  if (timer == State::Paused) return {0x20a0, remaining};
  if (timer == State::Running) return {0x0103, remaining};
  return {0, 0};
}
}  // namespace scv_lights
