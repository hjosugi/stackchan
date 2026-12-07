#pragma once

namespace {

extern const uint8_t scvCaBundleStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t scvCaBundleEnd[] asm("_binary_x509_crt_bundle_end");

// ---- HTTP -------------------------------------------------------------------

String buildUrl(const Endpoint& ep) {
  String url = ep.tls ? "https://" : "http://";
  url += ep.host;
  url += ":";
  url += String(ep.port);
  url += ep.path;
  return url;
}

// One OpenCode Go session per conversation, for routing and prompt caching.
// The Arduino loop owns it; clearConversation() starts a new one.
char openCodeSession[sizeof("ses_") + 24] = {};
const char* openCodeSessionId() {
  if (!openCodeSession[0]) {
    snprintf(openCodeSession, sizeof(openCodeSession), "ses_%08lx%08lx%08lx",
             static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()),
             static_cast<unsigned long>(esp_random()));
  }
  return openCodeSession;
}
void resetOpenCodeSession() { openCodeSession[0] = '\0'; }

struct HttpHeaders {
  static constexpr int kMax = 3;
  const char* names[kMax] = {};
  String values[kMax];
  int count = 0;
  void add(const char* name, const String& value) {
    if (count < kMax) {
      names[count] = name;
      values[count++] = value;
    }
  }
};

void wakeWordRelease();  // scv_wakeword.h

// 生バイトをPOSTし本文を返す。戻り値がHTTPステータス。
// collect: 読み取りたい応答ヘッダー名（RapidAPIの残り回数など）。値は collected へ。
int httpPost(const Endpoint& ep, const char* contentType, const uint8_t* body, size_t len,
             String& out, const HttpHeaders* extra = nullptr, const char* const* collect = nullptr,
             size_t collectCount = 0, String* collected = nullptr) {
  HTTPClient http;
  WiFiClientSecure secure;
  WiFiClient plain;
  // ローカルはCPU推論で初回が遅い（モデル読込）ため長めに待つ。
  // HTTPClient accepts uint16_t: 90000 would wrap to 24464 ms.
  const uint16_t timeoutMs = ep.tls ? 30000 : 60000;
  if (ep.tls) {
    wakeWordRelease();  // TLS の接続には内部RAMが要る。呼びかけを聞くマイクを止めて空ける
    Serial.printf("SCV_HTTP heap=%lu largest=%lu\n", static_cast<unsigned long>(ESP.getFreeHeap()),
                  static_cast<unsigned long>(ESP.getMaxAllocHeap()));
    secure.setCACertBundle(scvCaBundleStart, scvCaBundleEnd - scvCaBundleStart);
  }
  WiFiClient& client = ep.tls ? static_cast<WiFiClient&>(secure) : plain;
  if (!http.begin(client, buildUrl(ep))) return -1;
  http.setTimeout(timeoutMs);
  // Identify as this firmware, not as the generic ESP32 HTTP client.
  http.setUserAgent(String("AKFW/") + SCV_FIRMWARE_VERSION);
  if (strlen(ep.key) > 0) {
    http.addHeader("Authorization", String(isDeepgramStt(ep) ? "Token " : "Bearer ") + ep.key);
  }
  http.addHeader("Content-Type", contentType);
  if (isOpenCodeGo(ep)) http.addHeader("x-opencode-session", openCodeSessionId());
  if (extra) {
    for (int i = 0; i < extra->count; ++i) http.addHeader(extra->names[i], extra->values[i]);
  }
  if (collect && collectCount) http.collectHeaders(const_cast<const char**>(collect), collectCount);
  int status = http.POST(const_cast<uint8_t*>(body), len);
  if (status <= 0 && ep.tls) {
    char error[120] = {};
    int code = secure.lastError(error, sizeof(error));
    Serial.printf("SCV_HTTP status=%d tls=%d reason=%s\n", status, code, error);
  }
  if (status > 0) {
    out = http.getString();
    for (size_t i = 0; collected && i < collectCount; ++i) collected[i] = http.header(collect[i]);
  }
  http.end();
  return status;
}

// Error text from an OpenAI-style or OpenCode error body, clipped for the balloon.
String apiErrorMessage(const String& body) {
  ScvJsonDocument doc;
  if (deserializeJson(doc, body)) return String();
  String message = doc["error"]["message"] | "";
  if (message.isEmpty()) message = doc["message"] | "";
  return message.substring(0, 120);
}

}  // namespace
