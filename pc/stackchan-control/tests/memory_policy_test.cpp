#include <cassert>
#include "../../../stackchan/voice/StackchanVoice/scv_memory_policy.h"
int main() {
  using namespace scv_memory;
  Store store;
  assert(store.remember("drink", "緑茶が好き", false, 100) == Result::Added);
  const auto first = store.facts[0].id;
  assert(store.remember("different_key", "緑茶が 好き", false, 200) == Result::Duplicate);
  assert(store.count == 1 && store.facts[0].id == first && store.facts[0].mentions == 2);
  assert(store.remember("drink", "紅茶が好き", false, 300) == Result::Updated);
  assert(store.count == 1 && store.facts[0].text == "紅茶が好き");
  assert(store.remember("drink", "紅茶が好き", true, 400) == Result::Duplicate);
  assert(store.remember("drink", "コーヒーが好き", false, 500) == Result::Protected);
  assert(store.facts[0].manual && store.facts[0].text == "紅茶が好き");
  assert(store.organize(400 + RetentionSeconds + 1) == 0);
  for (unsigned i = 1; i < Capacity; ++i)
    store.remember("topic" + std::to_string(i), "内容" + std::to_string(i), false, 500 + i);
  assert(store.count == Capacity);
  const auto oldestAuto = store.facts[1].id;
  assert(store.remember("new", "別の好み", false, 1000) == Result::Added);
  assert(!store.remove(oldestAuto));
  assert(store.facts[0].id == first);
  assert(store.organize(1000 + RetentionSeconds) == Capacity - 1);
  assert(store.count == 1 && store.facts[0].manual);
  assert(store.remove(first) && store.count == 0 && !store.remove(first));
  for (unsigned i = 0; i < Capacity; ++i)
    store.remember("manual" + std::to_string(i), "頼んだ内容" + std::to_string(i), true, 100);
  assert(store.remember("new", "他の記憶", false, 200) == Result::Full);
  assert(store.remember("bad key", "内容", false, 100) == Result::Invalid);
  assert(store.remember("new", std::string(241, 'a'), false, 100) == Result::Invalid);
  assert(acceptableQuote("私は緑茶が好きです。", "緑茶が好き"));
  assert(!acceptableQuote("私は緑茶が好きです。", "コーヒーが好き"));
  assert(!acceptableQuote("緑茶が好き？", "緑茶が好き？"));
  assert(!acceptableQuote("API KEYはabcです", "API KEYはabc"));
  assert(!acceptableQuote("暗証番号は1234です", "暗証番号は1234"));
  assert(!acceptableQuote("こんにちは", ""));
}
