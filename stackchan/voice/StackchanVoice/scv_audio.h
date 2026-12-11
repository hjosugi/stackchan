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

// 一発話を録音。設定は録音開始時に固定し、変更は次の録音へ反映する。
// announce=false は無告知（ハンズフリーの常時listen用）。声が無ければ0を返す。
// minWaitStartMs: 呼びかけの直後は、話し始めるまで少し長く待つ。
size_t recordUtterance(bool announce, String& speaker, uint32_t minWaitStartMs = 0) {
  if (!recBuffer || !behaviorSnapshot().voiceMode) return 0;
  wakeWordPause();
  auto settings = micSnapshot();
  if (settings.waitStartMs < minWaitStartMs) settings.waitStartMs = minWaitStartMs;
  size_t total = 0;
  M5.Speaker.end();
  // 内部RAM不足やマイクビジーで一時的に失敗することがある。短いリトライで回復を狙う。
  bool micOk = false;
  for (int retry = 0; retry < 3 && !micOk; ++retry) {
    if (retry > 0) delay(50);
    micOk = M5.Mic.begin();
  }
  if (!micOk) return 0;
  if (announce) {
    moodListening();
    say("どうぞ…");
  }
  bool heard = false;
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
    double rms = chunkRms(recBuffer + total, kChunkSamples);
    if (rms > loudest) loudest = rms;
    // 呼びかけの聞き取りと同じく、部屋の雑音に合わせた閾値を使う。話し始めた後は低い方で数える。
    const uint32_t start = scv_mic::speechStart(settings.sensitivity, micNoiseFloor);
    const uint32_t level = heard ? scv_mic::speechContinue(start, micNoiseFloor) : start;
    if (!heard && rms <= start) micNoiseFloor = scv_mic::nextNoiseFloor(micNoiseFloor, uint32_t(rms));
    if (rms > level) {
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
    // タッチ中断検出のためM5.update()は必要だが、毎チャンク呼ぶと重いので
    // 声が入っていない間（待機中）だけ10チャンク（約1秒）おきに呼ぶ。
    if (!heard && (total / kChunkSamples) % 10 == 0) M5.update();
  }
  if (M5.Mic.isRunning()) M5.Mic.end();
  Serial.printf("SCV_REC loudest_rms=%d threshold=%u noise=%u heard=%d samples=%u\n", int(loudest),
                unsigned(scv_mic::speechStart(settings.sensitivity, micNoiseFloor)), unsigned(micNoiseFloor),
                heard ? 1 : 0, unsigned(heard ? total : 0));
  return heard ? total : 0;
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
bool transcribeOpenCodeGo(const Endpoint& ep, const uint8_t* wav, size_t wavLen, uint32_t sttMs, String& text) {
  ScvJsonDocument req;
  req["model"] = ep.model;
  req["stream"] = false;
  req["max_tokens"] = 256;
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
  return text.length() > 0;
}

// STT: 本体の録音を選択中の音声認識先に送る。
bool transcribe(const int16_t* pcm, size_t samples, uint32_t sttMs, String& text) {
  const Endpoint& ep = backendLocal ? kLocalStt : kCloudStt;
  const size_t wavLen = 44 + samples * 2;
  if (isOpenCodeGo(ep)) {
    std::unique_ptr<uint8_t, decltype(&free)> wav(static_cast<uint8_t*>(ps_malloc(wavLen)), free);
    if (!wav) return false;
    wrapWav(pcm, samples, wav.get());
    return transcribeOpenCodeGo(ep, wav.get(), wavLen, sttMs, text);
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
  return !text.isEmpty();
}

// LLM: OpenAI互換 chat/completions。回答テキストを返しusageを積算。
bool askLlm(const String& question, bool hasSpeaker, String& answer) {
  lastAnswerCached = false;
  lastInputTokens = 0;
  lastCachedTokens = 0;
  lastOutputTokens = 0;
  const Endpoint& ep = backendLocal ? kLocalLlm : kCloudLlm;
  ChatRequest request;
  if (!buildChatRequest(question, ep, hasSpeaker, request)) {
    say("会話用メモリを確保できませんでした。");
    return false;
  }
  if (cacheGet(request.cacheKey, answer)) {
    lastAnswerCached = true;
    rememberConversation(question, answer);
    return true;
  }
  String resp;
  int status = httpPost(ep, "application/json", reinterpret_cast<const uint8_t*>(request.body.get()),
                        request.size, resp);
  request.body.reset();
  if (status != 200) {
    if (backendLocal && status <= 0)
      showStatus("LLMに つながらない。せつぞくさきを かくにんしてね", TFT_RED);
    else if (isOpenCodeGo(ep) && status > 0)
      showOpenCodeError(status, resp, "会話");
    else
      showStatus((String("LLMエラー: ") + status + (backendLocal ? " (local)" : " (cloud)")).c_str(),
                 TFT_RED);
    return false;
  }
  ScvJsonDocument doc;
  if (deserializeJson(doc, resp)) {
    showStatus("応答の解析に失敗", TFT_RED);
    return false;
  }
  answer = doc["choices"][0]["message"]["content"].as<String>();
  if (answer.isEmpty()) return false;
  lastInputTokens = doc["usage"]["prompt_tokens"] | 0;
  lastOutputTokens = doc["usage"]["completion_tokens"] | 0;
  lastCachedTokens =
      doc["usage"]["prompt_cache_hit_tokens"] | (doc["usage"]["prompt_tokens_details"]["cached_tokens"] | 0u);
  if (lastCachedTokens > lastInputTokens) lastCachedTokens = lastInputTokens;
  if (!backendLocal) {
    // OpenCode Go reports the USD it charged: 0 within the plan, more with Extra Usage.
    addUsage(lastInputTokens, lastOutputTokens, 0, lastCachedTokens,
             isOpenCodeGo(ep) ? (doc["usage"]["cost"] | 0.0) : -1.0);
  }
  if (request.learning) {
    answer = learnFromReply(answer, question);
    memoryTick();
    if (answer.isEmpty()) {
      say("返事をうまくまとめられませんでした。もう一度話しかけてね。");
      return false;
    }
  }
  cachePut(request.cacheKey, answer);
  rememberConversation(question, answer);
  return answer.length() > 0;
}

// PCなしの顔照合（scv_cloudface.h）。カメラ画像は会話を始めたときだけ使う。
String cloudFaceIdentify(bool asked);
bool cloudFaceCommand(const String& text);

bool isWhoAmI(const String& text) {
  return text == "わたしはだれ" || text == "私は誰" || text == "わたしのなまえは" || text == "私の名前は";
}

// 本体の音声入力と管理画面のテキスト入力で、記憶・回答・表示を共有する。
// identifyFace: 本体マイクの会話。PCの照合結果が無ければカメラで相手を確かめる。
bool processText(String question, String speaker, bool remote, bool identifyFace = false) {
  noteActivity();
  behaviorTick(false);
  lastAnswerCached = false;
  lastInputTokens = lastCachedTokens = lastOutputTokens = 0;
  stripWakeName(question);
  if (question.isEmpty()) { say("うん、なあに？"); return true; }
  if (queueAgent(question, remote)) return true;
  if (cloudFaceCommand(question)) return true;
  const bool whoAmI = isWhoAmI(question);
  if (speaker.isEmpty() && (identifyFace || whoAmI)) speaker = cloudFaceIdentify(whoAmI);
  if (assistantReply(question, speaker)) return true;
  if (scv_features::has(scv_features::Memory) && tryRemember(question)) return true;
  if (handleDeviceQuery(question)) return true;
  if (isUsageQuery(question)) {
    showUsage(question);
    return true;
  }
  if (!scv_features::has(scv_features::AiChat)) {
    say("AI会話は未導入です。本体情報には答えられます。");
    return true;
  }
  if (scv_features::has(scv_features::Memory) && behaviorSnapshot().historyMode == 2)
    learnFromUtterance(question);
  String answer;
  moodThinking();
  say("かんがえ中…");
  if (!askLlm(question, !speaker.isEmpty(), answer)) {
    noteActivity();
    moodSad();
    return false;
  }
  noteActivity();
  if (scv_features::has(scv_features::History)) memLog(question, answer);
  answer.replace("[[listener]]", speaker.isEmpty() ? String("あなた") : speaker + "さん");
  moodByPersonality();
  nod(1);
  if (!backendLocal && estimatedCostUsd() > SCV_MONTHLY_BUDGET_USD) {
    say(answer + " ［予算超過］");
  } else {
    showAnswer(question, answer, lastAnswerCached);
  }
  return true;
}

// 録音済みサンプルをSTTへ渡して、共通の会話処理を呼ぶ。
void processSamples(size_t samples, bool requireWake, String speaker) {
  uint32_t sttMs = samples * 1000 / kSampleRate;
  if (!requireWake) moodThinking();
  String question;
  lastSentSamples = samples;
  if (!transcribe(recBuffer, samples, sttMs, question)) {
    if (!requireWake) moodSad();
    return;
  }
  if (requireWake) {
    const auto& s = behaviorSnapshot();
    bool session = scv_behavior::inSession(millis(), wakeConversationUntil) && s.sessionMode >= 1;
    // 記録用（USB シリアルだけに出す）: 呼び名を見つけられたかを、文字起こしと一緒に確かめる。
    Serial.printf("SCV_STT heard=\"%s\"", question.c_str());
    bool called = stripWakeName(question);
    Serial.printf(" called=%d session=%d\n", called ? 1 : 0, session ? 1 : 0);
    if (!called && !session) return;
    if (called) {
      noteActivity();
      behaviorTick(false);
      wakeConversationUntil = millis() + scv_behavior::sessionMs(s.sessionMinutes);
      if (question.isEmpty()) {
        // 照合結果は10分使うので、続けて話しても照合し直さない。
        if (speaker.isEmpty()) speaker = cloudFaceIdentify(false);
        say(speaker.isEmpty() ? String("うん、なあに？") : speaker + "さん、なあに？");
        return;
      }
    }
    if (session) wakeConversationUntil = millis() + scv_behavior::sessionMs(s.sessionMinutes);
  }
  processText(question, speaker, false, true);
}

// 「ハイ、スタックチャン」と呼ばれた。続けて話した言葉を録り、設定分間は呼びかけなしで続けて話せる。
void answerCall() {
  noteActivity();
  behaviorTick(false);
  const auto& s = behaviorSnapshot();
  wakeConversationUntil = millis() + scv_behavior::sessionMs(s.sessionMinutes);
  String speaker;
  const size_t samples = recordUtterance(true, speaker, 5000);
  if (samples < kSampleRate / 3) {
    say("うん、なあに？");
    return;
  }
  processSamples(samples, false, speaker);
  wakeConversationUntil = millis() + 30000;
}

// 画面タップ=話す。少し待って声を録り、無音で自動確定。
void handleInteraction() {
  String speaker;
  size_t samples = recordUtterance(true, speaker);
  if (samples < kSampleRate / 3) {
    // 声が入らなければ静かに待機へ戻す（会話とかぶるので反応は出さない）。
    poseReset();
    say("");
    return;
  }
  processSamples(samples, false, speaker);
}

}  // namespace
