#pragma once

namespace {

// ---- SDキャッシュ -----------------------------------------------------------

String cacheDigestBytes(const uint8_t* data, size_t size) {
  uint8_t hash[32];
  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);
  mbedtls_sha256_starts(&ctx, 0);
  mbedtls_sha256_update(&ctx, data, size);
  mbedtls_sha256_finish(&ctx, hash);
  mbedtls_sha256_free(&ctx);
  char name[65];
  int n = 0;
  for (int i = 0; i < 32; ++i) n += snprintf(name + n, sizeof(name) - n, "%02x", hash[i]);
  return String(name);
}
String cacheDigest(const String& text) {
  return cacheDigestBytes(reinterpret_cast<const uint8_t*>(text.c_str()), text.length());
}
String cachePath(const String& digest) {
  // Fixed 64 slots: collisions evict an answer, never return another context's answer.
  char slot[3] = {digest[0], digest[1], 0};
  return String("/cache-v2/") + String(strtoul(slot, nullptr, 16) % 64) + ".json";
}

bool cacheGet(const String& norm, String& answer) {
  if (!scv_features::has(scv_features::AnswerCache) || !behaviorSnapshot().historyMode || !sdReady)
    return false;
  const time_t now = time(nullptr);
  if (now < 1704067200) return false;
  const String digest = cacheDigest(norm);
  File f = SD.open(cachePath(digest), FILE_READ);
  if (!f) return false;
  if (f.size() > 8192) {
    f.close();
    return false;
  }
  ScvJsonDocument data;
  const bool parsed = !deserializeJson(data, f);
  f.close();
  const uint32_t saved = data["at"] | 0u;
  if (!parsed || data["key"].as<String>() != digest || saved > now || now - saved > 3600) return false;
  answer = data["answer"].as<String>();
  return answer.length() > 0;
}

void cachePut(const String& norm, const String& answer) {
  if (!scv_features::has(scv_features::AnswerCache) || !behaviorSnapshot().historyMode || !sdReady ||
      answer.isEmpty() || answer.length() > 6000)
    return;
  const time_t now = time(nullptr);
  if (now < 1704067200) return;
  const String digest = cacheDigest(norm);
  if (!SD.exists("/cache-v2")) SD.mkdir("/cache-v2");
  File f = SD.open(cachePath(digest), FILE_WRITE);
  if (!f) return;
  ScvJsonDocument data;
  data["key"] = digest;
  data["at"] = static_cast<uint32_t>(now);
  data["answer"] = answer;
  serializeJson(data, f);
  f.close();
}

}  // namespace
