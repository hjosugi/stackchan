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

// 生バイトをPOSTし本文を返す。戻り値がHTTPステータス。
int httpPost(const Endpoint& ep, const char* contentType, const uint8_t* body, size_t len,
             String& out) {
  HTTPClient http;
  int status = -1;
  // ローカルはCPU推論で初回が遅い（モデル読込）ため長めに待つ。
  // HTTPClient accepts uint16_t: 90000 would wrap to 24464 ms.
  const uint16_t timeoutMs = ep.tls ? 30000 : 60000;
  if (ep.tls) {
    Serial.printf("SCV_HTTP heap=%lu largest=%lu\n", static_cast<unsigned long>(ESP.getFreeHeap()),
                  static_cast<unsigned long>(ESP.getMaxAllocHeap()));
    WiFiClientSecure client;
    client.setCACertBundle(scvCaBundleStart, scvCaBundleEnd - scvCaBundleStart);
    if (!http.begin(client, buildUrl(ep))) return -1;
    http.setTimeout(timeoutMs);
    if (strlen(ep.key) > 0) http.addHeader("Authorization", String("Bearer ") + ep.key);
    http.addHeader("Content-Type", contentType);
    status = http.POST(const_cast<uint8_t*>(body), len);
    if (status <= 0) {
      char error[120] = {};
      int code = client.lastError(error, sizeof(error));
      Serial.printf("SCV_HTTP status=%d tls=%d reason=%s\n", status, code, error);
    }
    if (status > 0) out = http.getString();
    http.end();
  } else {
    WiFiClient client;
    if (!http.begin(client, buildUrl(ep))) return -1;
    http.setTimeout(timeoutMs);
    if (strlen(ep.key) > 0) http.addHeader("Authorization", String("Bearer ") + ep.key);
    http.addHeader("Content-Type", contentType);
    status = http.POST(const_cast<uint8_t*>(body), len);
    if (status > 0) out = http.getString();
    http.end();
  }
  return status;
}

}  // namespace
