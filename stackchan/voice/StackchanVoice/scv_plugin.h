#pragma once
#include <mutex>

namespace {
constexpr const char* kPluginNames[] = {"音声入力",       "カメラ",      "Bluetooth",
                                        "首の操作",       "AI会話",      "記憶",
                                        "回答キャッシュ", "会話履歴",    "プロンプトキャッシュ",
                                        "自律動作",       "呼びかけ音声"};
constexpr uint16_t kAllPlugins = 2047;
uint16_t pluginSelection = scv_features::Mask;
uint8_t pluginIndex = 0;
std::mutex pluginMutex;
uint32_t pluginRequestId = 0;
uint16_t pluginRequestedMask = 0;
uint8_t pluginRequestState = 0;  // idle, queued, accepted, failed
bool validPluginMask(uint16_t mask) {
  if (mask & ~kAllPlugins) return false;
  constexpr uint16_t needChat = (1 << 0) | (1 << 5) | (1 << 6) | (1 << 7) | (1 << 8) | (1 << 10);
  return (!(mask & needChat) || (mask & (1 << 4))) && (!(mask & (1 << 10)) || (mask & 1));
}
void togglePlugin() {
  pluginSelection ^= 1 << pluginIndex;
  if (pluginSelection & (1 << pluginIndex)) {
    if (pluginIndex == 0 || pluginIndex == 5 || pluginIndex == 6 || pluginIndex == 7 || pluginIndex == 8 ||
        pluginIndex == 10)
      pluginSelection |= 1 << 4;
    if (pluginIndex == 10) pluginSelection |= 1;
  } else {
    if (pluginIndex == 4)
      pluginSelection &= ~((1 << 0) | (1 << 5) | (1 << 6) | (1 << 7) | (1 << 8) | (1 << 10));
    if (pluginIndex == 0) pluginSelection &= ~(1 << 10);
  }
}
void queuePluginInstall() {
  std::lock_guard<std::mutex> guard(pluginMutex);
  if (!validPluginMask(pluginSelection) || pluginRequestState == 1 || pluginRequestState == 2) return;
  pluginRequestId = esp_random() | 1;
  pluginRequestedMask = pluginSelection;
  pluginRequestState = 1;
}
void pluginRequestJson(JsonObject out) {
  std::lock_guard<std::mutex> guard(pluginMutex);
  const char* states[] = {"idle", "queued", "accepted", "failed"};
  out["request_id"] = pluginRequestId;
  out["mask"] = pluginRequestedMask;
  out["state"] = states[pluginRequestState];
}
bool acknowledgePlugin(uint32_t request, uint8_t state) {
  std::lock_guard<std::mutex> guard(pluginMutex);
  if (!request || request != pluginRequestId || (state != 2 && state != 3) || !pluginRequestState)
    return false;
  pluginRequestState = state;
  return true;
}
}  // namespace
