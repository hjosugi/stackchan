#pragma once
#include <cstdint>

namespace idle {
enum class Style : uint8_t { Off, Calm, Curious, Friendly };
enum class Action { Rest, Smile, Wonder, LookLeft, LookRight, Hello, Nuzzle };

inline bool due(uint32_t now, uint32_t since, uint32_t interval) { return now - since >= interval; }

inline Action choose(Style style, int hour, bool petted, float curiosity, float energy, unsigned roll) {
  if (petted) return Action::Nuzzle;
  if (hour >= 22 || (hour >= 0 && hour < 6)) return Action::Rest;
  if (hour >= 6 && hour < 10 && roll < 28) return Action::Hello;
  if (style == Style::Calm || energy < .3f) return roll < 60 ? Action::Rest : Action::Smile;
  if (style == Style::Friendly && roll < 70) return Action::Smile;
  if (curiosity > .6f && roll < 40) return Action::Wonder;
  if (roll < 35) return Action::Wonder;
  return roll & 1 ? Action::LookLeft : Action::LookRight;
}
}  // namespace idle
