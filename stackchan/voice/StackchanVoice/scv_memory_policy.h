#pragma once
#include <array>
#include <cstdint>
#include <string>

namespace scv_memory {
constexpr size_t Capacity = 8;
constexpr uint32_t RetentionSeconds = 60 * 86400;
struct Fact {
  uint32_t id = 0, updated = 0, mentions = 0;
  std::string key, text;
  bool manual = false;
};
enum class Result { Added, Updated, Duplicate, Full, Protected, Invalid };
inline std::string normalized(const std::string& text) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    unsigned char c = text[i];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
    if (text.compare(i, 3, "　") == 0) {
      i += 2;
      continue;
    }
    out += c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : char(c);
  }
  return out;
}
inline bool validKey(const std::string& key) {
  if (key.empty() || key.size() > 40) return false;
  for (char c : key)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ':' || c == '.'))
      return false;
  return true;
}
inline bool acceptableQuote(const std::string& question, const std::string& quote) {
  if (quote.size() < 3 || quote.size() > 180 || question.find(quote) == std::string::npos ||
      quote.find('?') != std::string::npos || quote.find("？") != std::string::npos)
    return false;
  const std::string lower = normalized(quote);
  for (const char* secret : {"password", "api_key", "apikey", "apiキー", "token", "パスワード", "暗証番号",
                             "秘密鍵", "クレジット"})
    if (lower.find(secret) != std::string::npos) return false;
  return true;
}
class Store {
 public:
  std::array<Fact, Capacity> facts{};
  size_t count = 0;
  uint32_t nextId = 1;
  bool remove(uint32_t id) {
    for (size_t i = 0; i < count; ++i)
      if (facts[i].id == id) {
        erase(i);
        return true;
      }
    return false;
  }
  size_t organize(uint32_t now) {
    size_t before = count;
    for (size_t i = 0; i < count;) {
      const auto& fact = facts[i];
      if (!fact.manual && fact.updated && now >= fact.updated && now - fact.updated >= RetentionSeconds)
        erase(i);
      else
        ++i;
    }
    for (size_t i = 0; i < count; ++i)
      for (size_t j = i + 1; j < count;) {
        if (normalized(facts[i].text) == normalized(facts[j].text)) {
          facts[i].manual |= facts[j].manual;
          if (facts[j].updated > facts[i].updated) facts[i].updated = facts[j].updated;
          facts[i].mentions += facts[j].mentions;
          erase(j);
        } else
          ++j;
      }
    return before - count;
  }
  Result remember(const std::string& key, const std::string& text, bool manual, uint32_t now) {
    if (!validKey(key) || text.empty() || text.size() > 240 || normalized(text).empty())
      return Result::Invalid;
    const auto norm = normalized(text);
    for (size_t i = 0; i < count; ++i)
      if (normalized(facts[i].text) == norm) {
        facts[i].manual |= manual;
        if (now) facts[i].updated = now;
        ++facts[i].mentions;
        return Result::Duplicate;
      }
    for (size_t i = 0; i < count; ++i)
      if (facts[i].key == key) {
        if (facts[i].manual && !manual) return Result::Protected;
        facts[i].text = text;
        facts[i].manual |= manual;
        if (now) facts[i].updated = now;
        ++facts[i].mentions;
        return Result::Updated;
      }
    if (count == Capacity) {
      size_t oldest = Capacity;
      for (size_t i = 0; i < count; ++i)
        if (!facts[i].manual && (oldest == Capacity || facts[i].updated < facts[oldest].updated)) oldest = i;
      if (oldest == Capacity) return Result::Full;
      erase(oldest);
    }
    facts[count++] = {nextId++, now, 1, key, text, manual};
    return Result::Added;
  }

 private:
  void erase(size_t index) {
    for (size_t i = index + 1; i < count; ++i) facts[i - 1] = facts[i];
    facts[--count] = {};
  }
};
}  // namespace scv_memory
