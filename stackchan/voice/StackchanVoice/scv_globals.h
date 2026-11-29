#pragma once

namespace {

// 録音設定。16kHz mono int16。最長約8秒。
constexpr uint32_t kSampleRate = 16000;
constexpr size_t kMaxSamples = kSampleRate * 8;
constexpr size_t kChunkSamples = 1600;  // 100ms

constexpr float kPriceSttPerMin = 0.006f;  // whisper-1
constexpr bool kTerra = std::string_view(SCV_OPENAI_MODEL) == "gpt-6.1-terra";
constexpr int kResponseTokenLimit = 192;

Preferences prefs;
bool sdReady = false;
String openAiKey = SCV_OPENAI_KEY;

// 公開ビルドも自分のカードで利用できる。秘密は RAM だけに読み込む。
void loadApiKeyFromCard() {
  if (openAiKey.length() || !sdReady || !SD.exists("/openai.key")) return;
  File file = SD.open("/openai.key", FILE_READ);
  if (!file || file.isDirectory() || file.size() > 514) return;
  String value;
  const size_t bytes = file.size();
  for (size_t i = 0; i < bytes; ++i) {
    int ch = file.read();
    if (ch < 0 || ch == 0 || !value.concat(static_cast<char>(ch))) return;
  }
  value.trim();
  if (!value.length() || value.length() > 512) return;
  for (size_t i = 0; i < value.length(); ++i) {
    char ch = value[i];
    if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
          (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-')) return;
  }
  openAiKey = value;
}

}  // namespace
