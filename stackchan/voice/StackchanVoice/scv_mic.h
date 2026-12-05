#pragma once
#include <mutex>
#include "scv_mic_policy.h"

namespace {
std::mutex micMutex;
scv_mic::Settings micSettings;
bool micDirty = false, micSaveFailed = false;
uint32_t micRevision = 0;

scv_mic::Settings micSnapshot() {
  std::lock_guard<std::mutex> guard(micMutex);
  return micSettings;
}
void loadMicSettings() {
  scv_mic::Settings stored;
  if (prefs.getBytesLength("mic_v2") == sizeof(stored)) prefs.getBytes("mic_v2", &stored, sizeof(stored));
  else if (prefs.getBytesLength("mic_v1") == sizeof(uint16_t) * 3) {
    uint16_t old[3];
    if (prefs.getBytes("mic_v1", old, sizeof(old)) == sizeof(old))
      stored = {old[0], old[1], old[2], 4000, 8000};
  }
  if (scv_mic::valid(stored.gain, stored.sensitivity, stored.silenceMs, stored.waitStartMs, stored.maxRecordMs)) micSettings = stored;
}
void updateMicSettings(const scv_mic::Settings& settings) {
  std::lock_guard<std::mutex> guard(micMutex);
  if (!micSaveFailed && micSettings.gain == settings.gain && micSettings.sensitivity == settings.sensitivity &&
      micSettings.silenceMs == settings.silenceMs && micSettings.waitStartMs == settings.waitStartMs &&
      micSettings.maxRecordMs == settings.maxRecordMs) return;
  micSettings = settings;
  micDirty = true;
  micSaveFailed = false;
  ++micRevision;
}
void micSettingsTick() {
  // Only the Arduino loop writes Preferences, alongside other saved settings.
  std::lock_guard<std::mutex> guard(micMutex);
  if (!micDirty) return;
  micSaveFailed = prefs.putBytes("mic_v2", &micSettings, sizeof(micSettings)) != sizeof(micSettings);
  micDirty = false;
}
bool micSaveError() {
  std::lock_guard<std::mutex> guard(micMutex);
  return micSaveFailed;
}
void micSettingsJson(JsonObject output) {
  std::lock_guard<std::mutex> guard(micMutex);
  output["gain"] = micSettings.gain;
  output["sensitivity"] = micSettings.sensitivity;
  output["silence_ms"] = micSettings.silenceMs;
  output["wait_start_ms"] = micSettings.waitStartMs;
  output["max_record_ms"] = micSettings.maxRecordMs;
  output["revision"] = micRevision;
  output["save_state"] = micSaveFailed ? "error" : micDirty ? "pending" : "saved";
}
}  // namespace
