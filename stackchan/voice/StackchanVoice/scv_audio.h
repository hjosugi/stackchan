#pragma once

namespace {

// ---- 音声処理 ---------------------------------------------------------------

int16_t* recBuffer = nullptr;

// 1チャンクのRMS（無音判定用）。
double chunkRms(const int16_t* p, size_t n) {
  uint64_t sum = 0;
  for (size_t i = 0; i < n; i++) {
    int32_t v = p[i];
    sum += static_cast<uint64_t>(v * v);
  }
  return sqrt(static_cast<double>(sum) / n);
}

constexpr double kVadThreshold = 550.0;  // 無音/発話の境界（実機で調整）

// 一発話を録音。話し始めを待ち、末尾の無音約1秒で自動停止する（タップして話す）。
// announce=false は無告知（ハンズフリーの常時listen用）。声が無ければ0を返す。
size_t recordUtterance(bool announce) {
  if (!recBuffer) return 0;
  size_t total = 0;
  M5.Speaker.end();
  M5.Mic.begin();
  if (announce) {
    moodListening();
    say("どうぞ…");
  }
  bool heard = false;
  uint32_t silentMs = 0;
  uint32_t waitedMs = 0;
  const uint32_t chunkMs = kChunkSamples * 1000 / kSampleRate;
  while (total + kChunkSamples <= kMaxSamples) {
    if (!M5.Mic.record(recBuffer + total, kChunkSamples, kSampleRate)) break;
    while (M5.Mic.isRecording()) delay(1);
    double rms = chunkRms(recBuffer + total, kChunkSamples);
    total += kChunkSamples;
    if (rms > kVadThreshold) {
      heard = true;
      silentMs = 0;
    } else if (heard) {
      silentMs += chunkMs;
      if (silentMs > 1000) break;  // 末尾無音1秒で確定
    } else {
      waitedMs += chunkMs;
      if (waitedMs > 4000) break;  // 4秒話し始めなければ諦める
    }
    M5.update();
    if (!announce && M5.Touch.getCount()) { heard = false; break; }
    if (!heard && !announce) displayTick();
  }
  M5.Mic.end();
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
  memcpy(buf + p, "RIFF", 4); p += 4;
  put32(36 + dataBytes);
  memcpy(buf + p, "WAVE", 4); p += 4;
  memcpy(buf + p, "fmt ", 4); p += 4;
  put32(16); put16(1); put16(1);
  put32(sr); put32(sr * 2); put16(2); put16(16);
  memcpy(buf + p, "data", 4); p += 4;
  put32(dataBytes);
  memcpy(buf + p, pcm, dataBytes);
  p += dataBytes;
  return p;
}

// STT: WAVをmultipartでPOSTし、書き起こしテキストを返す。
bool transcribe(const int16_t* pcm, size_t samples, uint32_t sttMs, String& text) {
  const size_t wavLen = 44 + samples * 2;
  String boundary = "----m5dsv" + String(millis());
  String head = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n" +
                "whisper-1" + "\r\n--" + boundary +
                "\r\nContent-Disposition: form-data; name=\"response_format\"\r\n\r\ntext\r\n--" +
                boundary +
                "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"a.wav\"\r\n"
                "Content-Type: audio/wav\r\n\r\n";
  String tail = "\r\n--" + boundary + "--\r\n";

  size_t bodyLen = head.length() + wavLen + tail.length();
  uint8_t* body = static_cast<uint8_t*>(ps_malloc(bodyLen));
  if (!body) { say("ろくおんメモリがたりないよ"); return false; }
  size_t p = 0;
  memcpy(body + p, head.c_str(), head.length()); p += head.length();
  p += wrapWav(pcm, samples, body + p);
  memcpy(body + p, tail.c_str(), tail.length()); p += tail.length();

  String resp;
  int status = httpPost("/v1/audio/transcriptions", (String("multipart/form-data; boundary=") + boundary).c_str(), body,
                        bodyLen, resp);
  free(body);
  if (status != 200) {
    showStatus((String("文字起こしエラー ") + status).c_str(), TFT_RED);
    return false;
  }
  text = resp;
  text.trim();
  addUsage(0, 0, sttMs);
  return text.length() > 0;
}

// 短い字幕用の回答。端末から必要な記憶だけを添えて送信する。
bool askLlm(const String& question, String& answer, bool search, const String& photo) {
  JsonDocument req;
  req["model"] = SCV_OPENAI_MODEL;
  req["store"] = false;
  req["max_output_tokens"] = search ? 512 : kResponseTokenLimit;
  if (kTerra) req["reasoning"]["effort"] = "none";
  String instructions = String("あなたは優しい卓上ロボット、スタックちゃん。字幕用に短く3文以内。気分: ") +
                        moodLabel() + "、" + energyLabel() + "。" + memContext();
  if (talkMode == TalkMode::English) instructions += "英会話の相手として短い英語で返し、日本語で一言ヒントを添える。";
  if (talkMode == TalkMode::Custom) instructions += "\n" + customInstructions();
  if (search) {
    req["tools"][0]["type"] = "web_search";
    req["tools"][0]["search_context_size"] = "low";
    req["max_tool_calls"] = 1;
    req["tool_choice"] = wantsSearch(question) ? "required" : "auto";
    req["include"][0] = "web_search_call.action.sources";
    instructions += "最新情報・予報は検索して出典を付ける。天気は地域と対象日を明記する。"
                    "地域が不明なら検索せず質問する。回答の日時や天気を推測しない。";
    if (weatherArea.length()) instructions += "指定のないときの予報地域: " + weatherArea;
    struct tm now;
    char date[24];
    if (getLocalTime(&now, 0) && strftime(date, sizeof(date), "%Y-%m-%d JST", &now))
      instructions += String(" 今日: ") + date;
  }
  req["instructions"] = instructions;
  JsonArray input = req["input"].to<JsonArray>();
  if (recentConversation()) {
    auto previous = input.add<JsonObject>();
    previous["role"] = "user";
    previous["content"] = lastQuestion;
    auto previousAnswer = input.add<JsonObject>();
    previousAnswer["role"] = "assistant";
    previousAnswer["content"] = lastReply;
  }
  auto turn = input.add<JsonObject>();
  turn["role"] = "user";
  if (photo.isEmpty()) turn["content"] = question;
  else {
    auto content = turn["content"].to<JsonArray>();
    auto prompt = content.add<JsonObject>();
    prompt["type"] = "input_text";
    prompt["text"] = question;
    auto image = content.add<JsonObject>();
    image["type"] = "input_image";
    image["image_url"] = photo;
    image["detail"] = "low";
  }

  String body, resp;
  serializeJson(req, body);
  int status = httpPost("/v1/responses", "application/json",
                        reinterpret_cast<const uint8_t*>(body.c_str()), body.length(), resp);
  if (status != 200) {
    showStatus((String("GPT エラー ") + status).c_str(), TFT_RED);
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, resp)) {
    showStatus("応答の解析に失敗", TFT_RED);
    return false;
  }
  addUsage(doc["usage"]["input_tokens"] | 0, doc["usage"]["output_tokens"] | 0, 0);
  sourceCount = 0;
  for (JsonObject item : doc["output"].as<JsonArray>()) {
    if (item["type"] == "web_search_call") prefs.putUInt("web_calls", prefs.getUInt("web_calls", 0) + 1);
    if (item["type"] != "message") continue;
    for (JsonObject part : item["content"].as<JsonArray>()) {
      if (part["type"] == "output_text") answer += (part["text"] | "");
      for (JsonObject ref : part["annotations"].as<JsonArray>()) {
        if (ref["type"] != "url_citation") continue;
        int i = addSource(ref["url"] | "");
        if (i >= 0) answer.replace("(" + sources[i] + ")", String("[") + (i + 1) + "]");
      }
      if (part["type"] == "refusal") answer += (part["refusal"] | "");
    }
  }
  if (search && !sourceCount) {
    for (JsonObject item : doc["output"].as<JsonArray>()) {
      if (item["type"] != "web_search_call") continue;
      for (JsonObject source : item["action"]["sources"].as<JsonArray>())
        addSource(source["url"] | "");
    }
  }
  answer.trim();
  if (answer.isEmpty()) say("へんじの もじが とどかなかったよ");
  return !answer.isEmpty();
}

