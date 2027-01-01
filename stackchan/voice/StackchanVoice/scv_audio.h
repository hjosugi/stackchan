#pragma once

namespace {

// ---- 音声処理 ---------------------------------------------------------------

static_assert(kSampleRate == 16000 && kMaxSamples == 320000);

double chunkRms(const int16_t* p, size_t n) {
  return n ? sqrt(static_cast<double>(scv_audio_energy(p, n)) / n) : 0;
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
    const uint32_t start = scv_mic::speechStart(settings.sensitivity, micNoiseFloor, settings.source);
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
                unsigned(scv_mic::speechStart(settings.sensitivity, micNoiseFloor, settings.source)), unsigned(micNoiseFloor),
                heard ? 1 : 0, unsigned(heard ? total : 0), unsigned(spoken));
  return spoken;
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

void showAbacusError(int status, const char* stage) {
  if (status == 401 || status == 403) showStatus("Abacus: キーと利用設定を確認してね", TFT_RED);
  else if (status == 402 || status == 429) showStatus("Abacus: 利用枠を確認してね", TFT_RED);
  else showStatus((String("Abacus ") + stage + "エラー: " + status).c_str(), TFT_RED);
}

// Go と Abacus は chat/completions の input_audio に WAV を base64 で渡す。
bool transcribeChatAudio(const Endpoint& ep, const uint8_t* pcm, size_t samples, uint32_t sttMs, String& text, bool* received = nullptr) {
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
  const size_t encodedLen = scv_audio_len(samples, true);
  if (!encodedLen) return false;
  const size_t start = size_t(at) + 1;  // プレースホルダーの両端の引用符をそのまま使う
  const size_t tailAt = start + strlen("@SCV_AUDIO@");
  const size_t bodyLen = start + encodedLen + (json.length() - tailAt);
  std::unique_ptr<uint8_t, decltype(&free)> body(static_cast<uint8_t*>(ps_malloc(bodyLen)), free);
  if (!body) {
    say("録音を送るメモリが足りません。");
    return false;
  }
  memcpy(body.get(), json.c_str(), start);
  if (scv_audio_write(pcm, samples, body.get() + start, encodedLen, true) != encodedLen) return false;
  memcpy(body.get() + start + encodedLen, json.c_str() + tailAt, json.length() - tailAt);
  json = String();

  scv_budget::Request charge;
  if (!reserveBudget(charge, ep, 0, sttMs)) return false;
  String resp;
  int status = httpPost(ep, "application/json", body.get(), bodyLen, resp);
  if (isOpenCodeGo(ep) && (status == 502 || status == 503 || status == 504)) {
    // 中継先の一時的な失敗（実機で「Upstream response was invalid」の 502 が出た。同じ音をPCから送ると 200）
    Serial.printf("SCV_GO 音声認識 retry status=%d\n", status);
    resp = String();
    if (!reserveBudget(charge, ep, 0, sttMs)) return false;
    status = httpPost(ep, "application/json", body.get(), bodyLen, resp);
  }
  body.reset();
  if (status != 200) {
    if (isAbacus(ep)) showAbacusError(status, "音声認識");
    else if (status <= 0) showStatus("OpenCode Go に つながらない。Wi-Fiを かくにんしてね", TFT_RED);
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
  addUsage(charge, ep, doc["usage"]["prompt_tokens"] | 0u, doc["usage"]["completion_tokens"] | 0u,
           sttMs, doc["usage"]["prompt_tokens_details"]["cached_tokens"] | 0u, doc["usage"]);
  if (received) *received = true;
  return text.length() > 0;
}

// STT: 本体の録音を選択中の音声認識先に送る。
bool transcribe(const int16_t* pcm, size_t samples, uint32_t sttMs, String& text, bool* received = nullptr) {
  const Endpoint& ep = backendLocal ? kLocalStt : kCloudStt;
  if (!pcm || !samples || samples > kMaxSamples) return false;
  const auto* bytes = reinterpret_cast<const uint8_t*>(pcm);
  if (isOpenCodeGo(ep) || isAbacus(ep)) {
    return transcribeChatAudio(ep, bytes, samples, sttMs, text, received);
  }
  const size_t wavLen = scv_audio_len(samples, false);
  if (!wavLen) return false;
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
  if (scv_audio_write(bytes, samples, body.get() + head.length(), wavLen, false) != wavLen) return false;
  if (tail.length()) memcpy(body.get() + head.length() + wavLen, tail.c_str(), tail.length());
  scv_budget::Request charge;
  if (!reserveBudget(charge, ep, 0, sttMs)) return false;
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
  addUsage(charge, ep, 0, 0, sttMs);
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
bool transcribeRecording(size_t samples, String& text, bool* received = nullptr) {
  lastSentSamples = samples;
  return transcribe(recBuffer, samples, samples * 1000 / kSampleRate, text, received);
}

}  // namespace
