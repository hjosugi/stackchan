#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// StackChan's long-term memory: what to keep, how strongly, when to forget, and how
// StackChan's own parameters change with reward. Arduino-free: the PC unit test
// compiles this header. Times are Unix seconds; 0 means the clock is not set yet.
//
// The rules follow how animals remember:
// - Forgetting curve. Recall strength R = exp(-elapsed / stability).
// - Spacing effect. Each recall raises stability, most when R was already low.
// - Salience. Emotion, novelty (unlike anything stored) and surprise (reward
//   prediction error) make a memory important when it is stored.
// - Reward learning. delta = reward - expected. Memories used in a reply that was
//   well received gain liking; the weights that decide importance learn from delta.
// - Consolidation. While asleep, near-duplicates merge and faded minor memories go.
// - Homeostasis. Mood and energy drift back toward a resting state.
namespace scv_memory {

constexpr size_t Capacity = 8192;  // fixed slots in the 9 MB memory area
constexpr size_t Dim = 128;        // hashed character n-gram vector
constexpr double OrganizeAt = 0.75;
constexpr double OrganizeTo = 0.60;
constexpr float Day = 86400.0f;
constexpr float MaxStability = 400.0f * Day;
constexpr float PinnedStability = 1.0e9f;  // asked to remember: kept until deleted
constexpr float DuplicateSimilarity = 0.92f;
constexpr size_t KindCount = 5;

// Fact/Habit/Preference/Event quote the person; Feeling is StackChan's own.
enum class Kind : uint8_t { Fact = 0, Habit = 1, Preference = 2, Event = 3, Feeling = 4 };
inline Kind kindFromName(const std::string& name) {
  if (name == "habit") return Kind::Habit;
  if (name == "preference") return Kind::Preference;
  if (name == "event") return Kind::Event;
  if (name == "feeling") return Kind::Feeling;
  return Kind::Fact;
}
inline const char* kindName(uint8_t kind) {
  static const char* const names[KindCount] = {"fact", "habit", "preference", "event", "feeling"};
  return kind < KindCount ? names[kind] : "fact";
}

using Vec = std::array<int8_t, Dim>;

struct Meta {
  uint32_t id = 0;  // 0: empty slot
  uint32_t created = 0, recalled = 0;
  float stability = Day;  // seconds until recall strength falls to 1/e
  float importance = 0.3f;
  float valence = 0;  // -1..1 feeling attached to the memory
  float liking = 0;   // -1..1 learned value of talking about it
  uint16_t recalls = 0;
  uint8_t kind = 0;
  uint8_t pinned = 0;
  uint8_t cues[3] = {0, 0, 0};  // emotion, novelty, surprise when stored (x255)
  Vec vec{};
};

// Parameters StackChan updates by itself. Saved as one small blob.
struct Brain {
  uint32_t version = 1;
  float mood = 0, energy = 0.5f, curiosity = 0.5f;
  float expected = 0;       // running estimate of reward
  float volatility = 0.2f;  // running mean |delta|: a changing world means learning faster
  float weights[3] = {0.35f, 0.25f, 0.25f};  // emotion, novelty, surprise -> importance
  float kindBias[KindCount] = {0.20f, 0.25f, 0.30f, 0.15f, 0.10f};
  uint32_t rested = 0;  // last homeostasis step
  uint32_t rewards = 0;
};

inline float clampf(float value, float low, float high) { return value < low ? low : value > high ? high : value; }

// ---- text --------------------------------------------------------------------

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
inline bool mentionsSecret(const std::string& text) {
  const std::string lower = normalized(text);
  for (const char* secret : {"password", "api_key", "apikey", "apiキー", "token", "パスワード", "暗証番号",
                             "秘密鍵", "クレジット"})
    if (lower.find(secret) != std::string::npos) return true;
  return false;
}
// A memory about the person must be their own words, copied from this message.
inline bool acceptableQuote(const std::string& question, const std::string& quote) {
  if (quote.size() < 3 || quote.size() > 180 || question.find(quote) == std::string::npos ||
      quote.find('?') != std::string::npos || quote.find("？") != std::string::npos)
    return false;
  return !mentionsSecret(quote);
}
// StackChan's own feeling note: short, and never a secret.
inline bool acceptableFeeling(const std::string& note) {
  return note.size() >= 3 && note.size() <= 120 && !mentionsSecret(note);
}

// UTF-8 code points, katakana folded to hiragana, ASCII lower-cased, separators dropped.
inline std::vector<uint32_t> codepoints(const std::string& text) {
  std::vector<uint32_t> out;
  for (size_t i = 0; i < text.size();) {
    const auto c = static_cast<unsigned char>(text[i]);
    uint32_t cp = c;
    size_t length = 1;
    if (c >= 0xf0 && i + 3 < text.size()) {
      cp = ((c & 7u) << 18) | ((text[i + 1] & 63u) << 12) | ((text[i + 2] & 63u) << 6) | (text[i + 3] & 63u);
      length = 4;
    } else if (c >= 0xe0 && i + 2 < text.size()) {
      cp = ((c & 15u) << 12) | ((text[i + 1] & 63u) << 6) | (text[i + 2] & 63u);
      length = 3;
    } else if (c >= 0xc0 && i + 1 < text.size()) {
      cp = ((c & 31u) << 6) | (text[i + 1] & 63u);
      length = 2;
    }
    i += length;
    if (cp >= 'A' && cp <= 'Z') cp += 32;
    if (cp >= 0x30a1 && cp <= 0x30f6) cp -= 0x60;  // katakana -> hiragana
    const bool separator = cp <= ' ' || (cp < 0x80 && !((cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z'))) ||
                           (cp >= 0x3000 && cp <= 0x303f) || (cp >= 0xff01 && cp <= 0xff0f) || cp == 0x30fb ||
                           cp == 0xff1f || cp == 0xff01;
    if (!separator) out.push_back(cp);
  }
  return out;
}

inline uint32_t mix(uint32_t hash, uint32_t value) {
  for (int i = 0; i < 4; ++i) {
    hash ^= (value >> (8 * i)) & 0xffu;
    hash *= 16777619u;
  }
  return hash;
}

// Feature hashing of character 1-, 2- and 3-grams, L2-normalised, as int8.
// Japanese has no spaces, so overlapping characters stand in for words.
inline Vec embed(const std::string& text) {
  float sum[Dim] = {};
  const auto cps = codepoints(text);
  auto add = [&](uint32_t hash, float weight) { sum[hash % Dim] += (hash & 0x80000000u) ? -weight : weight; };
  for (size_t i = 0; i < cps.size(); ++i) {
    add(mix(mix(2166136261u, 1), cps[i]), 0.5f);
    if (i + 1 < cps.size()) add(mix(mix(mix(2166136261u, 2), cps[i]), cps[i + 1]), 1.0f);
    if (i + 2 < cps.size()) add(mix(mix(mix(mix(2166136261u, 3), cps[i]), cps[i + 1]), cps[i + 2]), 0.7f);
  }
  float norm = 0;
  for (float value : sum) norm += value * value;
  Vec out{};
  if (norm <= 0) return out;
  norm = std::sqrt(norm);
  for (size_t i = 0; i < Dim; ++i) out[i] = static_cast<int8_t>(std::lround(clampf(sum[i] / norm, -1, 1) * 127));
  return out;
}
inline float similarity(const Vec& a, const Vec& b) {
  int32_t dot = 0;
  for (size_t i = 0; i < Dim; ++i) dot += int32_t(a[i]) * b[i];
  return dot / (127.0f * 127.0f);
}

// ---- remembering and forgetting ------------------------------------------------

inline float learningRate(const Brain& brain) { return clampf(0.05f + 0.6f * brain.volatility, 0.05f, 0.35f); }

inline float retrievability(const Meta& m, uint32_t now) {
  if (m.pinned || !now || !m.recalled || now <= m.recalled) return 1;
  return std::exp(-float(now - m.recalled) / m.stability);
}

inline float encodeImportance(const Brain& brain, Kind kind, float emotion, float novelty, float surprise) {
  const auto k = static_cast<size_t>(kind) < KindCount ? static_cast<size_t>(kind) : 0;
  return clampf(brain.kindBias[k] + brain.weights[0] * emotion + brain.weights[1] * novelty +
                    brain.weights[2] * surprise,
                0.05f, 1);
}
// About 2 days for a passing remark, 2 weeks for something that mattered.
inline float initialStability(float importance) { return Day * (1 + 13 * importance * importance); }

// Recalling strengthens a memory, most when it had nearly faded.
inline void recall(Meta& m, uint32_t now) {
  if (!m.pinned) {
    const float r = retrievability(m, now);
    const float growth = 1 + (0.3f + 2.0f * (1 - r)) * (0.5f + m.importance);
    m.stability = std::min(m.stability * growth, MaxStability);
  }
  if (now) m.recalled = now;
  if (m.recalls < 0xffff) ++m.recalls;
}

// Cue-dependent recall: a faded memory can still come back if the cue fits well.
inline float retrievalScore(const Meta& m, float match, uint32_t now) {
  if (!m.id) return -1;
  return match * (0.4f + 0.6f * retrievability(m, now)) * (0.7f + 0.3f * m.importance) * (1 + 0.2f * m.liking) +
         (m.pinned ? 0.05f : 0);
}

// What is worth keeping when space runs short.
inline float retentionValue(const Meta& m, uint32_t now) {
  if (m.pinned) return 1.0e9f;
  return retrievability(m, now) * (0.3f + m.importance) * (1 + std::log1p(float(m.recalls))) +
         0.3f * std::max(m.liking, 0.0f);
}
// Faded and minor: forgotten during sleep even when there is space.
inline bool forgettable(const Meta& m, uint32_t now) {
  return m.id && !m.pinned && m.importance < 0.5f && retrievability(m, now) < 0.02f;
}

// ---- reward and the self -----------------------------------------------------

// The person's reaction to the last reply (-1..1). Returns the prediction error.
inline float rewardUpdate(Brain& brain, float reward) {
  reward = clampf(reward, -1, 1);
  const float delta = reward - brain.expected;
  brain.expected += 0.1f * delta;
  brain.volatility = 0.9f * brain.volatility + 0.1f * std::fabs(delta);
  brain.mood = clampf(brain.mood * 0.9f + 0.35f * delta + 0.1f * reward, -1, 1);
  brain.energy = clampf(brain.energy + 0.15f * std::fabs(delta) - 0.02f, 0, 1);
  ++brain.rewards;
  return delta;
}

// Credit the memories used in the reply, and learn which cues predict useful memories.
inline void reinforce(Brain& brain, Meta& m, float delta) {
  const float rate = learningRate(brain);
  m.liking = clampf(m.liking + rate * delta, -1, 1);
  if (m.pinned) return;
  for (int i = 0; i < 3; ++i)
    brain.weights[i] = clampf(brain.weights[i] + 0.05f * rate * delta * (m.cues[i] / 255.0f), 0.05f, 0.6f);
  if (m.kind < KindCount) brain.kindBias[m.kind] = clampf(brain.kindBias[m.kind] + 0.03f * rate * delta, 0.05f, 0.6f);
}

inline void noticeNovelty(Brain& brain, float novelty) {
  brain.curiosity = clampf(brain.curiosity + 0.05f * (novelty - 0.4f), 0, 1);
}

// Mood and energy settle within hours; curiosity, the temperament, over days.
inline void rest(Brain& brain, uint32_t now) {
  if (!now) return;
  if (brain.rested && now > brain.rested) {
    const float hours = (now - brain.rested) / 3600.0f;
    brain.mood *= std::exp(-hours / 6);
    brain.energy = 0.5f + (brain.energy - 0.5f) * std::exp(-hours / 8);
    brain.curiosity = 0.5f + (brain.curiosity - 0.5f) * std::exp(-hours / 72);
  }
  brain.rested = now;
}

inline bool validBrain(const Brain& brain) {
  auto finite = [](float v) { return std::isfinite(v); };
  if (brain.version != 1 || !finite(brain.mood) || !finite(brain.energy) || !finite(brain.curiosity) ||
      !finite(brain.expected) || !finite(brain.volatility))
    return false;
  for (float w : brain.weights)
    if (!finite(w) || w < 0 || w > 1) return false;
  for (float b : brain.kindBias)
    if (!finite(b) || b < 0 || b > 1) return false;
  return true;
}

// ---- the index -----------------------------------------------------------------

// Slot bookkeeping over a fixed array (PSRAM on the device, a vector in tests).
// Text lives with the slot on flash; the index holds what recall needs.
class Index {
 public:
  Meta* slots = nullptr;
  size_t capacity = 0, count = 0;
  uint32_t nextId = 1;

  void attach(Meta* storage, size_t size) {
    slots = storage;
    capacity = size;
    count = 0;
    for (size_t i = 0; i < capacity; ++i)
      if (slots[i].id) {
        ++count;
        nextId = std::max(nextId, slots[i].id + 1);
      }
  }
  double usage() const { return capacity ? double(count) / capacity : 1; }
  bool full() const { return count >= capacity; }
  long freeSlot() const {
    for (size_t i = 0; i < capacity; ++i)
      if (!slots[i].id) return long(i);
    return -1;
  }
  long find(uint32_t id) const {
    for (size_t i = 0; i < capacity; ++i)
      if (id && slots[i].id == id) return long(i);
    return -1;
  }
  // Most similar memory of the same kind, and how similar it is.
  long nearest(const Vec& v, uint8_t kind, float* best = nullptr) const {
    long index = -1;
    float top = -2;
    for (size_t i = 0; i < capacity; ++i) {
      if (!slots[i].id || slots[i].kind != kind) continue;
      const float s = similarity(v, slots[i].vec);
      if (s > top) top = s, index = long(i);
    }
    if (best) *best = index < 0 ? 0 : top;
    return index;
  }
  // Novelty of a new memory: 1 for unlike anything stored.
  float novelty(const Vec& v) const {
    float top = 0;
    for (size_t i = 0; i < capacity; ++i)
      if (slots[i].id) top = std::max(top, similarity(v, slots[i].vec));
    return clampf(1 - top, 0, 1);
  }
  // Indices of the best matches for a cue, best first.
  std::vector<size_t> match(const Vec& cue, uint32_t now, size_t limit, float minSimilarity) const {
    std::vector<std::pair<float, size_t>> scored;
    for (size_t i = 0; i < capacity; ++i) {
      if (!slots[i].id) continue;
      const float s = similarity(cue, slots[i].vec);
      if (s >= minSimilarity) scored.push_back({retrievalScore(slots[i], s, now), i});
    }
    const size_t keep = std::min(limit, scored.size());
    std::partial_sort(scored.begin(), scored.begin() + keep, scored.end(),
                      [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<size_t> out;
    for (size_t i = 0; i < keep; ++i) out.push_back(scored[i].second);
    return out;
  }
  // Slots to free to get down to `target` entries, least worth keeping first. Pinned stay.
  std::vector<size_t> pruneTo(size_t target, uint32_t now) const {
    std::vector<std::pair<float, size_t>> candidates;
    for (size_t i = 0; i < capacity; ++i)
      if (slots[i].id && !slots[i].pinned) candidates.push_back({retentionValue(slots[i], now), i});
    std::sort(candidates.begin(), candidates.end());
    std::vector<size_t> out;
    for (size_t i = 0; i < candidates.size() && count > target + out.size(); ++i) out.push_back(candidates[i].second);
    return out;
  }
  // Pairs (keep, drop) of near-duplicates of the same kind; the newer one is kept.
  // Only memories stored since `since` are compared with the rest, so sleep stays short.
  std::vector<std::pair<size_t, size_t>> duplicates(uint32_t since) const {
    std::vector<std::pair<size_t, size_t>> out;
    if (!since) return out;
    std::vector<bool> dropped(capacity, false);
    for (size_t j = 0; j < capacity; ++j) {
      if (!slots[j].id || dropped[j] || slots[j].created < since) continue;
      for (size_t i = 0; i < capacity; ++i) {
        if (i == j || !slots[i].id || dropped[i] || slots[i].kind != slots[j].kind) continue;
        if (similarity(slots[i].vec, slots[j].vec) < DuplicateSimilarity) continue;
        const bool newer = slots[j].created > slots[i].created || (slots[j].created == slots[i].created && j > i);
        const size_t keep = newer ? j : i, drop = newer ? i : j;
        out.push_back({keep, drop});
        dropped[drop] = true;
        if (drop == j) break;
      }
    }
    return out;
  }
};

// Fold `drop` into `keep` (both near-duplicates): the stronger trace survives.
inline void merge(Meta& keep, const Meta& drop) {
  keep.stability = std::max(keep.stability, drop.stability);
  keep.importance = std::max(keep.importance, drop.importance);
  keep.recalls = static_cast<uint16_t>(std::min<uint32_t>(0xffff, uint32_t(keep.recalls) + drop.recalls));
  keep.liking = clampf(keep.liking + drop.liking * 0.5f, -1, 1);
  keep.valence = (keep.valence + drop.valence) / 2;
  keep.recalled = std::max(keep.recalled, drop.recalled);
  keep.pinned |= drop.pinned;
  if (keep.pinned) keep.stability = PinnedStability;
}

}  // namespace scv_memory
