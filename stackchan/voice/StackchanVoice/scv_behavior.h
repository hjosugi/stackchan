#pragma once
#include <atomic>
#include <mutex>
#include "scv_behavior_policy.h"

namespace {
std::mutex behaviorMutex;
scv_behavior::Settings behaviorSettings;
bool behaviorDirty = false, behaviorSaveFailed = false;
uint32_t behaviorRevision = 0;
std::atomic<uint32_t> humanActivity{0};
std::atomic<bool> asleep{false}, sleepRequested{false}, autonomyPaused{true};
uint8_t awakeBrightness = 128;
bool voicePreview = false;  // loop だけで更新。呼び名の確認中だけ画面を戻し、無関係な声でスリープの時刻を延ばさない。
// loop の生存確認。音声処理などで loop が止まったときに、管理画面からどこで止まったか分かるようにする。
std::atomic<uint32_t> loopBeat{0};
std::atomic<const char*> loopStage{"setup"};
scv_behavior::Settings behaviorSnapshot() {
  std::lock_guard<std::mutex> guard(behaviorMutex);
  return behaviorSettings;
}
void noteActivity() {
  humanActivity = millis();
  sleepRequested = false;
  autonomyPaused = true;
}
// 眠れる状態にする。画面は次の behaviorTick で暗くなる。眠っている間は自律動作も止まる。
void requestSleep() {
  autonomyPaused = true;
  sleepRequested = true;
}
// 項目を足すたびに保存の名前を変える。古い保存は次のように読み、足した項目は既定値で補う。
// 0.7.5 の behavior_v2: 18バイト。センサーの動作は既定値（0.7.6 から）。
// 0.7.3 までの behavior_v1: 14バイト。前の7項目として読む。
// 0.7.4 の behavior_v1: 18バイト。同じ並びで読み、呼ばれた後の時間を選べる分に合わせる。
constexpr const char* kBehaviorKey = "behavior_v4";
// 導入していない機能を使う動作は、近い動作に置き換える。
uint16_t installedSensorAction(uint16_t action) {
  if (action == scv_sensor::Listen && !scv_features::has(scv_features::Microphone)) return scv_sensor::Wake;
  if (action == scv_sensor::Speak && !scv_features::has(scv_features::AiChat)) return scv_sensor::Happy;
  return action;
}
void loadBehavior() {
  scv_behavior::Settings value;
  bool save = false;
  if (prefs.getBytesLength(kBehaviorKey) == sizeof(value)) {
    prefs.getBytes(kBehaviorKey, &value, sizeof(value));
  } else if (prefs.getBytesLength("behavior_v3") == scv_behavior::kSettingsV3Bytes) {
    prefs.getBytes("behavior_v3", &value, scv_behavior::kSettingsV3Bytes);
    save = true;
  } else if (prefs.getBytesLength("behavior_v2") == scv_behavior::kSettingsV2Bytes) {
    prefs.getBytes("behavior_v2", &value, scv_behavior::kSettingsV2Bytes);
    save = true;
  } else if (prefs.getBytesLength("behavior_v1") == scv_behavior::kSettingsV1Bytes) {
    prefs.getBytes("behavior_v1", &value, scv_behavior::kSettingsV1Bytes);
    save = true;
  } else if (prefs.getBytesLength("behavior_v1") == scv_behavior::kSettings074Bytes) {
    prefs.getBytes("behavior_v1", &value, scv_behavior::kSettings074Bytes);
    value = scv_behavior::migrated074(value);
    save = true;
  }
  if (!scv_behavior::valid(value)) value = {};
  if (!prefs.getBool("voice_bits", false)) {
    // One-time: the old call mode also answered taps, so keep both.
    value.voiceMode = scv_behavior::migratedVoiceMode(value.voiceMode);
    prefs.putBool("voice_bits", true);
    save = true;
  }
  if (save) prefs.putBytes(kBehaviorKey, &value, sizeof(value));
  if (!scv_features::has(scv_features::Microphone)) value.voiceMode = 0;
  if (!scv_features::has(scv_features::LiveVoice)) value.voiceMode &= 1;
  if (!scv_features::has(scv_features::Autonomy)) value.autonomyMode = 0;
  if (!scv_features::has(scv_features::Motion) && value.autonomyMode == 2) value.autonomyMode = 1;
  if (!scv_features::has(scv_features::Memory) && value.historyMode == 2)
    value.historyMode = scv_features::has(scv_features::History) ? 1 : 0;
  if (!scv_features::has(scv_features::History) && value.historyMode == 1) value.historyMode = 0;
  for (uint16_t& action : value.sensorActions) action = installedSensorAction(action);
  behaviorSettings = value;
  awakeBrightness = M5.Display.getBrightness();
  noteActivity();
  // A saved autonomous mode never starts movement on reboot without an explicit resume.
  autonomyPaused = true;
}
bool updateBehavior(const scv_behavior::Settings& value) {
  for (uint16_t action : value.sensorActions)
    if (action != installedSensorAction(action)) return false;
  if (!scv_behavior::valid(value) || (value.voiceMode && !scv_features::has(scv_features::Microphone)) ||
      (scv_behavior::callListens(value.voiceMode) && !scv_features::has(scv_features::LiveVoice)) ||
      (value.autonomyMode && !scv_features::has(scv_features::Autonomy)) ||
      (value.autonomyMode == 2 && !scv_features::has(scv_features::Motion)))
    return false;
  std::lock_guard<std::mutex> guard(behaviorMutex);
  behaviorSettings = value;
  behaviorDirty = true;
  behaviorSaveFailed = false;
  ++behaviorRevision;
  noteActivity();
  return true;
}
void behaviorJson(JsonObject out) {
  std::lock_guard<std::mutex> guard(behaviorMutex);
  const auto& s = behaviorSettings;
  out["sleep_enabled"] = bool(s.sleepEnabled);
  out["sleep_after_s"] = s.sleepAfter;
  out["dim_percent"] = s.dimPercent;
  out["history_mode"] = s.historyMode;
  out["voice_mode"] = s.voiceMode;
  out["autonomy_mode"] = s.autonomyMode;
  out["autonomy_interval_s"] = s.autonomyInterval;
  out["follow_mode"] = s.followMode;
  out["follow_minutes"] = s.followMinutes;
  out["wake_only"] = s.wakeOnly;
  out["voice_lights"] = s.voiceLights;
  JsonArray actions = out["sensor_actions"].to<JsonArray>();
  for (uint16_t action : s.sensorActions) actions.add(action);
  out["autonomy_paused"] = autonomyPaused.load();
  out["asleep"] = asleep.load();
  out["revision"] = behaviorRevision;
  out["save_state"] = behaviorSaveFailed ? "error" : behaviorDirty ? "pending" : "saved";
  out["brightness"] = M5.Display.getBrightness();
}
void updateSleepDisplay(bool menuOpen) {
  const auto s = behaviorSnapshot();
  bool shouldSleep =
      !menuOpen && (sleepRequested ||
                    (!voicePreview && s.sleepEnabled && scv_behavior::idleExpired(millis(), humanActivity, s.sleepAfter)));
  if (shouldSleep == asleep) return;
  asleep = shouldSleep;
  if (shouldSleep) {
    autonomyPaused = true;
    avatar.setExpression(Expression::Sleepy);
    avatar.setIsAutoBlink(false);
    avatar.setEyeOpenRatio(.15f);
    avatarFrameGate.betweenFrames([&] {
      avatar.setSpeechText("");
      speechExpires = 0;
    });
    M5.Display.setBrightness(s.dimPercent * 255 / 100);
  } else {
    avatar.setIsAutoBlink(true);
    avatar.setEyeOpenRatio(1);
    avatar.setExpression(Expression::Neutral);
    M5.Display.setBrightness(awakeBrightness);
    poseReset();
  }
}
void behaviorTick(bool menuOpen) {
  {
    std::lock_guard<std::mutex> guard(behaviorMutex);
    if (behaviorDirty) {
      behaviorSaveFailed = prefs.putBytes(kBehaviorKey, &behaviorSettings, sizeof(behaviorSettings)) !=
                           sizeof(behaviorSettings);
      behaviorDirty = false;
    }
  }
  updateSleepDisplay(menuOpen);
}
}  // namespace
