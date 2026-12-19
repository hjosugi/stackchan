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

// 大きな本文（録音）を少しずつ送る。esp-aes は外部RAMにある TLS の領域を暗号化するたびに、DMA の使える
// 内部RAMへ一時領域（1600バイトまでを2つ）を取る。本文をまとめて渡すと Wi-Fi の送信待ちが内部RAMを埋め、
// 一時領域が取れずに本文の途中で止まっていた（-3、シリアルに「esp-aes: Failed to allocate memory」）。
// HTTPClient は Stream から1460バイトずつ読んで送るので、渡す前に内部RAMが空くのを少しだけ待つ。
class PacedBody : public Stream {
 public:
  static constexpr size_t kPaceAbove = 16 * 1024;  // これより大きい本文だけ少しずつ送る
  static constexpr size_t kDmaRoom = 4096;          // 一時領域2つと余裕
  static constexpr uint32_t kMaxWaitMs = 200;       // 1回に待つ上限。空かなくても送る
  static constexpr uint32_t kMaxTotalWaitMs = 3000;  // 1回の送信で待つ合計の上限。断片化して空かないままでも長引かせない
  PacedBody(const uint8_t* data, size_t size) : data_(data), size_(size) {}
  int available() override { return int(size_ - pos_); }
  int read() override { return pos_ < size_ ? data_[pos_++] : -1; }
  int peek() override { return pos_ < size_ ? data_[pos_] : -1; }
  size_t write(uint8_t) override { return 0; }
  size_t readBytes(char* buffer, size_t length) override {
    const uint32_t started = millis();
    const uint32_t limit = std::min(kMaxWaitMs, kMaxTotalWaitMs - std::min(waitedMs, kMaxTotalWaitMs));
    size_t room;
    while ((room = heap_caps_get_largest_free_block(MALLOC_CAP_DMA)) < kDmaRoom && millis() - started < limit)
      delay(2);
    if (const uint32_t waited = millis() - started) {
      waitedMs += waited;
      ++waits;
    }
    if (room < leastRoom) leastRoom = room;
    const size_t n = std::min(length, size_ - pos_);
    memcpy(buffer, data_ + pos_, n);
    pos_ += n;
    return n;
  }
  uint32_t waitedMs = 0, waits = 0;
  size_t leastRoom = SIZE_MAX;  // 渡す直前に見た DMA の最大の塊の最小（記録用）

 private:
  const uint8_t* data_;
  size_t size_, pos_ = 0;
};

int httpPostOnce(const Endpoint& ep, const char* contentType, const uint8_t* body, size_t len, String& out,
                 const HttpHeaders* extra, const char* const* collect, size_t collectCount, String* collected) {
  // HTTPClient のデストラクターは _client->stop() を呼ぶ。先に壊れないよう、通信路を先に作る（後に壊れる）。
  WiFiClientSecure secure;
  WiFiClient plain;
  HTTPClient http;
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
  const uint32_t postStarted = millis();
  const bool paced = ep.tls && len > PacedBody::kPaceAbove;
  PacedBody pacedBody(body, len);
  HttpSensorDispatch dispatch;
  int status = paced ? http.sendRequest("POST", &pacedBody, len) : http.POST(const_cast<uint8_t*>(body), len);
  // dma: 暗号化（esp-aes）の一時領域に使える内部RAM。外部RAMの TLS 領域を暗号化するたびに確保する。
  if (ep.tls)
    Serial.printf("SCV_HTTP post status=%d ms=%lu len=%u internal=%u dma=%u dma_largest=%u paced=%d waits=%lu "
                  "waited_ms=%lu least_room=%u\n",
                  status, static_cast<unsigned long>(millis() - postStarted), unsigned(len),
                  unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                  unsigned(heap_caps_get_free_size(MALLOC_CAP_DMA)),
                  unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_DMA)), paced ? 1 : 0,
                  static_cast<unsigned long>(pacedBody.waits), static_cast<unsigned long>(pacedBody.waitedMs),
                  unsigned(paced ? pacedBody.leastRoom : 0));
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

// 生バイトをPOSTし本文を返す。戻り値がHTTPステータス。
// collect: 読み取りたい応答ヘッダー名（RapidAPIの残り回数など）。値は collected へ。
// 送り終える前に失敗したとき（接続できない・ヘッダーや本文を送れない・本文用の1460バイトを取れない）だけ、2回まで送り直す。
// 0.7.4 までは大きな録音が本文の途中で止まり（-3）、141 KB 以上の1回目は9回中6回失敗した。
// PacedBody で少しずつ送るようにしてからは、192〜342 KB の11回がすべて1回目で届いた。
// 本文を送り終えていないのでサーバーは処理せず、送り直しても二重に処理・課金されない。
// 送り終えた後の失敗（応答待ちの -4、-5、-11 など）は、サーバーが受け取ったかもしれないので送り直さない。
int httpPost(const Endpoint& ep, const char* contentType, const uint8_t* body, size_t len,
             String& out, const HttpHeaders* extra = nullptr, const char* const* collect = nullptr,
             size_t collectCount = 0, String* collected = nullptr) {
  int status = httpPostOnce(ep, contentType, body, len, out, extra, collect, collectCount, collected);
  // -4（NOT_CONNECTED）は本文を送り終えた後の応答待ちで返るので、送り直さない。
  auto unsent = [](int s) {
    return (s >= HTTPC_ERROR_SEND_PAYLOAD_FAILED && s <= HTTPC_ERROR_CONNECTION_REFUSED) ||
           s == HTTPC_ERROR_TOO_LESS_RAM;
  };
  for (int retry = 1; retry <= 2 && unsent(status); ++retry) {
    Serial.printf("SCV_HTTP retry=%d status=%d\n", retry, status);
    delay(300 * retry);  // Wi-Fi の受信・送信の領域が空くのを待つ
    status = httpPostOnce(ep, contentType, body, len, out, extra, collect, collectCount, collected);
  }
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
