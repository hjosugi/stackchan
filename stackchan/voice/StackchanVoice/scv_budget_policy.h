#pragma once
#include <cstddef>
#include <cstdint>

namespace scv_budget {
// rust/src/{budget,ffi}.rs と共有。時刻は Unix 秒、クレジットは 0.01 単位。
struct Period {
  uint32_t month = 0, cycle = 0, week = 0, nextReset = 0;
};

struct Limits {
  uint32_t planCredits;
  double monthlyUsd;
  constexpr uint32_t weekly() const { return planCredits * 20; }  // 100 × 0.8 ÷ 4
  constexpr uint32_t monthly() const { return weekly() * 4; }
};

// budget_v1 は一度に書き込む。通信中の電源断でも送信前に確保した分を残す。
struct State {
  double usd = 0;
  uint32_t month = 0, cycle = 0, week = 0;
  uint32_t weekly = 0, monthly = 0, held = 0;
};
static_assert(sizeof(State) == 32 && offsetof(State, month) == 8 && offsetof(State, held) == 28);
static_assert(sizeof(Period) == 16 && offsetof(Period, nextReset) == 12);
enum class Stop : uint8_t { None, Clock, Storage, Dollars, Week, Month, Core };

extern "C" {
void scv_budget_period(Period*, int64_t, uint32_t, uint32_t);
bool scv_budget_valid(const State*);
Stop scv_budget_advance(State*, const Period*);
uint32_t scv_budget_hold();
Stop scv_budget_check(const State*, uint32_t, double, bool, double);
void scv_budget_bill(State*, bool, double, double, double);
}

inline Period period(int64_t now, uint32_t day, uint32_t minute) {
  Period result;
  scv_budget_period(&result, now, day, minute);
  return result;
}
inline bool valid(const State& s) { return scv_budget_valid(&s); }
inline Stop advance(State& s, const Period& p) { return scv_budget_advance(&s, &p); }
inline Stop check(const State& s, Limits limits, bool abacus, double usdHold) {
  return scv_budget_check(&s, limits.weekly(), limits.monthlyUsd, abacus, usdHold);
}

// 通信前と精算時のどちらも同じスナップショットから計算する。
struct Request {
  State before;
  bool abacus = false;
  double usdHold = 0;

  State billed(double usd, double credits) const {
    State s = before;
    scv_budget_bill(&s, abacus, usdHold, usd, credits);
    return s;
  }
};
}  // namespace scv_budget
