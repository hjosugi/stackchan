#pragma once

namespace {

// ---- 会話 --------------------------------------------------------------------
// 本体の声（タップ・呼びかけ・名前なしの続き）と管理画面のテキストを、同じ返事の流れへ渡す。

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
  // as<String>() は null のとき「null」という文字を返す。文字でなければ空にする。
  answer = doc["choices"][0]["message"]["content"] | "";
  if (answer.isEmpty()) {
    // 考える分で上限に達したモデルなど。返事が空のまま悲しい顔だけにしない。
    showStatus("返事が空でした。もう一度話しかけてね。", TFT_RED);
    return false;
  }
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
bool processText(String question, String speaker, bool remote, bool identifyFace = false, bool* deferred = nullptr) {
  noteActivity();
  behaviorTick(false);
  lastAnswerCached = false;
  lastInputTokens = lastCachedTokens = lastOutputTokens = 0;
  stripWakeName(question);
  if (question.isEmpty()) { say("うん、なあに？"); return true; }
  if (queueAgent(question, remote, deferred)) return true;
  if (timerConversation(question)) return true;
  if (cloudFaceCommand(question)) return true;
  // 短い挨拶は、顔照合の通信を待たずにその場で返す。
  if (identifyFace && speaker.isEmpty() && isGreeting(question)) return assistantReply(question, speaker);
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

// 呼ばれた（またはタップで話した）後、名前なしで答える間。loop だけが読み書きする。
scv_behavior::Follow voiceFollow;

void followStart() {
  if (!scv_behavior::transcribeAmbient(behaviorSnapshot())) {
    voiceFollow.active = false;
    return;
  }
  voiceFollow = scv_behavior::followStarted(millis());
  Serial.println("SCV_FOLLOW start");
}

// 返事をした。応答継続の待ち時間はここから数える。
void followReplied() {
  if (voiceFollow.active) voiceFollow.repliedAt = millis();
}

// 呼び名の検出だけでは成功にしない。PCに預けた依頼は返事または時間切れの時点で数える。
void answerVoiceText(const String& question, const String& speaker) {
  bool deferred = false;
  const bool answered = processText(question, speaker, false, true, &deferred);
  if (answered) followReplied();
  if (!deferred) recordListening(answered ? ListeningOutcome::Replied : ListeningOutcome::ReplyError);
}

// 録音した言葉に答える。タップの後と「ハイ、スタックチャン」の後に話した言葉。
void answerRecording(size_t samples, const String& speaker) {
  loopStage = "transcribe";
  moodThinking();
  say("聞き取り中…");
  String question;
  bool received = false;
  if (!transcribeRecording(samples, question, &received)) {
    recordListening(received ? ListeningOutcome::Empty : ListeningOutcome::Error);
    if (received) say("声は聞こえたよ。もう一度話してね。");
    else if (speechBacking == "聞き取り中…") say("音声認識に失敗したよ。");
    moodSad();
    return;
  }
  loopStage = "reply";
  answerVoiceText(question, speaker);
}

// 呼ばれていないときに聞こえた話し声。先頭が呼び名のときと、名前なしで答える間だけ答える。
void answerHeard(size_t samples, String speaker) {
  // 文字起こしに数秒かかるので、話し終えた時点で名前なしで答える間だったかを決める
  const bool follow = scv_behavior::following(voiceFollow, behaviorSnapshot(), millis());
  String question;
  // 返事やタッチの吹き出しは消さず、聞き取りの待ち時間を見えるようにする。
  const bool showProgress = !speechExpires;
  if (showProgress) say("聞き取り中…");
  // 直前に管理画面から合図待ちへ切り替わった場合も、切り出し済みの周囲の声を送らない。
  const uint32_t started = millis();
  bool received = false;
  const bool allowed = scv_behavior::transcribeAmbient(behaviorSnapshot());
  const bool recognized = allowed && transcribeRecording(samples, question, &received);
  const uint32_t elapsed = millis() - started;
  if (showProgress && speechBacking == "聞き取り中…") say("");
  if (!allowed || !scv_behavior::transcribeAmbient(behaviorSnapshot())) return;
  if (!recognized) {
    recordListening(received ? ListeningOutcome::Empty : ListeningOutcome::Error);
    listeningReport.finish(received ? "empty" : "error", elapsed);
    if (received && follow && showProgress) say("もう一度話してね。");
    return;
  }
  loopStage = "reply";
  const bool called = stripWakeName(question);
  listeningReport.finish(called ? "called" : follow ? "follow" : "no_name", elapsed);
  Serial.printf("SCV_STT called=%d follow=%d ms=%u\n", called ? 1 : 0, follow ? 1 : 0, unsigned(elapsed));
  if (!called && !follow) {
    recordListening(ListeningOutcome::NoName);
    return;
  }
  if (called) followStart();
  if (question.isEmpty()) {
    // 呼び名だけなら、顔照合の通信で次の一言を聞き逃さないようにすぐに聞き返す。
    noteActivity();
    behaviorTick(false);
    say(speaker.isEmpty() ? String("うん、なあに？") : speaker + "さん、なあに？");
    recordListening(ListeningOutcome::Replied);
    return;
  }
  answerVoiceText(question, speaker);
}

// 「ハイ、スタックチャン」と呼ばれた。続けて話した言葉を録って答える。
void answerCall() {
  noteActivity();
  behaviorTick(false);
  followStart();
  String speaker;
  loopStage = "record";
  const size_t samples = recordUtterance(speaker, 5000);
  if (samples < kMinSpeechSamples) {
    say("うん、なあに？");
    recordListening(ListeningOutcome::Replied);
    followReplied();  // 声を待った5秒ぶんを、名前なしで話せる時間から引かない
    return;
  }
  answerRecording(samples, speaker);
}

// 画面タップ=話す。少し待って声を録り、無音で自動確定。
void handleInteraction() {
  String speaker;
  loopStage = "record";
  const size_t samples = recordUtterance(speaker);
  if (samples < kMinSpeechSamples) {
    // 声が入らなければ静かに待機へ戻す（会話とかぶるので反応は出さない）。
    poseReset();
    say("");
    return;
  }
  followStart();
  answerRecording(samples, speaker);
}

// 呼びかけを聞く。loop から毎回呼ぶ。
// 本体の WakeNet が「ハイ、スタックチャン」を聞き取る。同じ音の流れで話し声も切り出し、話し終わったら
// 文字起こしして先頭の呼び名（「スタックチャン」だけでもよい）を探す。呼ばれた後は「呼ばれた後の会話」の
// 設定に従って、名前なしの話し声にも答える。モデルを読めないときも、声の切り出しは続ける。
void voiceTick() {
  const auto settings = behaviorSnapshot();
  if (!scv_features::has(scv_features::LiveVoice) || !scv_behavior::callListens(settings.voiceMode)) {
    voiceFollow.active = false;
    wakeWordRelease();
    return;
  }
  if (voiceFollow.active && !scv_behavior::following(voiceFollow, settings, millis())) {
    voiceFollow.active = false;
    Serial.println("SCV_FOLLOW end");
  }
  if (inMenu) {
    wakeWordRelease();
    return;
  }
  if (M5.Touch.getCount() > 0) return;
  const WakeEvent event = wakeWordListen(settings.wakeOnly);
  if (event == WakeEvent::Call && scv_behavior::callListens(behaviorSnapshot().voiceMode)) {
    loopStage = "answer";
    answerCall();
  } else if (event == WakeEvent::Speech) {
    loopStage = "transcribe";
    answerHeard(wakeSpeech.captured, wakeSpeech.speaker);
  }
}

}  // namespace
