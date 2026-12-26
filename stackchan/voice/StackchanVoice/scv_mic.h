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
  uint16_t words[6];
  constexpr struct { const char* key; size_t bytes; } formats[] = {
      {"mic_v3", sizeof(words)}, {"mic_v2", scv_mic::kV2Bytes}, {"mic_v1", 3 * sizeof(uint16_t)}};
  for (const auto& item : formats) {
    if (prefs.getBytesLength(item.key) != item.bytes ||
        prefs.getBytes(item.key, words, item.bytes) != item.bytes) continue;
    const auto stored = scv_mic::restore(words, item.bytes / sizeof(uint16_t));
    if (!scv_mic::valid(stored.gain, stored.sensitivity, stored.silenceMs, stored.waitStartMs, stored.maxRecordMs)) continue;
    micSettings = stored;
    return;
  }
}
void updateMicSettings(const scv_mic::Settings& settings) {
  std::lock_guard<std::mutex> guard(micMutex);
  if (!micSaveFailed && micSettings.gain == settings.gain && micSettings.sensitivity == settings.sensitivity &&
      micSettings.silenceMs == settings.silenceMs && micSettings.waitStartMs == settings.waitStartMs &&
      micSettings.maxRecordMs == settings.maxRecordMs && micSettings.source == settings.source) return;
  micSettings = settings;
  micDirty = true;
  micSaveFailed = false;
  ++micRevision;
}
void micSettingsTick() {
  // Only the Arduino loop writes Preferences, alongside other saved settings.
  std::lock_guard<std::mutex> guard(micMutex);
  if (!micDirty) return;
  micSaveFailed = prefs.putBytes("mic_v3", &micSettings, sizeof(micSettings)) != sizeof(micSettings);
  micDirty = false;
}
bool micSaveError() {
  std::lock_guard<std::mutex> guard(micMutex);
  return micSaveFailed;
}
void micSettingsJson(JsonObject output) {
  std::lock_guard<std::mutex> guard(micMutex);
  output["gain"] = micSettings.gain;
  output["source"] = scv_mic::sourceName(micSettings.source);
  output["sensitivity"] = micSettings.sensitivity;
  output["silence_ms"] = micSettings.silenceMs;
  output["wait_start_ms"] = micSettings.waitStartMs;
  output["max_record_ms"] = micSettings.maxRecordMs;
  output["revision"] = micRevision;
  output["save_state"] = micSaveFailed ? "error" : micDirty ? "pending" : "saved";
}
}  // namespace
