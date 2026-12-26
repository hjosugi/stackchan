#pragma once
#include <array>
#include "scv_usage_policy.h"

namespace scv_listening {
// 1回のマイク入力につき最後の結果だけ。保存済みの順序は変えない。
enum class Outcome : uint8_t { Noise, Short, Empty, Error, NoName, Replied, ReplyError, Count };
constexpr const char* Keys[] = {"noise", "short", "empty", "stt_error", "no_name", "replied", "reply_error"};
using Counts = std::array<uint32_t, static_cast<unsigned>(Outcome::Count)>;
static_assert(sizeof(Keys) / sizeof(Keys[0]) == Counts{}.size());
struct Day {
  uint32_t day = 0;
  Counts counts{};
};
static_assert(sizeof(Day) == 32);
struct Summary {
  Counts counts{};
  uint32_t first = 0, days = 0;
};

// 従来の使用量とは別のキーに保存する。記録を始める前の日と、判定0件の日を区別する。
class Ledger {
  static constexpr uint32_t Slots = scv_usage::RetainedDays;
  static_assert(Slots <= 32);
  Day days[Slots]{};
  uint32_t dirty = 0, active = 0, lastSave = 0;
  bool urgent = false, failed = false;

  Day& open(uint32_t day) {
    const uint32_t index = day % Slots;
    auto& slot = days[index];
    if (slot.day != day) {
      slot = Day{day, {}};
      dirty |= 1u << index;
    }
    return slot;
  }

 public:
  static constexpr uint32_t SaveIntervalMs = 5 * 60 * 1000;
  void restore(uint32_t index, const Day& saved) {
    if (saved.day && saved.day % Slots == index) days[index] = saved;
  }
  bool saveError() const { return failed; }
  void record(uint32_t day, Outcome outcome) {
    if (!day || outcome == Outcome::Count) return;  // 時刻同期前に日付を推測しない
    ++open(day).counts[static_cast<unsigned>(outcome)];
    dirty |= 1u << (day % Slots);
    if (outcome != Outcome::Noise && outcome != Outcome::Short) urgent = true;
  }
  // 雑音ごとにフラッシュを書かない。日付の切り替わりと音声認識後には早めに確定する。
  template <typename Save>
  void tick(uint32_t today, uint32_t now, Save save) {
    if (!today) return;
    const bool changed = active != today;
    if (changed) {
      active = today;
      open(today);
    }
    if (!dirty || (!changed && (!urgent || failed) && now - lastSave < SaveIntervalMs)) return;
    lastSave = now;
    urgent = false;
    for (uint32_t i = 0; i < Slots; ++i) {
      const uint32_t bit = 1u << i;
      if ((dirty & bit) && save(i, days[i])) dirty &= ~bit;
    }
    failed = dirty != 0;
  }
  Summary between(uint32_t first, uint32_t last, uint32_t today) const {
    Summary result;
    for (const auto& slot : days) {
      if (!slot.day || slot.day < first || slot.day > last || slot.day > today || today - slot.day >= Slots)
        continue;
      if (!result.first || slot.day < result.first) result.first = slot.day;
      ++result.days;
      for (unsigned i = 0; i < slot.counts.size(); ++i) result.counts[i] += slot.counts[i];
    }
    return result;
  }
};
}  // namespace scv_listening
