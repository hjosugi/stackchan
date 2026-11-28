#pragma once

namespace {

extern const uint8_t caBundleStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t caBundleEnd[] asm("_binary_x509_crt_bundle_end");

int httpPost(const char* path, const char* contentType, const uint8_t* body, size_t len,
             String& out) {
  struct tm now;
  if (WiFi.status() != WL_CONNECTED || !getLocalTime(&now, 5000)) return -1;
  WiFiClientSecure client;
  client.setCACertBundle(caBundleStart, caBundleEnd - caBundleStart);
  HTTPClient http;
  if (!http.begin(client, String("https://api.openai.com") + path)) return -1;
  http.setTimeout(60000);
  http.addHeader("Authorization", String("Bearer ") + SCV_OPENAI_KEY);
  http.addHeader("Content-Type", contentType);
  int status = http.POST(const_cast<uint8_t*>(body), len);
  if (status == 200) out = http.getString();
  http.end();
  return status;
}

}  // namespace
