#pragma once
#include <cstddef>
#include <cstdint>
#include "scv_sensor_policy.h"

namespace scv_behavior {
struct Settings {
  uint16_t sleepEnabled = 1, sleepAfter = 180, dimPercent = 10;
  uint16_t historyMode = 2;  // 0: this conversation only, 1: saved history, 2: history and memory
  uint16_t voiceMode = 0;    // bits: 1 tap, 2 call. 0 off, 1 tap, 2 call, 3 both
  uint16_t autonomyMode = 0, autonomyInterval = 60;  // off, face, face and small neck motion
  // 呼ばれた後の会話（0.7.5 から）。0: 毎回名前で呼ぶ, 1: 応答継続, 2: 絶対応答継続
  // 応答継続は、返事の後 followMinutes 分以内なら名前なしで答える。呼ばれてから kFollowLimitMs で名前が要る状態へ戻る。
  // 絶対応答継続は、呼ばれた後は時間で戻らない（音声入力の呼びかけをOFFにするか、再起動すると戻る）。
  uint16_t followMode = 1;
  uint16_t followMinutes = 3;  // 1, 3, 5, 10
  // センサーで起きたことへの動作（0.7.6 から）。scv_sensor::Event の順に scv_sensor::Action を持つ。
  // 頭をタッチすると起きて聞く。なでる・長くさわるとよろこぶ。ゆらすとおどろく。手をかざすと起きる。
  uint16_t sensorActions[scv_sensor::kEventCount] = {scv_sensor::Listen,   scv_sensor::Happy, scv_sensor::Happy,
                                                     scv_sensor::Surprise, scv_sensor::Wake,  scv_sensor::None,
                                                     scv_sensor::None};
  uint16_t wakeOnly = 0;     // 1: 本体の合図かタッチの後の1回だけ。待機中の音は文字起こししない。
  uint16_t voiceLights = 1;  // 録音・音声認識・返答の準備を左右のランプにも表示
};
// 0.7.3 までの保存形式（behavior_v1）は followMode より前の7項目（14バイト）。読み込むと後ろの項目は既定値になる。
constexpr size_t kSettingsV1Bytes = 7 * sizeof(uint16_t);
static_assert(offsetof(Settings, followMode) == kSettingsV1Bytes, "0.7.3 の保存形式の後ろに足すこと");
// 0.7.4 は同じ behavior_v1 に、同じ位置で sessionMode（0〜2）と sessionMinutes（0, 3, 10, 30, 60）を足した18バイトを保存した。
// 0.7.5 の behavior_v2 も同じ18バイト。読み込むとセンサーの動作は既定値になる。
constexpr size_t kSettings074Bytes = 9 * sizeof(uint16_t);
constexpr size_t kSettingsV2Bytes = kSettings074Bytes;
static_assert(offsetof(Settings, sensorActions) == kSettingsV2Bytes, "0.7.5 の保存形式の後ろに足すこと");
constexpr size_t kSettingsV3Bytes = kSettingsV2Bytes + scv_sensor::kEventCount * sizeof(uint16_t);
static_assert(offsetof(Settings, wakeOnly) == kSettingsV3Bytes, "0.7.11 までのセンサー設定を保持");
static_assert(sizeof(Settings) == kSettingsV3Bytes + 2 * sizeof(uint16_t), "詰め物なし");
inline bool validFollowMinutes(uint16_t minutes) {
  return minutes == 1 || minutes == 3 || minutes == 5 || minutes == 10;
}
// 0.7.4 の呼ばれた後の時間を、選べる分（1, 3, 5, 10）に合わせる。並びと 0〜2 の意味は同じ。
inline Settings migrated074(Settings s) {
  if (!validFollowMinutes(s.followMinutes)) s.followMinutes = s.followMinutes > 10 ? 10 : 3;
  return s;
}
inline bool validSensorActions(const Settings& s) {
  for (uint16_t action : s.sensorActions)
    if (action >= scv_sensor::kActionCount) return false;
  return true;
}
inline bool valid(const Settings& s) {
  return s.sleepEnabled <= 1 &&
         (s.sleepAfter == 30 || s.sleepAfter == 60 || s.sleepAfter == 180 || s.sleepAfter == 300 ||
          s.sleepAfter == 600) &&
         (s.dimPercent == 5 || s.dimPercent == 10 || s.dimPercent == 20 || s.dimPercent == 30) &&
         s.historyMode <= 2 && s.voiceMode <= 3 && s.autonomyMode <= 2 &&
         (s.autonomyInterval == 15 || s.autonomyInterval == 30 || s.autonomyInterval == 60 ||
          s.autonomyInterval == 180 || s.autonomyInterval == 300) &&
         s.followMode <= 2 && validFollowMinutes(s.followMinutes) && validSensorActions(s) &&
         s.wakeOnly <= 1 && s.voiceLights <= 1;
}
// Voice input: a tap starts listening, a call ("Hi, Stack Chan") starts listening, or both.
inline bool tapListens(uint16_t voiceMode) { return voiceMode & 1; }
inline bool callListens(uint16_t voiceMode) { return voiceMode & 2; }
inline bool transcribeAmbient(const Settings& s) {
  return callListens(s.voiceMode) && !s.wakeOnly;
}
inline uint16_t sensorAction(const Settings& s, int event) {
  // 周囲の変化や振動だけでは録音を始めない。元の割り当ては保存しておく。
  const uint16_t action = s.sensorActions[event];
  if (s.wakeOnly && event > scv_sensor::HeadHold && action == scv_sensor::Listen) return scv_sensor::Wake;
  return action;
}
inline const char* hearingMode(bool wakeOnly, bool model) {
  if (wakeOnly) return model ? "trigger" : "no_trigger";
  return model ? "device" : "transcription";
}
// Until 0.6, mode 2 listened for calls and also answered taps. It now means calls only.
inline uint16_t migratedVoiceMode(uint16_t saved) { return saved == 2 ? 3 : saved; }
// 呼ばれた（またはタップで話した）後、名前なしで答える間の記録。
constexpr uint32_t kFollowLimitMs = 60UL * 60 * 1000;  // 応答継続は呼ばれてから最長60分
struct Follow {
  bool active = false;
  uint32_t calledAt = 0, repliedAt = 0;
};
inline Follow followStarted(uint32_t now) { return {true, now, now}; }
// 今聞こえた声に、名前なしで答えるか。millis() が一周しても差で比べる。
inline bool following(const Follow& f, const Settings& s, uint32_t now) {
  if (!f.active || !transcribeAmbient(s)) return false;
  if (s.followMode == 2) return true;
  return s.followMode == 1 && now - f.repliedAt < uint32_t(s.followMinutes) * 60 * 1000 &&
         now - f.calledAt < kFollowLimitMs;
}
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
