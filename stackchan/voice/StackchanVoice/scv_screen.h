#pragma once
#include <mutex>
#include "scv_screen_policy.h"
namespace {
std::mutex screenMutex;
scv_screen::Settings screenSettings;
bool screenDirty = false, screenSaveFailed = false;
uint32_t screenRevision = 0;
scv_screen::Settings screenSnapshot() {
  std::lock_guard<std::mutex> guard(screenMutex);
  return screenSettings;
}
void loadScreenSettings() {
  scv_screen::Settings saved;
  if (prefs.getBytesLength("screen_v1") == sizeof(saved) &&
      prefs.getBytes("screen_v1", &saved, sizeof(saved)) == sizeof(saved) &&
      scv_screen::valid(saved.fontSize, saved.width, saved.speed)) {
    std::lock_guard<std::mutex> guard(screenMutex);
    screenSettings = saved;
  }
}
void updateScreenSettings(const scv_screen::Settings& next) {
  std::lock_guard<std::mutex> guard(screenMutex);
  if (!screenSaveFailed && screenSettings.fontSize == next.fontSize && screenSettings.width == next.width && screenSettings.speed == next.speed) return;
  screenSettings = next; screenDirty = true; screenSaveFailed = false; ++screenRevision;
}
void screenSettingsTick() {
  std::lock_guard<std::mutex> guard(screenMutex);
  if (!screenDirty) return;
  screenSaveFailed = prefs.putBytes("screen_v1", &screenSettings, sizeof(screenSettings)) != sizeof(screenSettings);
  screenDirty = false;
}
void screenSettingsJson(JsonObject output) {
  std::lock_guard<std::mutex> guard(screenMutex);
  output["font_size"] = screenSettings.fontSize;
  output["bubble_width"] = screenSettings.width;
  output["scroll_speed"] = screenSettings.speed;
  output["revision"] = screenRevision;
  output["save_state"] = screenSaveFailed ? "error" : screenDirty ? "pending" : "saved";
}
bool screenSaveError() {
  std::lock_guard<std::mutex> guard(screenMutex);
  return screenSaveFailed;
}
}
// The Avatar rendering task only reads a snapshot; it never changes Preferences.
extern "C" void scv_balloon_style(uint16_t* fontSize, uint16_t* width, uint16_t* speed) {
  const auto settings = screenSnapshot();
  *fontSize = settings.fontSize; *width = settings.width; *speed = settings.speed;
}
