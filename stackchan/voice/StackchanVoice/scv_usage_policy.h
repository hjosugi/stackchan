#pragma once
#include <cstdint>
#include <cstring>

namespace scv_usage {
// 本体の使用量を聞かれたか。text は英字を小文字にしたもの。
// 「いくら」「トークン」「残高」だけでは決めない（「このりんごはいくら？」「いくらが好き」は会話へ回す）。
inline bool usageQuestion(const char* text) {
  if (strstr(text, "usage") || strstr(text, "使用量") || strstr(text, "利用量")) return true;
  const bool amount = strstr(text, "いくら") || strstr(text, "トークン") || strstr(text, "残高") ||
                      strstr(text, "料金") || strstr(text, "費用");
  const bool spent = strstr(text, "使") || strstr(text, "つか") || strstr(text, "かか") || strstr(text, "api") ||
                     strstr(text, "opencode") || strstr(text, "クレジット");
  return amount && spent;
}
struct TokenRates {
  double input, cachedInput, output;  // USD per million tokens
  double cost(uint32_t in, uint32_t cached, uint32_t out) const {
    if (cached > in) cached = in;
    return ((in - cached) * input + cached * cachedInput + out * output) / 1e6;
  }
};
constexpr TokenRates DeepSeekRates{0.27, 0.27, 1.10};
constexpr TokenRates TerraRates{1.0, 0.05, 5.0};
constexpr TokenRates Gpt4oMiniRates{0.15, 0.075, 0.60};
// RouteLLM /v1/models, 2027-01-01. Estimates only, not the subscription credit balance.
constexpr TokenRates AbacusDeepSeekFlashRates{0.30, 0.006, 1.20};
constexpr TokenRates AbacusFlashLiteRates{0.30, 0.03, 2.50};

constexpr uint32_t RetainedDays = 32;
inline bool leap(unsigned y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
inline unsigned monthDays(unsigned y, unsigned m) {
  const unsigned days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return m >= 1 && m <= 12 ? days[m - 1] + (m == 2 && leap(y)) : 0;
}
inline uint32_t toDay(uint32_t date) {
  unsigned y = date / 10000, m = date / 100 % 100, d = date % 100;
  if (y < 2020 || y > 2099 || m < 1 || m > 12 || d < 1 || d > monthDays(y, m)) return 0;
  uint32_t result = 0;
  for (unsigned year = 1970; year < y; ++year) result += leap(year) ? 366 : 365;
  for (unsigned month = 1; month < m; ++month) result += monthDays(y, month);
  return result + d - 1;
}
inline uint32_t fromDay(uint32_t day) {
  if (!day) return 0;
  unsigned y = 1970, m = 1;
  while (day >= (leap(y) ? 366u : 365u)) {
    day -= leap(y) ? 366 : 365;
    ++y;
  }
  while (day >= monthDays(y, m)) {
    day -= monthDays(y, m);
    ++m;
  }
  return y * 10000 + m * 100 + day + 1;
}
struct Totals {
  uint64_t input = 0, cached = 0, output = 0, sttMs = 0;
  uint32_t calls = 0;
};
struct Day {
  Totals total;
  uint32_t day = 0;
};
inline void add(Totals& target, const Totals& source) {
  target.input += source.input;
  target.cached += source.cached;
  target.output += source.output;
  target.sttMs += source.sttMs;
  target.calls += source.calls;
}
class Ledger {
 public:
  Day days[RetainedDays];
  Day& record(uint32_t day, const Totals& value) {
    auto& slot = days[day % RetainedDays];
    if (slot.day != day) slot = {Totals{}, day};
    add(slot.total, value);
    return slot;
  }
  Totals between(uint32_t first, uint32_t last) const {
    Totals result;
    for (const auto& slot : days)
      if (slot.day && slot.day >= first && slot.day <= last) add(result, slot.total);
    return result;
  }
};
}  // namespace scv_usage
