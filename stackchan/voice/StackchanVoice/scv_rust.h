#pragma once
#include <cstring>
#include "scv_budget_policy.h"

// Rust には呼び出し中だけ録音と送信先を貸す。PCM は 16 bit little endian。
extern "C" {
size_t scv_audio_len(size_t samples, bool encoded);
size_t scv_audio_write(const uint8_t* pcm, size_t samples, uint8_t* dst, size_t capacity, bool encoded);
uint64_t scv_audio_energy(const int16_t* pcm, size_t samples);
}

// Xtensa の C ABI を実機上で確認する。マイク・NVS・ネットワークは使わない。
inline bool rustCoreCheck() {
  constexpr int16_t samples[] = {-32768, 32767};
  constexpr char expected[] = "UklGRigAAABXQVZFZm10IBAAAAABAAEAgD4AAAB9AAACABAAZGF0YQQAAAAAgP9/";
  uint8_t encoded[sizeof(expected) - 1];
  if (scv_audio_energy(samples, 2) != 2147418113ULL || scv_audio_len(2, true) != sizeof(encoded) ||
      scv_audio_write(reinterpret_cast<const uint8_t*>(samples), 2, encoded, sizeof(encoded), true) != sizeof(encoded) ||
      memcmp(encoded, expected, sizeof(encoded))) return false;

  using namespace scv_budget;
  const auto p = period(1704067200, 1, 0);
  State state;
  if (p.month != 202401 || p.week != 1 || advance(state, p) != Stop::None) return false;
  auto after = Request{state, true, 0.5}.billed(0.25, 0.08);
  return after.usd == 0.25 && after.weekly == 8 && after.monthly == 8 && !after.held &&
         check(after, {20000, 1.0}, true, 0.5) == Stop::None &&
         check(after, {20000, 1.0}, true, 1.0) == Stop::Dollars;
}
