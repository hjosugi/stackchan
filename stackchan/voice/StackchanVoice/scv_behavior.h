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
// 0.7.5 で「呼ばれた後の会話」を足したので、保存の名前を変えた。古い behavior_v1 は次のように読む。
// 0.7.3 まで: 14バイト。前の7項目として読み、足した項目は既定値で補う。
// 0.7.4: 18バイト。同じ並びで読み、呼ばれた後の時間を選べる分に合わせる。
constexpr const char* kBehaviorKey = "behavior_v2";
void loadBehavior() {
  scv_behavior::Settings value;
  bool save = false;
  if (prefs.getBytesLength(kBehaviorKey) == sizeof(value)) {
    prefs.getBytes(kBehaviorKey, &value, sizeof(value));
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
  behaviorSettings = value;
  awakeBrightness = M5.Display.getBrightness();
  noteActivity();
  // A saved autonomous mode never starts movement on reboot without an explicit resume.
  autonomyPaused = true;
}
bool updateBehavior(const scv_behavior::Settings& value) {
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
  out["autonomy_paused"] = autonomyPaused.load();
  out["asleep"] = asleep.load();
  out["revision"] = behaviorRevision;
  out["save_state"] = behaviorSaveFailed ? "error" : behaviorDirty ? "pending" : "saved";
  out["brightness"] = M5.Display.getBrightness();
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
  const auto s = behaviorSnapshot();
  if (!s.voiceMode && M5.Mic.isRunning()) M5.Mic.end();
  bool shouldSleep =
      !menuOpen && (sleepRequested ||
                    (s.sleepEnabled && scv_behavior::idleExpired(millis(), humanActivity, s.sleepAfter)));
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
}  // namespace