// 呼びかけ語（スタックちゃん）を含むか。ハンズフリーで会話を始める合図。
bool containsWake(const String& t) {
  String s = t;
  s.toLowerCase();
  return s.indexOf("stack") >= 0 || t.indexOf("スタック") >= 0 || t.indexOf("すたっく") >= 0 ||
         t.indexOf("すたっぷ") >= 0 || t.indexOf("スタッフ") >= 0;
}

// 録音済みサンプルを STT→(必要なら呼びかけ判定)→LLM→字幕表示。表情も切り替える。
void processSamples(size_t samples, bool requireWake, bool withPhoto = false) {
  uint32_t sttMs = samples * 1000 / kSampleRate;
  moodThinking();
  String question;
  if (!transcribe(recBuffer, samples, sttMs, question)) {
    moodSad();
    return;
  }
  if (requireWake && !containsWake(question)) return;  // 呼びかけでなければLLMを呼ばない

  if (!withPhoto && setWeatherArea(question)) return;
  if (!withPhoto && needsWeatherArea(question)) {
    String prompt = "どの市区町村の予報をしらべる？";
    rememberTurn(question, prompt, true);
    sourceCount = 0;
    say(prompt);
    return;
  }
  if (!withPhoto && isUsageQuery(question)) {
    showUsage();
    return;
  }
  if (!withPhoto && tryRemember(question)) {  // 「おぼえて…」→FACTとして明示学習
    moodHappy();
    nod(1);
    return;
  }
  learnFromUtterance(question);  // 基本は毎回学習（気分・感性を更新）
  bool search = !withPhoto && (wantsSearch(question) || (recentConversation() && lastWasLookup));
  bool cacheable = !search && !withPhoto && talkMode == TalkMode::Chat &&
                   (!recentConversation() || question == lastQuestion);
  String norm;
  if (cacheable) norm = String(SCV_OPENAI_MODEL) + "|" + memContext() + "|" + normalizeQuestion(question);
  String answer;
  if (cacheable && cacheGet(norm, answer)) {
    moodByPersonality();
    rolloverIfNeeded();
    prefs.putUInt("hits", prefs.getUInt("hits", 0) + 1);
    sourceCount = 0;
    rememberTurn(question, answer, false);
    say(answer);
    speakReply(answer);
    return;
  }
  moodThinking();
  String photo;
  if (withPhoto && !takePhoto(photo)) return;
  say(search ? "しらべているよ…" : "かんがえ中…");
  if (!askLlm(question, answer, search, photo)) {
    moodSad();
    return;
  }
  rememberTurn(question, answer, search);
  if (cacheable) cachePut(norm, answer);
  if (sourceCount) answer += " ［出典は長押し］";
  memLog(question, answer);
  moodByPersonality();
  nod(1);
  if (estimatedCostUsd() > SCV_MONTHLY_BUDGET_USD) {
    say(answer + " ［予算超過］");
  } else {
    say(answer);
  }
  speakReply(answer);
}

// 画面タップ=話す。少し待って声を録り、無音で自動確定。
void handleInteraction(bool withPhoto = false) {
  size_t samples = recordUtterance(true);
  if (samples < kSampleRate / 3) {
    // 声が入らなければ静かに待機へ戻す（会話とかぶるので反応は出さない）。
    poseReset();
    say("");
    return;
  }
  processSamples(samples, false, withPhoto);
}

}  // namespace
