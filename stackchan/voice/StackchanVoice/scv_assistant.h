#pragma once
#include <mutex>

namespace {
std::mutex assistantMutex;
String assistantName = "スタックちゃん", recognizedSpeaker;
uint32_t speakerSeen = 0;
bool assistantDirty = false, assistantSaveError = false;

bool validLabel(const String& value) {
  if (value.isEmpty() || value.length() > 64) return false;
  for (size_t i = 0; i < value.length(); ++i) {
    const uint8_t ch = value[i];
    if (ch < 128 && !(isalnum(ch) || ch == ' ' || ch == '-' || ch == '_')) return false;
  }
  return true;
}
String robotName() {
  std::lock_guard<std::mutex> guard(assistantMutex);
  return assistantName;
}
String speakerNow() {
  std::lock_guard<std::mutex> guard(assistantMutex);
  return millis() - speakerSeen < 4000 ? recognizedSpeaker : String();
}
void assistantTick() {
  std::lock_guard<std::mutex> guard(assistantMutex);
  if (!assistantDirty) return;
  assistantSaveError = !prefs.putString("robot_name", assistantName);
  assistantDirty = false;
}
void assistantJson(JsonObject out) {
  std::lock_guard<std::mutex> guard(assistantMutex);
  out["name"] = assistantName;
  out["save_state"] = assistantDirty ? "pending" : assistantSaveError ? "error" : "saved";
}

// Fold the common katakana range into hiragana; both use three UTF-8 bytes.
// Preserve byte offsets to remove just the spoken name from the original text.
String foldReading(String text) {
  text.toLowerCase();
  for (size_t i = 0; i + 2 < text.length(); ++i) {
    const auto a = uint8_t(text[i]), b = uint8_t(text[i+1]), c = uint8_t(text[i+2]);
    if (a != 0xe3 || (b != 0x82 && b != 0x83) || (c & 0xc0) != 0x80) continue;
    unsigned cp = ((a & 15) << 12) | ((b & 63) << 6) | (c & 63);
    if (cp < 0x30a1 || cp > 0x30f6) continue;
    cp -= 0x60;
    text.setCharAt(i + 1, char(0x80 | ((cp >> 6) & 63)));
    text.setCharAt(i + 2, char(0x80 | (cp & 63)));
    i += 2;
  }
  return text;
}
void trimSpeech(String& text) {
  text.trim();
  // 文字起こしモデルが付けることのある括弧・引用符も外す。
  for (const char* mark : {"、", "。", "！", "？", ",", ".", "!", "?", "「", "」", "『", "』", "\""}) {
    while (text.startsWith(mark)) text.remove(0, strlen(mark));
    while (text.endsWith(mark)) text.remove(text.length() - strlen(mark));
  }
  text.trim();
}
bool stripWakeName(String& text) {
  trimSpeech(text);
  const String folded = foldReading(text);
  const String name = foldReading(robotName());
  // Speech recognisers split the name ("スタック ちゃん"); match it across separators.
  size_t length = scv_voice::callPrefixBytes(folded.c_str(), name.c_str());
  if (!length && name == "すたっくちゃん") length = scv_voice::callPrefixBytes(folded.c_str(), "stack chan");
  if (!length) return false;
  text.remove(0, length);
  trimSpeech(text);
  return true;
}
bool isGreeting(const String& text) {
  return text == "おはよう" || text == "おはようございます" || text == "こんにちは" || text == "こんばんは";
}
bool assistantReply(String text, const String& speaker) {
  trimSpeech(text);
  String address = speaker.isEmpty() ? String() : speaker + "さん、";
  if (isGreeting(text)) { say(address + text + "！"); return true; }
  if (text == "わたしのなまえは" || text == "私の名前は" || text == "私は誰" || text == "わたしはだれ") {
    say(speaker.isEmpty() ? String("いまは、だれか わからないよ。") : speaker + "さんだね。");
    return true;
  }
  if (text == "あなたの名前は" || text == "きみのなまえは" || text == "名前を教えて") {
    say(robotName() + "だよ。");
    return true;
  }
  if (text == "今何時" || text == "いまなんじ" || text == "今日は何日" || text == "きょうはなんにち") {
    struct tm now;
    if (!getLocalTime(&now, 50)) { say("まだ時計を合わせているよ。"); return true; }
    char buf[40];
    strftime(buf, sizeof(buf), (text == "今何時" || text == "いまなんじ") ? "%H時%M分だよ。" : "%m月%d日だよ。", &now);
    say(address + buf);
    return true;
  }
  return false;
}
} // namespace
