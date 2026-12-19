#pragma once

namespace {

// ---- 音声処理 ---------------------------------------------------------------

// 1チャンクのRMS（無音判定用）。
double chunkRms(const int16_t* p, size_t n) {
  uint64_t sum = 0;
  for (size_t i = 0; i < n; i++) {
    int32_t v = p[i];
    sum += static_cast<uint64_t>(v * v);
  }
  return sqrt(static_cast<double>(sum) / n);
}

// これより短い録音は物音として扱い、送らない。
constexpr size_t kMinSpeechSamples = kSampleRate / 3;
// 声と数えた時間がこれより短ければ物音（机をたたく音・コップを置く音は100 ms の塊1つ）。
// 話し終わりの無音を残して送るので、録音の長さだけでは物音を見分けられない。
constexpr uint32_t kMinVoicedMs = 200;
// マイクを始めると約0.1秒は無音で、続く塊に RMS 約500 の音が出る（呼びかけの聞き取りで実測）。
// この間は声の判定にも雑音の推定にも使わない。
constexpr uint32_t kMicSettleMs = 500;
// 呼びかけの後などマイクが動いたままのときは、起動直後の雑音は無い。ただし録音待ちの間 mic_task は I2S を
// 読まないので、再開後の最初の塊に DMA に溜まった約0.1秒の古い音（呼びかけの語尾・タップ音）が混ざる。
// その1塊だけ読み捨てる。これを声と数えると、間をおいた質問が短すぎる録音として捨てられた。
constexpr uint32_t kMicWarmSettleMs = kChunkSamples * 1000 / kSampleRate;

// 一発話を録音。設定は録音開始時に固定し、変更は次の録音へ反映する。
// タップか本体での呼びかけ検出の後だけ使う。声が無ければ0を返す。
// minWaitStartMs: 呼びかけの直後は、話し始めるまで少し長く待つ。
size_t recordUtterance(String& speaker, uint32_t minWaitStartMs = 0) {
  if (!recBuffer || !behaviorSnapshot().voiceMode) return 0;
  const bool warm = M5.Mic.isRunning();
  wakeWordPause();
  auto settings = micSnapshot();
  if (settings.waitStartMs < minWaitStartMs) settings.waitStartMs = minWaitStartMs;
  M5.Speaker.end();
  // 内部RAM不足やマイクビジーで一時的に失敗することがある。短いリトライで回復を狙う。
  bool micOk = false;
  for (int retry = 0; retry < 3 && !micOk; ++retry) {
    if (retry > 0) delay(50);
    micOk = startMic();
  }
  if (!micOk) return 0;
  moodListening();
  say("どうぞ…");
  bool heard = false;
  size_t total = 0, voicedEnd = 0;  // voicedEnd: 最後に声と数えた塊の終わり
  uint32_t voicedMs = 0, settleMs = warm ? kMicWarmSettleMs : kMicSettleMs;
  double loudest = 0;  // 記録用: 録音中でいちばん大きかった塊の RMS
  uint32_t silentMs = 0;
  uint32_t waitedMs = 0;
  const uint32_t chunkMs = kChunkSamples * 1000 / kSampleRate;
  const size_t limit = settings.maxRecordMs * kSampleRate / 1000;
  // 合図より前の音が DMA に残っているので、最初の1塊は質問に使わない。
  if (warm && behaviorSnapshot().wakeOnly) settleMs = chunkMs;
  while (total + kChunkSamples <= limit) {
    if (!behaviorSnapshot().voiceMode) break;
    if (!M5.Mic.record(recBuffer + total, kChunkSamples, kSampleRate)) break;
    while (M5.Mic.isRecording()) delay(1);
    for (size_t i = 0; i < kChunkSamples; ++i)
      recBuffer[total + i] = scv_mic::amplify(recBuffer[total + i], settings.gain);
    if (settleMs) {
      settleMs -= std::min(settleMs, chunkMs);
      waitedMs += chunkMs;
      continue;
    }
    double rms = chunkRms(recBuffer + total, kChunkSamples);
    if (rms > loudest) loudest = rms;
    // 呼びかけの聞き取りと同じく、部屋の雑音に合わせた閾値を使う。話し始めた後は低い方で数える。
    const uint32_t start = scv_mic::speechStart(settings.sensitivity, micNoiseFloor);
    const uint32_t level = heard ? scv_mic::speechContinue(start, micNoiseFloor) : start;
    if (!heard && rms <= start) micNoiseFloor = scv_mic::nextNoiseFloor(micNoiseFloor, uint32_t(rms));
    const bool voiced = rms > level;
    if (voiced) voicedMs += chunkMs;
    if (voiced) {
      if (!heard) speaker = speakerNow();
      heard = true;
      silentMs = 0;
    } else if (heard) {
      silentMs += chunkMs;
      if (silentMs >= settings.silenceMs) break;
    } else {
      waitedMs += chunkMs;
      if (waitedMs >= settings.waitStartMs) break;
    }
    // Waiting for speech does not consume the speaking-time limit or STT audio.
    if (heard) total += kChunkSamples;
    if (voiced) voicedEnd = total;
    // M5.update() は呼ばない。録音中はタッチを見ず、塊の間に I2C を読むと次の録音までの切れ目が延びる。
    // 録り終えた後の loop とタップ処理が呼ぶ。
  }
  if (M5.Mic.isRunning()) M5.Mic.end();
  const size_t spoken = heard && voicedMs >= kMinVoicedMs ? scv_mic::spokenSamples(total, voicedEnd, kSampleRate) : 0;
  Serial.printf("SCV_REC loudest_rms=%d threshold=%u noise=%u heard=%d samples=%u sent=%u\n", int(loudest),
                unsigned(scv_mic::speechStart(settings.sensitivity, micNoiseFloor)), unsigned(micNoiseFloor),
                heard ? 1 : 0, unsigned(heard ? total : 0), unsigned(spoken));
  return spoken;
}

// PCMをWAV(16bit mono)へ包む。bufは呼び出し側がps_mallocで確保。
size_t wrapWav(const int16_t* pcm, size_t samples, uint8_t* buf) {
  const uint32_t dataBytes = samples * 2;
  const uint32_t sr = kSampleRate;
  uint32_t p = 0;
  auto put32 = [&](uint32_t v) {
    buf[p++] = v;
    buf[p++] = v >> 8;
    buf[p++] = v >> 16;
    buf[p++] = v >> 24;
  };
  auto put16 = [&](uint16_t v) {
    buf[p++] = v;
    buf[p++] = v >> 8;
  };
  memcpy(buf + p, "RIFF", 4);
  p += 4;
  put32(36 + dataBytes);
  memcpy(buf + p, "WAVE", 4);
  p += 4;
  memcpy(buf + p, "fmt ", 4);
  p += 4;
  put32(16);
  put16(1);
  put16(1);
  put32(sr);
  put32(sr * 2);
  put16(2);
  put16(16);
  memcpy(buf + p, "data", 4);
  p += 4;
  put32(dataBytes);
  memcpy(buf + p, pcm, dataBytes);
  p += dataBytes;
  return p;
}

// OpenCode Go の失敗理由を吹き出しの短い文にする。
void showOpenCodeError(int status, const String& body, const char* stage) {
  const String message = apiErrorMessage(body);
  Serial.printf("SCV_GO %s status=%d %s\n", stage, status, message.c_str());
  if (status == 401) {
    showStatus("OpenCode Go: キーを確認してね", TFT_RED);
  } else if (status == 403 && message.indexOf("Model access is disabled") >= 0) {
    showStatus((String("Goで") + stage + "のモデルが無効。コンソールで有効にしてね").c_str(), TFT_RED);
  } else if (status == 403) {
    showStatus("OpenCode Go: 契約と利用設定を確認してね", TFT_RED);
  } else if (status == 429) {
    showStatus("Goの利用上限です。しばらく待ってね", TFT_RED);
  } else {
    showStatus((String("OpenCode Go ") + stage + "エラー: " + status).c_str(), TFT_RED);
  }
}

// 録音を音声入力対応のチャットモデルへ送り、文字起こしだけを返させる。
// OpenCode Go は Whisper の文字起こしAPIを持たないため、WAVをbase64で渡す。
bool transcribeOpenCodeGo(const Endpoint& ep, const uint8_t* wav, size_t wavLen, uint32_t sttMs, String& text, bool* received = nullptr) {
  ScvJsonDocument req;
  req["model"] = ep.model;
  req["stream"] = false;
  // Go のモデルは考えた分も出力に数える。20秒の長い発話と考える分が収まる量にする（使った分だけ課金）。
  req["max_tokens"] = 512;
  if (const char* effort = scv_voice::openCodeEffort(ep.model)) req["reasoning_effort"] = effort;
  JsonObject message = req["messages"].to<JsonArray>().add<JsonObject>();
  message["role"] = "user";
  JsonArray content = message["content"].to<JsonArray>();
  JsonObject audio = content.add<JsonObject>();
  audio["type"] = "input_audio";
  audio["input_audio"]["data"] = "@SCV_AUDIO@";
  audio["input_audio"]["format"] = "wav";
  JsonObject prompt = content.add<JsonObject>();
  prompt["type"] = "text";
  prompt["text"] = String("この音声を日本語で文字起こしし、話した文だけを返してください。"
                          "声がなければ何も返さないでください。ロボットの呼び名「") +
                   robotName() + "」で話しかけることがあります。";
  String json;
  serializeJson(req, json);
  const int at = json.indexOf("\"@SCV_AUDIO@\"");
  if (at < 0) return false;
  size_t encodedLen = 0;
  mbedtls_base64_encode(nullptr, 0, &encodedLen, wav, wavLen);  // NULを含む必要量
  const size_t tailAt = at + strlen("\"@SCV_AUDIO@\"");
  const size_t bodyLen = at + 2 + (encodedLen - 1) + (json.length() - tailAt);
  uint8_t* body = static_cast<uint8_t*>(ps_malloc(bodyLen + 1));
  if (!body) return false;
  size_t p = 0, written = 0;
  memcpy(body, json.c_str(), at);
  p = at;
  body[p++] = '"';
  if (mbedtls_base64_encode(body + p, encodedLen, &written, wav, wavLen) != 0) {
    free(body);
    return false;
  }
  p += written;
  body[p++] = '"';
  memcpy(body + p, json.c_str() + tailAt, json.length() - tailAt);
  p += json.length() - tailAt;
  json = String();

  String resp;
  int status = httpPost(ep, "application/json", body, p, resp);
  if (status == 502 || status == 503 || status == 504) {
    // 中継先の一時的な失敗（実機で「Upstream response was invalid」の 502 が出た。同じ音をPCから送ると 200）
    Serial.printf("SCV_GO 音声認識 retry status=%d\n", status);
    resp = String();
    status = httpPost(ep, "application/json", body, p, resp);
  }
  free(body);
  if (status != 200) {
    if (status <= 0) showStatus("OpenCode Go に つながらない。Wi-Fiを かくにんしてね", TFT_RED);
    else showOpenCodeError(status, resp, "音声認識");
    return false;
  }
  ScvJsonDocument doc;
  if (deserializeJson(doc, resp)) {
    showStatus("音声認識の応答を読めませんでした", TFT_RED);
    return false;
  }
  text = doc["choices"][0]["message"]["content"] | "";
  text.trim();
  // 記録用: 空のときも、音声を受け取ったか（入力トークン）と止まった理由を残す
  Serial.printf("SCV_STT chars=%u finish=%s tokens_in=%u\n", unsigned(text.length()),
                (const char*)(doc["choices"][0]["finish_reason"] | "?"), unsigned(doc["usage"]["prompt_tokens"] | 0u));
  // Go bills audio as input tokens; record what the request actually charged.
  addUsage(doc["usage"]["prompt_tokens"] | 0u, doc["usage"]["completion_tokens"] | 0u, sttMs,
           doc["usage"]["prompt_tokens_details"]["cached_tokens"] | 0u, doc["usage"]["cost"] | 0.0);
  if (received) *received = true;
  return text.length() > 0;
}

// STT: 本体の録音を選択中の音声認識先に送る。
bool transcribe(const int16_t* pcm, size_t samples, uint32_t sttMs, String& text, bool* received = nullptr) {
  const Endpoint& ep = backendLocal ? kLocalStt : kCloudStt;
  const size_t wavLen = 44 + samples * 2;
  if (isOpenCodeGo(ep)) {
    std::unique_ptr<uint8_t, decltype(&free)> wav(static_cast<uint8_t*>(ps_malloc(wavLen)), free);
    if (!wav) return false;
    wrapWav(pcm, samples, wav.get());
    return transcribeOpenCodeGo(ep, wav.get(), wavLen, sttMs, text, received);
  }
  const bool deepgram = isDeepgramStt(ep);
  const bool openai = ep.tls && strcmp(ep.host, "api.openai.com") == 0;
  String head, tail, contentType = "audio/wav";
  if (!deepgram) {
    String boundary = "----m5dsv" + String(millis());
    contentType = "multipart/form-data; boundary=" + boundary;
    head = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n" + ep.model +
           "\r\n--" + boundary + "\r\nContent-Disposition: form-data; name=\"response_format\"\r\n\r\n" +
           (openai ? "json" : "text") + "\r\n--" + boundary +
           "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"a.wav\"\r\nContent-Type: audio/wav\r\n\r\n";
    tail = "\r\n--" + boundary + "--\r\n";
  }
  const size_t bodyLen = head.length() + wavLen + tail.length();
  std::unique_ptr<uint8_t, decltype(&free)> body(static_cast<uint8_t*>(ps_malloc(bodyLen)), free);
  if (!body) {
    say("録音を送るメモリが足りません。");
    return false;
  }
  if (head.length()) memcpy(body.get(), head.c_str(), head.length());
  wrapWav(pcm, samples, body.get() + head.length());
  if (tail.length()) memcpy(body.get() + head.length() + wavLen, tail.c_str(), tail.length());
  String resp;
  const int status = httpPost(ep, contentType.c_str(), body.get(), bodyLen, resp);
  body.reset();
  if (status != 200) {
    if (!ep.tls && status <= 0)
      showStatus("STTに つながらない。せつぞくさきを かくにんしてね", TFT_RED);
    else
      showStatus((String("音声認識エラー (") + ep.host + "): " + status).c_str(), TFT_RED);
    return false;
  }
  if (ep.tls) addUsage(0, 0, sttMs);
  resp.trim();
  if (openai || deepgram || resp.startsWith("{")) {
    ScvJsonDocument doc;
    if (deserializeJson(doc, resp)) {
      say("音声認識の応答を読み取れませんでした。");
      return false;
    }
    if (deepgram) {
      text = doc["results"]["channels"][0]["alternatives"][0]["transcript"] | "";
    } else {
      text = doc["text"] | "";
    }
  } else {
    text = resp;
  }
  text.trim();
  if (received) *received = true;
  return !text.isEmpty();
}

// recBuffer の録音を文字起こしする。シリアルの「wake dump」で同じ音を出せるよう、長さを残す。
bool transcribeRecording(size_t samples, String& text) {
  lastSentSamples = samples;
  return transcribe(recBuffer, samples, samples * 1000 / kSampleRate, text);
}

}  // namespace
