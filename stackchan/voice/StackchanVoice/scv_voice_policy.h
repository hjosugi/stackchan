#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

// Network-free rules for OpenCode Go and the RapidAPI face lookup.
// The PC unit test compiles this header without Arduino.
namespace scv_voice {

// Bytes of a separator the speech recogniser may insert inside the name:
// ASCII space, ideographic space (U+3000), comma (U+3001) or middle dot (U+30FB).
inline size_t separatorBytes(const char* text) {
  const auto* p = reinterpret_cast<const uint8_t*>(text);
  if (p[0] == ' ') return 1;
  if (p[0] == 0xe3 && ((p[1] == 0x80 && (p[2] == 0x80 || p[2] == 0x81)) || (p[1] == 0x83 && p[2] == 0xbb)))
    return 3;
  return 0;
}

// Length in bytes of the leading wake name in `text`, ignoring separators in
// either string. Both strings are already folded (lower case, hiragana).
// Returns 0 when the text does not start with the name.
inline size_t wakePrefixBytes(const char* text, const char* name) {
  size_t t = 0, n = 0, matched = 0;
  const size_t textLength = strlen(text), nameLength = strlen(name);
  while (n < nameLength) {
    if (size_t skip = separatorBytes(name + n)) {
      n += skip;
      continue;
    }
    while (t < textLength) {
      const size_t skip = separatorBytes(text + t);
      if (!skip) break;
      t += skip;
    }
    if (t >= textLength || text[t] != name[n]) return 0;
    ++t;
    ++n;
    matched = t;
  }
  return matched;
}

// Some transcripts combine the Latin product name with a Japanese honorific.
// Keep the complete name mandatory, including during the calibration trial.
inline size_t namePrefixBytes(const char* text, const char* name) {
  if (size_t length = wakePrefixBytes(text, name)) return length;
  if (strcmp(name, "すたっくちゃん")) return 0;
  for (const char* alias : {"stack chan", "stackちゃん", "すたっくchan"})
    if (size_t length = wakePrefixBytes(text, alias)) return length;
  return 0;
}

// Bytes of a greeting said before the name ("はい、すたっくちゃん", "ねえ すたっくちゃん"),
// with the separators after it. `text` is already folded. 0 when there is none.
inline size_t greetingBytes(const char* text) {
  static const char* const kWords[] = {"はい", "ねえ", "ねぇ", "ねー", "おーい", "おい", "へい", "hey", "hi"};
  for (const char* word : kWords) {
    const size_t length = strlen(word);
    if (strncmp(text, word, length)) continue;
    size_t t = length;
    for (;;) {
      if (const size_t skip = separatorBytes(text + t)) {
        t += skip;
      } else if (text[t] == ',' || text[t] == '!') {
        ++t;
      } else if (!strncmp(text + t, "！", 3) || !strncmp(text + t, "，", 3)) {
        t += 3;
      } else {
        break;
      }
    }
    return t;
  }
  return 0;
}

// Bytes through the wake name at the start of `text`, also after a greeting.
// 0 when the text does not open with the name.
inline size_t callPrefixBytes(const char* text, const char* name) {
  if (const size_t length = namePrefixBytes(text, name)) return length;
  const size_t greeting = greetingBytes(text);
  if (!greeting) return 0;
  const size_t length = namePrefixBytes(text + greeting, name);
  return length ? greeting + length : 0;
}

// Bytes of the leading "ぱそこん" that sends a request to the PC's Codex.
// It counts only before a separator or at the end, so "ぱそこんのおすすめは？"
// stays an ordinary question. `text` is already folded (lower case, hiragana).
inline size_t pcRequestPrefixBytes(const char* text) {
  static const char kWord[] = "ぱそこん";
  const size_t length = sizeof(kWord) - 1;
  if (strncmp(text, kWord, length)) return 0;
  const char* rest = text + length;
  if (!*rest || *rest == ',' || separatorBytes(rest) || !strncmp(rest, "，", strlen("，"))) return length;
  return 0;
}

// Reasoning effort accepted by each OpenCode Go model the firmware offers.
// Low effort keeps a spoken reply near two seconds. nullptr: send no field.
inline const char* openCodeEffort(const char* model) {
  if (!strcmp(model, "deepseek-v4.1-flash") || !strcmp(model, "glm-5.3-flash") ||
      !strcmp(model, "gemini-4-argon"))
    return "low";
  if (!strcmp(model, "hy4-flash")) return "none";
  return nullptr;
}

// RapidAPI's free AI All-in-One plan has 50 credits a month. Every face call,
// failed ones included, uses 2. Keep enough for enrolling and deleting faces.
constexpr int32_t kFaceCallCredits = 2;
constexpr int32_t kFaceReserveCredits = 6;
// When RapidAPI omits its credits header, count searches instead: what the
// free plan allows after the reserve, (50 - 6) / 2.
constexpr uint32_t kFaceMonthlySearchCap = (50 - kFaceReserveCredits) / kFaceCallCredits;
constexpr uint32_t kFaceRememberMs = 10 * 60 * 1000;
constexpr double kFaceMinSimilarity = 90.0;
constexpr size_t kFaceMaxPeople = 8;

// credits < 0 means the provider has not reported the quota yet.
inline bool faceSearchAllowed(int32_t credits, uint32_t searchesThisMonth) {
  if (searchesThisMonth >= kFaceMonthlySearchCap) return false;
  return credits < 0 || credits >= kFaceReserveCredits + kFaceCallCredits;
}
inline bool faceCallAllowed(int32_t credits) { return credits < 0 || credits >= kFaceCallCredits; }

inline bool faceStillKnown(uint32_t now, uint32_t identifiedAt, bool known) {
  return known && now - identifiedAt < kFaceRememberMs;
}

}  // namespace scv_voice
