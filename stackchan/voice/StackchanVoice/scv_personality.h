#pragma once

namespace {

// ---- 個性・感性 ------------------------------------------------------------------
// きぶん・テンション・こうきしんは scv_memory.h の brain にあり、会話の報酬（相手の反応）と
// 記憶の新しさで本体が自分で更新する。時間がたつと落ち着く（scv_memory::rest）。

// 相手の言葉のごく簡単な極性。LLM が反応を判定しなかったときの報酬の代わりに使う。
int sentimentOf(const String& t) {
  static const char* const kPos[] = {"すき",   "ありがと", "うれし", "たのし",
                                     "かわいい", "すごい",  "いいね", "だいすき"};
  static const char* const kNeg[] = {"きらい", "やめて", "つまらん", "うざい",
                                     "こわい", "かなし", "だめ",   "いや"};
  int s = 0;
  for (auto w : kPos)
    if (t.indexOf(w) >= 0) s++;
  for (auto w : kNeg)
    if (t.indexOf(w) >= 0) s--;
  return s;
}

void learnFromUtterance(const String& q) {
  std::lock_guard<std::mutex> guard(memoryMutex);
  utteranceSentiment = sentimentOf(q) > 0 ? 1 : sentimentOf(q) < 0 ? -1 : 0;
}

String moodLabel() {
  std::lock_guard<std::mutex> guard(memoryMutex);
  if (brain.mood > 0.4f) return "ごきげん";
  if (brain.mood < -0.4f) return "ちょっと ふきげん";
  return "ふつう";
}
String energyLabel() {
  std::lock_guard<std::mutex> guard(memoryMutex);
  if (brain.energy > 0.6f) return "げんき";
  if (brain.energy < 0.3f) return "のんびり";
  return "ふつう";
}
String curiosityLabel() {
  std::lock_guard<std::mutex> guard(memoryMutex);
  if (brain.curiosity > 0.65f) return "いろいろ しりたい";
  if (brain.curiosity < 0.35f) return "おちついている";
  return "ふつう";
}

// 個性に応じた「答えるときの表情」。
void moodByPersonality() {
  float mood;
  {
    std::lock_guard<std::mutex> guard(memoryMutex);
    mood = brain.mood;
  }
  if (mood > 0.3f) {
    moodHappy();
  } else if (mood < -0.3f) {
    emote(Expression::Doubt, 6, 0.2f, -0.3f);
  } else {
    emote(Expression::Neutral, 2, 0.0f, 0.2f, 1.02f);
  }
}

}  // namespace
