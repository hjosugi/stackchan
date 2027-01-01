#pragma once

namespace {

// 録音設定。16kHz mono int16。設定可能な最長20秒分を確保する。
constexpr uint32_t kSampleRate = 16000;
constexpr size_t kMaxSamples = kSampleRate * 20;
constexpr size_t kChunkSamples = 1600;  // 100ms
int16_t* recBuffer = nullptr;            // 録音（PSRAM、kMaxSamples）。呼びかけの聞き取りとタップの録音で使う
size_t lastSentSamples = 0;              // 最後に文字起こしへ送った録音のサンプル数（シリアルの「wake dump」用）

// 音声認識の概算単価（USD/分）。
constexpr float kPriceSttPerMin = 0.006f;

struct Endpoint {
  bool tls;
  const char* host;
  uint16_t port;
  const char* path;
  const char* key;
  const char* model;
};

bool isOpenAiChat(const Endpoint& ep) {
  return ep.tls && strcmp(ep.host, "api.openai.com") == 0;
}

// OpenCode Go serves chat and the audio-capable models on one key. Its
// requests need the client's own user agent and a per-conversation session.
bool isOpenCodeGo(const Endpoint& ep) {
  return ep.tls && strcmp(ep.host, "opencode.ai") == 0 &&
         strncmp(ep.path, "/inference/go/", strlen("/inference/go/")) == 0;
}

bool isAbacus(const Endpoint& ep) {
  return ep.tls && strcmp(ep.host, "routellm.abacus.ai") == 0 && strcmp(ep.path, "/v1/chat/completions") == 0;
}

bool isDeepgramStt(const Endpoint& ep) {
  return ep.tls && strcmp(ep.host, "api.deepgram.com") == 0 && strncmp(ep.path, "/v1/listen?", 11) == 0;
}

#ifndef SCV_CLOUD_STT_TLS
#define SCV_CLOUD_STT_TLS true
#endif
const Endpoint kCloudLlm = {true, SCV_CLOUD_LLM_HOST, SCV_CLOUD_LLM_PORT, SCV_CLOUD_LLM_PATH,
                            SCV_CLOUD_LLM_KEY, SCV_CLOUD_LLM_MODEL};
const Endpoint kCloudStt = {SCV_CLOUD_STT_TLS, SCV_CLOUD_STT_HOST, SCV_CLOUD_STT_PORT, SCV_CLOUD_STT_PATH,
                            SCV_CLOUD_STT_KEY, SCV_CLOUD_STT_MODEL};
const Endpoint kLocalLlm = {false, SCV_LOCAL_HOST, SCV_LOCAL_LLM_PORT, SCV_LOCAL_LLM_PATH,
                            SCV_LOCAL_LLM_KEY, SCV_LOCAL_LLM_MODEL};
const Endpoint kLocalStt = {false, SCV_LOCAL_HOST, SCV_LOCAL_STT_PORT, SCV_LOCAL_STT_PATH,
                            SCV_LOCAL_STT_KEY, SCV_LOCAL_STT_MODEL};

Preferences prefs;
Avatar avatar;
String speechBacking;  // Balloonはポインタ参照のため実体を保持する
bool sdReady = false;
bool backendLocal = false;  // 選択中のバックエンド（true=local, false=cloud）

}  // namespace
