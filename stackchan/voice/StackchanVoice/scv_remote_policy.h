#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace scv_remote {
constexpr float kYawMin = -60, kYawMax = 60;
constexpr float kPitchMin = 0, kPitchMax = 75, kPitchHome = 0;
constexpr uint32_t kDeadmanMs = 900;
constexpr float kTargetTolerance =
    3.0f; // K151 servo deadband: measured rest error up to 2.5 degrees.
// Retry one incomplete UART exchange. Never publish a partial/stale pair, and
// never let retries bypass the caller's motor power-off on persistent failure.
template <class Read> bool readPositionPair(Read read, int &yaw, int &pitch) {
  for (int attempt = 0; attempt < 2; ++attempt) {
    const int y = read(1), p = read(2);
    if (y >= 0 && y <= 1000 && p >= 0 && p <= 1000) {
      yaw = y;
      pitch = p;
      return true;
    }
  }
  return false;
}
inline bool validPose(float yaw, float pitch, float speed) {
  return std::isfinite(yaw) && std::isfinite(pitch) && std::isfinite(speed) &&
         yaw >= kYawMin && yaw <= kYawMax && pitch >= kPitchMin &&
         pitch <= kPitchMax && speed >= 5 && speed <= 45;
}
inline bool expired(uint32_t now, uint32_t last) {
  return uint32_t(now - last) > kDeadmanMs;
}
inline float approach(float current, float goal, float step) {
  if (std::fabs(goal - current) <= step)
    return goal;
  return current + (goal > current ? step : -step);
}
inline bool arrived(float commandYaw, float commandPitch, float targetYaw,
                    float targetPitch, float yaw, float pitch) {
  return commandYaw == targetYaw && commandPitch == targetPitch &&
         std::fabs(yaw - targetYaw) <= kTargetTolerance &&
         std::fabs(pitch - targetPitch) <= kTargetTolerance;
}
// Limit encoded JSON bytes without cutting a UTF-8 sequence. Control characters
// may expand to six bytes, so the decoded string length is not a GATT limit.
inline size_t jsonPrefix(const char *text, size_t length, size_t budget) {
  size_t prefix = 0, used = 0;
  while (prefix < length) {
    const auto c = static_cast<uint8_t>(text[prefix]);
    const size_t cost = c < 0x20 ? 6 : (c == '"' || c == '\\' ? 2 : 1);
    if (used + cost > budget)
      break;
    used += cost;
    ++prefix;
  }
  if (prefix < length)
    while (prefix && (static_cast<uint8_t>(text[prefix]) & 0xC0) == 0x80)
      --prefix;
  return prefix;
}
} // namespace scv_remote
