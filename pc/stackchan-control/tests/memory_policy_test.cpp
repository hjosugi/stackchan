#include <cassert>
#include <vector>
#include "../../../stackchan/voice/StackchanVoice/scv_memory_policy.h"

int main() {
  using namespace scv_memory;

  // Quotes about the person must be their own words; secrets are never kept.
  assert(acceptableQuote("私は緑茶が好きです。", "緑茶が好き"));
  assert(!acceptableQuote("私は緑茶が好きです。", "コーヒーが好き"));
  assert(!acceptableQuote("緑茶が好き？", "緑茶が好き？"));
  assert(!acceptableQuote("API KEYはabcです", "API KEYはabc"));
  assert(!acceptableQuote("暗証番号は1234です", "暗証番号は1234"));
  assert(!acceptableQuote("こんにちは", ""));
  assert(acceptableFeeling("ほめられて うれしかった") && !acceptableFeeling("パスワードを おぼえた"));
  assert(validKey("drink") && !validKey("bad key") && !validKey(""));
  assert(kindFromName("habit") == Kind::Habit && kindFromName("unknown") == Kind::Fact);

  // Vectors: katakana and hiragana, spacing and punctuation do not matter; topics do.
  const Vec tea = embed("緑茶が好き");
  assert(similarity(tea, embed("りょく茶が すき")) < similarity(tea, embed("緑茶が 好き。")));
  assert(similarity(tea, embed("緑茶が 好き。")) > 0.98f);
  assert(similarity(embed("ラーメン"), embed("らーめん")) > 0.98f);
  assert(similarity(tea, embed("緑茶がとても好きです")) > 0.4f);
  assert(similarity(tea, embed("明日は雨が降る")) < 0.3f);
  assert(similarity(embed(""), tea) == 0);

  // Forgetting curve and spacing: recall strengthens, most when nearly forgotten.
  Brain brain;
  Meta m;
  m.id = 1;
  m.importance = encodeImportance(brain, Kind::Preference, 0.2f, 0.8f, 0.1f);
  m.stability = initialStability(m.importance);
  m.created = m.recalled = 1000;
  assert(retrievability(m, 1000) == 1 && retrievability(m, 0) == 1);
  const float later = retrievability(m, 1000 + uint32_t(m.stability));
  assert(later > 0.36f && later < 0.37f);
  Meta early = m, late = m;
  recall(early, 1000 + uint32_t(m.stability * 0.1f));
  recall(late, 1000 + uint32_t(m.stability * 2));
  assert(early.stability > m.stability && late.stability > early.stability && late.recalls == 1);
  Meta pinned = m;
  pinned.pinned = 1;
  pinned.stability = PinnedStability;
  assert(retrievability(pinned, 4000000000u) == 1 && !forgettable(pinned, 4000000000u));
  assert(initialStability(1) > 10 * Day && initialStability(0.1f) < 2 * Day);

  // Salience: emotional, novel or surprising things are stored more strongly.
  assert(encodeImportance(brain, Kind::Event, 0.9f, 0.9f, 0.9f) > encodeImportance(brain, Kind::Event, 0, 0, 0));

  // Reward prediction error moves mood, and repeated rewards stop surprising.
  float first = rewardUpdate(brain, 1);
  assert(first == 1 && brain.mood > 0 && brain.expected > 0);
  float delta = first;
  for (int i = 0; i < 40; ++i) delta = rewardUpdate(brain, 1);
  assert(delta > 0 && delta < first * 0.1f);
  assert(rewardUpdate(brain, -1) < -1.5f);
  const float before = brain.weights[0];
  Meta used = m;
  used.cues[0] = 255;
  reinforce(brain, used, 1);
  assert(used.liking > 0 && brain.weights[0] > before);
  reinforce(brain, used, -1);
  assert(brain.weights[0] < before + 0.05f);

  // Homeostasis: mood fades back toward neutral over hours.
  brain.mood = 1;
  brain.rested = 0;
  rest(brain, 100000);
  rest(brain, 100000 + 6 * 3600);
  assert(brain.mood > 0.35f && brain.mood < 0.38f);
  assert(validBrain(brain));
  Brain broken;
  broken.weights[1] = NAN;
  assert(!validBrain(broken));

  // Index: nearest, recall order, pruning keeps the valuable, duplicates merge.
  std::vector<Meta> storage(10);
  Index index;
  index.attach(storage.data(), storage.size());
  assert(index.count == 0 && index.freeSlot() == 0 && index.novelty(tea) == 1);
  const char* texts[] = {"緑茶が好き", "毎朝ジョギングする", "猫を飼っている", "ラーメンが好き", "緑茶が 好き。"};
  for (uint32_t i = 0; i < 5; ++i) {
    Meta& slot = storage[i];
    slot.id = index.nextId++;
    slot.kind = static_cast<uint8_t>(Kind::Preference);
    slot.vec = embed(texts[i]);
    slot.created = slot.recalled = 1000 + i;
    slot.importance = 0.3f;
    slot.stability = initialStability(slot.importance);
    ++index.count;
  }
  storage[2].kind = static_cast<uint8_t>(Kind::Fact);
  assert(index.novelty(embed("緑茶が好き")) < 0.02f && index.novelty(embed("宇宙旅行")) > 0.5f);
  float best = 0;
  assert(index.nearest(embed("ジョギングを毎朝"), static_cast<uint8_t>(Kind::Preference), &best) == 1 && best > 0.3f);
  auto hits = index.match(embed("好きな飲み物は緑茶"), 2000, 2, 0.1f);
  assert(!hits.empty() && (hits[0] == 0 || hits[0] == 4));
  assert(index.duplicates(0).empty());  // no clock: nothing to compare
  auto pairs = index.duplicates(1);
  assert(pairs.size() == 1 && pairs[0].first == 4 && pairs[0].second == 0);
  merge(storage[4], storage[0]);
  storage[0] = Meta{};
  --index.count;
  storage[3].pinned = 1;
  storage[1].recalls = 20;
  auto prune = index.pruneTo(2, 5000);
  assert(prune.size() == 2);
  for (size_t slot : prune) assert(slot != 3 && slot != 1);
  assert(index.find(storage[3].id) == 3 && index.find(999) == -1);

  // Faded minor memories are forgotten; important ones wait for capacity pressure.
  Meta minor = m;
  minor.importance = 0.2f;
  minor.stability = Day;
  assert(!forgettable(minor, minor.recalled + uint32_t(Day)) && forgettable(minor, minor.recalled + uint32_t(5 * Day)));
  minor.importance = 0.7f;
  assert(!forgettable(minor, minor.recalled + uint32_t(50 * Day)));
  assert(retentionValue(pinned, 1) > retentionValue(m, 1));
}
