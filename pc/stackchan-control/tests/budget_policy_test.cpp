#include <cassert>
#include <cmath>
#include <cstring>
#include "../../../stackchan/voice/StackchanVoice/scv_usage_policy.h"
#include "../../../stackchan/voice/StackchanVoice/scv_budget_policy.h"

using namespace scv_budget;
const uint32_t kHold = scv_budget_hold();
constexpr Limits limits{20000, 10.0};
constexpr int64_t day = 86400;
// 2027-01-01 13:48 JST (= 04:48 UTC)
constexpr int64_t renewal = 1798778880;
static Period at(int64_t now) { return period(now, 1, 13 * 60 + 48); }

static void testPeriods() {
  assert(!at(0).cycle);
  assert(!period(renewal, 0, 0).cycle);
  assert(!period(renewal, 32, 0).cycle);
  assert(!period(renewal, 1, 1440).cycle);
  const Period before = at(renewal - 1);
  assert(before.month == 202701 && before.cycle == 202612 && before.week == 4);
  assert(before.nextReset == renewal);
  for (int week = 1; week <= 4; ++week) {
    const auto w = at(renewal + (week - 1) * 7 * day);
    assert(w.cycle == 202701 && w.week == unsigned(week));
    assert(w.nextReset == renewal + (week == 4 ? 31 : week * 7) * day);
    assert(at(w.nextReset - 1).week == unsigned(week));
  }
  assert(at(renewal + 28 * day).week == 4);
  assert(at(renewal + 31 * day).week == 1 && at(renewal + 31 * day).cycle == 202702);
  // 閏年の2月中は31日指定なら29日まで前の契約期間。
  const auto feb29 = int64_t(scv_usage::toDay(20280229)) * day - 9 * 3600;
  assert(period(feb29 - 1, 31, 0).cycle == 202801);
  assert(period(feb29, 31, 0).cycle == 202802);
  assert(period(feb29, 31, 0).week == 1);
}

static void testAccounting() {
  static_assert(limits.weekly() == 4000 * 100 && limits.monthly() == 16000 * 100);
  static_assert(Limits{14000, 10}.weekly() == 2800 * 100);
  State s;
  State damaged;
  damaged.week = 1;
  assert(advance(damaged, at(renewal)) == Stop::Storage);
  damaged = {};
  damaged.month = 202613;
  assert(advance(damaged, at(renewal)) == Stop::Storage);
  assert(advance(s, at(0)) == Stop::Clock);
  assert(advance(s, at(renewal)) == Stop::None);
  assert(check(s, {0, 10}, true, 0) == Stop::Month);
  assert(check(s, {20000, 0}, false, 0) == Stop::Dollars);
  assert(check(s, limits, true, 0.01) == Stop::None);
  Request audio{s, true, 0.01};
  // NVSに保存した予約は、応答受信前に電源が落ちても引き継ぐ。
  State saved = audio.billed(-1, -1);
  State reboot;
  std::memcpy(&reboot, &saved, sizeof(reboot));
  assert(advance(reboot, at(renewal + 1)) == Stop::None);
  assert(reboot.weekly == kHold && reboot.monthly == kHold && reboot.held == kHold);
  assert(reboot.usd == audio.usdHold);
  s = audio.billed(0.00003, 0.08);
  assert(s.weekly == 8 && s.monthly == 8 && !s.held);
  s = Request{s, true, 0.01}.billed(0.00001, 0.01);
  assert(s.weekly == 9 && s.monthly == 9);
  // 別サービスの会話はドル予算だけで集計。
  s = Request{s, false, 0.01}.billed(0.25, -1);
  assert(s.weekly == 9 && s.monthly == 9 && std::abs(s.usd - 0.25004) < 1e-12);
  s = Request{s, true, 0.01}.billed(0.01, NAN);
  assert(s.weekly == 9 + kHold && s.held == kHold);
  assert(kHold == 4000);
  s.usd = 9.99;
  assert(check(s, limits, true, 0.02) == Stop::Dollars);
  assert(check(s, limits, false, 0.02) == Stop::Dollars);
  s.usd = 10;
  assert(check(s, limits, false, 0) == Stop::Dollars);
  s.usd = NAN;
  assert(advance(s, at(renewal)) == Stop::Storage);
}

static void testEnforcement() {
  State s;
  for (unsigned week = 1; week <= 4; ++week) {
    const auto start = renewal + (week - 1) * 7 * day;
    assert(advance(s, at(start)) == Stop::None);
    assert(s.week == week && !s.weekly && s.monthly == limits.weekly() * (week - 1));
    s.weekly = limits.weekly() - kHold;
    s.monthly += s.weekly;
    assert(check(s, limits, true, 0.01) == Stop::None);
    const Request last{s, true, 0.01};
    const State near = last.billed(0.01, 0.01);
    const Stop blocked = week == 4 ? Stop::Month : Stop::Week;
    assert(check(near, limits, true, 0.01) == blocked);
    // 音声認識で枠に達したら、続く会話は送信しない。
    s = last.billed(0.01, 40);
    assert(check(s, limits, true, 0.01) == blocked);
    assert(check(s, limits, false, 0.01) == Stop::None);
    assert(advance(s, at(start - 1)) == Stop::Clock);
    assert(s.weekly == limits.weekly());
    assert(advance(s, at(start + 7 * day - 1)) == Stop::None);
    assert(check(s, limits, true, 0.01) == blocked);
  }
  assert(advance(s, at(renewal + 30 * day)) == Stop::None);
  assert(check(s, limits, true, 0.01) == Stop::Month);
  // 暦上の月が変わっても契約更新時刻まではクレジットを増やさない。
  assert(advance(s, at(renewal + 31 * day - 1)) == Stop::None);
  assert(!s.usd && check(s, limits, true, 0.01) == Stop::Month);
  assert(advance(s, at(renewal + 31 * day)) == Stop::None);
  assert(!s.monthly && !s.weekly && !s.held);
  assert(check(s, limits, true, 0.01) == Stop::None);
}

int main() {
  testPeriods();
  testAccounting();
  testEnforcement();
}
