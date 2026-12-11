#pragma once
#include <cstdint>

namespace scv_behavior {
struct Settings {
  uint16_t sleepEnabled = 1, sleepAfter = 180, dimPercent = 10;
  uint16_t historyMode = 2;  // 0: this conversation only, 1: saved history, 2: history and memory
  uint16_t voiceMode = 0;    // bits: 1 tap, 2 call. 0 off, 1 tap, 2 call, 3 both
  uint16_t autonomyMode = 0, autonomyInterval = 60;  // off, face, face and small neck motion
  // セッション: 0=呼びかけ必須, 1=呼ばれた後N分間は呼びかけなしで反応, 2=常時音声反応
  uint16_t sessionMode = 1;
  // セッション維持時間（分）。3, 10, 30, 60 のいずれか。0 は無効。
  uint16_t sessionMinutes = 3;
};
inline bool valid(const Settings& s) {
  return s.sleepEnabled <= 1 &&
         (s.sleepAfter == 30 || s.sleepAfter == 60 || s.sleepAfter == 180 || s.sleepAfter == 300 ||
          s.sleepAfter == 600) &&
         (s.dimPercent == 5 || s.dimPercent == 10 || s.dimPercent == 20 || s.dimPercent == 30) &&
         s.historyMode <= 2 && s.voiceMode <= 3 && s.autonomyMode <= 2 &&
         (s.autonomyInterval == 15 || s.autonomyInterval == 30 || s.autonomyInterval == 60 ||
          s.autonomyInterval == 180 || s.autonomyInterval == 300) &&
         s.sessionMode <= 2 &&
         (s.sessionMinutes == 0 || s.sessionMinutes == 3 || s.sessionMinutes == 10 ||
          s.sessionMinutes == 30 || s.sessionMinutes == 60);
}
// Voice input: a tap starts listening, a call ("Hi, Stack Chan") starts listening, or both.
inline bool tapListens(uint16_t voiceMode) { return voiceMode & 1; }
inline bool callListens(uint16_t voiceMode) { return voiceMode & 2; }
// Until 0.6, mode 2 listened for calls and also answered taps. It now means calls only.
inline uint16_t migratedVoiceMode(uint16_t saved) { return saved == 2 ? 3 : saved; }
// セッション中（呼ばれた後 N 分間）かどうか。
inline bool inSession(uint32_t now, uint32_t until) {
  return until && static_cast<int32_t>(until - now) > 0;
}
// セッション維持時間をミリ秒に変換。
inline uint32_t sessionMs(uint16_t minutes) { return uint32_t(minutes) * 60 * 1000; }
inline bool idleExpired(uint32_t now, uint32_t activity, uint32_t seconds) {
  return now - activity >= seconds * 1000;
}
inline bool stopAutonomy(uint32_t now, uint32_t started, bool paused, bool sleeping) {
  return paused || sleeping || now - started >= 2500;
}
inline bool nearHome(float yaw, float pitch) { return yaw >= -12 && yaw <= 12 && pitch >= -3 && pitch <= 10; }
inline int batteryEstimate(int millivolts) {
  if (millivolts < 2500 || millivolts > 4500) return -1;
  const int voltage[] = {3300, 3500, 3600, 3700, 3750, 3800, 3900, 4000, 4100, 4200};
  const int percent[] = {0, 5, 10, 20, 35, 50, 65, 80, 90, 100};
  if (millivolts <= voltage[0]) return 0;
  for (int i = 1; i < 10; ++i)
    if (millivolts <= voltage[i])
      return percent[i - 1] +
             (millivolts - voltage[i - 1]) * (percent[i] - percent[i - 1]) / (voltage[i] - voltage[i - 1]);
  return 100;
}
}  // namespace scv_behavior
