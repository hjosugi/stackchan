#pragma once
namespace {
constexpr size_t kConversationTurns = 4;
String conversationQuestions[kConversationTurns], conversationAnswers[kConversationTurns];
size_t conversationCount = 0;
std::mutex historyMutex;
bool lastAnswerCached = false;
uint32_t lastInputTokens = 0, lastCachedTokens = 0, lastOutputTokens = 0;

String chatClip(const String& text, size_t limit = 1600) {
  if (text.length() <= limit) return text;
  while (limit && (static_cast<uint8_t>(text[limit]) & 0xc0) == 0x80) --limit;
  return text.substring(0, limit) + "…";
}
void clearConversation() {
  std::lock_guard<std::mutex> guard(historyMutex);
  for (size_t i = 0; i < kConversationTurns; ++i) {
    conversationQuestions[i] = "";
    conversationAnswers[i] = "";
  }
  conversationCount = 0;
  prefs.remove("chat_v1");
  resetOpenCodeSession();
}
void loadConversation() {
  if (!scv_features::has(scv_features::History) || !behaviorSnapshot().historyMode) return;
  ScvJsonDocument doc;
  if (deserializeJson(doc, prefs.getString("chat_v1", "[]"))) return;
  for (JsonObject entry : doc.as<JsonArray>()) {
    if (conversationCount >= kConversationTurns) break;
    conversationQuestions[conversationCount] = entry["q"].as<String>();
    conversationAnswers[conversationCount++] = entry["a"].as<String>();
  }
}
void conversationJson(JsonObject out, unsigned index) {
  std::lock_guard<std::mutex> guard(historyMutex);
  out["count"] = conversationCount;
  out["index"] = index;
  if (index < conversationCount) {
    out["question"] = chatClip(conversationQuestions[index], 100);
    out["answer"] = chatClip(conversationAnswers[index], 240);
  }
}
void appendConversation(JsonArray messages) {
  if (!scv_features::has(scv_features::History)) return;
  std::lock_guard<std::mutex> guard(historyMutex);
  for (size_t i = 0; i < conversationCount; ++i) {
    JsonObject user = messages.add<JsonObject>();
    user["role"] = "user";
    user["content"] = conversationQuestions[i];
    JsonObject assistant = messages.add<JsonObject>();
    assistant["role"] = "assistant";
    assistant["content"] = conversationAnswers[i];
  }
}
void rememberConversation(const String& question, const String& answer) {
  if (!scv_features::has(scv_features::History)) return;
  std::lock_guard<std::mutex> guard(historyMutex);
  if (conversationCount == kConversationTurns) {
    for (size_t i = 1; i < kConversationTurns; ++i) {
      conversationQuestions[i - 1] = conversationQuestions[i];
      conversationAnswers[i - 1] = conversationAnswers[i];
    }
    --conversationCount;
  }
  conversationQuestions[conversationCount] = chatClip(question, 280);
  conversationAnswers[conversationCount++] = chatClip(answer, 600);
  if (behaviorSnapshot().historyMode) {
    ScvJsonDocument doc;
    JsonArray entries = doc.to<JsonArray>();
    for (size_t i = 0; i < conversationCount; ++i) {
      JsonObject entry = entries.add<JsonObject>();
      entry["q"] = chatClip(conversationQuestions[i], 280);
      entry["a"] = chatClip(conversationAnswers[i], 400);
    }
    String saved;
    serializeJson(doc, saved);
    prefs.putString("chat_v1", saved);
  }
}
}  // namespace
