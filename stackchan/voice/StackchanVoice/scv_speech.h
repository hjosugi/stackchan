#pragma once

namespace {

bool spokenReplies = false;

// HTTPClient が chunked 転送を復号したあとで長さを制限する。
class SpeechBuffer : public Stream {
 public:
  static constexpr size_t capacity = 24'000 * 2 * 24;
  uint8_t* data = static_cast<uint8_t*>(ps_malloc(capacity));
  size_t used = 0;
  ~SpeechBuffer() { free(data); }
  size_t write(const uint8_t* src, size_t count) override {
    if (!data || count > capacity - used) return 0;
    memcpy(data + used, src, count);
    used += count;
    return count;
  }
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
};

bool speakText(const String& text) {
  if (!openAiKey.length() || !text.length() || text.length() > 384) return false;
  SpeechBuffer audio;
  struct tm now;
  if (!audio.data || !getLocalTime(&now, 2000)) return false;
  WiFiClientSecure client;
  client.setCACertBundle(caBundleStart, caBundleEnd - caBundleStart);
  HTTPClient http;
  if (!http.begin(client, "https://api.openai.com/v1/audio/speech")) return false;
  http.setTimeout(20000);
  http.addHeader("Authorization", String("Bearer ") + openAiKey);
  http.addHeader("Content-Type", "application/json");
  JsonDocument req;
  req["model"] = "gpt-4o-mini-tts";
  req["voice"] = "alloy";
  req["response_format"] = "pcm";
  req["input"] = text;
  String body;
  serializeJson(req, body);
  if (http.POST(body) != 200 || http.getSize() > int(audio.capacity) ||
      http.writeToStream(&audio) <= 0 || !audio.used || audio.used % 2) return false;
  http.end();
  M5.Mic.end();
  if (!M5.Speaker.begin()) return false;
  M5.Speaker.setVolume(100);
  bool playing = M5.Speaker.playRaw(reinterpret_cast<int16_t*>(audio.data), audio.used / 2, 24000);
  uint32_t started = millis();
  const int16_t* samples = reinterpret_cast<const int16_t*>(audio.data);
  while (playing && M5.Speaker.isPlaying()) {
    size_t i = (millis() - started) * 24;
    mouthOpen = i < audio.used / 2 ? std::min(1.0f, abs(int(samples[i])) / 4500.0f) : 0;
    displayTick();
    delay(10);
  }
  mouthOpen = 0;
  M5.Speaker.end();
  return playing;
}

// 長文では読み上げる冒頭だけを UTF-8 の文字境界で区切る。字幕は全文を保持する。
void speakReply(const String& answer) {
  if (!spokenReplies) return;
  size_t end = std::min<size_t>(answer.length(), 384);
  while (end && (uint8_t(answer[end]) & 0xc0) == 0x80) --end;
  speakText(answer.substring(0, end));
}

}  // namespace
