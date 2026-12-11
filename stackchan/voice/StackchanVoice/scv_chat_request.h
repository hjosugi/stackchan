#pragma once
#include <memory>
namespace {
struct ChatRequest {
  std::unique_ptr<char, void (*)(void*)> body{nullptr, free};
  size_t size = 0;
  String cacheKey;
  bool learning = false;
};
bool buildChatRequest(const String& question, const Endpoint& ep, bool hasSpeaker, ChatRequest& request) {
  ScvJsonDocument req;
  req["model"] = ep.model;
  req["stream"] = false;
  const bool openai = isOpenAiChat(ep);
  const bool terra = openai && strcmp(ep.model, "gpt-6.1-terra") == 0;
  const bool go = isOpenCodeGo(ep);
  // Go models count their short reasoning in completion tokens.
  req[openai ? "max_completion_tokens" : "max_tokens"] = go ? 1024 : 512;
  if (openai) {
    req["store"] = false;
    req["reasoning_effort"] = "low";
  }
  if (terra) req["reasoning_effort"] = "none";
  if (go) {
    if (const char* effort = scv_voice::openCodeEffort(ep.model)) req["reasoning_effort"] = effort;
    else req["reasoning_effort"] = "low";
  }
  JsonArray msgs = req["messages"].to<JsonArray>();
  JsonObject sys = msgs.add<JsonObject>();
  const char* instructionRole = terra ? "developer" : "system";
  sys["role"] = instructionRole;
  String sysText =
      "あなたはStackChanという小さな卓上ロボットです。げんきで すこし おっちょこちょい、"
      "あいてを おうえんする やさしい せいかく。かんじを つかわず、カタカナと ひらがなだけで、"
      "3ぶんいないで みじかく こたえてね。えもじは がめんに でないので つかわないでね。";
  sysText += " 自分の呼び名は「" + robotName() + "」。";
  request.learning = memoryLearning();
  if (request.learning) {
    sysText += learningInstruction();
    req["response_format"]["type"] = "json_object";
  }
  String mem = scv_features::has(scv_features::Memory) ? memContext(question) : String();
  String mood = String("いまの きぶん: ") + moodLabel() + "。テンション: " + energyLabel() + "。こうきしん: " +
                curiosityLabel() + "。きぶんを へんじに そっと にじませてね。";
  if (hasSpeaker) mood += " いま登録した人が一人いるよ。自然に呼びかけるときだけ名前を [[listener]] と書いてね。";
  else mood += " 今の相手の名前は不明。名前は推測せず、呼びかけの記号も使わないでね。";
  if (scv_features::has(scv_features::PromptCache)) {
    sys["content"] = sysText;  // Keep the stable prefix before changing context.
    if (mem.length()) {
      JsonObject facts = msgs.add<JsonObject>();
      facts["role"] = instructionRole;
      facts["content"] = mem;
    }
    appendConversation(msgs);
    JsonObject feeling = msgs.add<JsonObject>();
    feeling["role"] = instructionRole;
    feeling["content"] = mood;
  } else {
    sys["content"] = sysText + "\n" + mem + "\n" + mood;
    appendConversation(msgs);
  }
  JsonObject um = msgs.add<JsonObject>();
  um["role"] = "user";
  um["content"] = question;

  request.size = measureJson(req);
  request.body.reset(static_cast<char*>(ps_malloc(request.size + 1)));
  if (!request.body) return false;
  serializeJson(req, request.body.get(), request.size + 1);
  // Full request + endpoint: never reuse a question-only answer in another context.
  request.cacheKey = String("response-v3|") + buildUrl(ep) + "|" +
                     cacheDigestBytes(reinterpret_cast<const uint8_t*>(request.body.get()), request.size);
  return true;
}
}  // namespace
