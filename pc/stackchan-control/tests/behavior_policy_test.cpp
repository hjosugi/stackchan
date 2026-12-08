#include <cassert>
#include <climits>
#include <cmath>
#include "../../../stackchan/voice/StackchanVoice/scv_behavior_policy.h"
#include "../../../stackchan/voice/StackchanVoice/scv_usage_policy.h"
#include "../../../stackchan/voice/StackchanVoice/scv_voice_policy.h"
#include <cstring>

int main() {
  using namespace scv_behavior;
  assert(valid(Settings{}));
  Settings voice;
  for (uint16_t mode = 0; mode <= 3; ++mode) {
    voice.voiceMode = mode;
    assert(valid(voice));
  }
  voice.voiceMode = 4;
  assert(!valid(voice));
  assert(!tapListens(0) && !callListens(0));
  assert(tapListens(1) && !callListens(1));
  assert(!tapListens(2) && callListens(2));
  assert(tapListens(3) && callListens(3));
  // The old call mode answered taps too, so a saved 2 becomes "both".
  assert(migratedVoiceMode(2) == 3 && migratedVoiceMode(1) == 1 && migratedVoiceMode(0) == 0);
  assert(!idleExpired(29999, 0, 30));
  assert(idleExpired(30000, 0, 30));
  assert(!idleExpired(998, UINT32_MAX - 29000, 30));
  assert(idleExpired(999, UINT32_MAX - 29000, 30));
  assert(!stopAutonomy(2499, 0, false, false));
  assert(stopAutonomy(2500, 0, false, false));
  assert(stopAutonomy(1, 0, true, false));
  assert(stopAutonomy(1, 0, false, true));
  assert(stopAutonomy(1499, UINT32_MAX - 1000, false, false));
  assert(nearHome(-12, -3));
  assert(nearHome(12, 10));
  assert(!nearHome(13, 0));
  assert(!nearHome(0, 11));
  assert(!nearHome(NAN, 0));
  assert(batteryEstimate(0) == -1);
  assert(batteryEstimate(5000) == -1);
  assert(batteryEstimate(3300) == 0);
  assert(batteryEstimate(4200) == 100);
  for (int mv = 3301; mv <= 4200; ++mv) assert(batteryEstimate(mv) >= batteryEstimate(mv - 1));
  using namespace scv_usage;
  assert(std::abs(DeepSeekRates.cost(1000000, 500000, 1000000) - 1.37) < 1e-9);
  assert(std::abs(TerraRates.cost(1000000, 500000, 1000000) - 5.525) < 1e-9);
  assert(std::abs(Gpt4oMiniRates.cost(1000000, 2000000, 1000000) - 0.675) < 1e-9);
  assert(!toDay(20260229));
  assert(!toDay(20261301));
  assert(!toDay(20191231));
  assert(fromDay(toDay(20240229)) == 20240229);
  assert(fromDay(toDay(20240229) + 1) == 20240301);
  assert(fromDay(toDay(20261231) + 1) == 20270101);
  Ledger ledger;
  const uint32_t start = toDay(20261101);
  ledger.record(start, {100, 20, 10, 0, 1});
  ledger.record(start, {50, 10, 5, 1000, 0});
  auto day = ledger.between(start, start);
  assert(day.input == 150 && day.cached == 30 && day.output == 15 && day.sttMs == 1000 && day.calls == 1);
  for (uint32_t i = 1; i <= 32; ++i) ledger.record(start + i, {i, 0, 0, 0, 1});
  assert(ledger.between(start, start).input == 0);
  assert(ledger.between(start + 26, start + 32).input == 203);
  assert(ledger.between(start + 1, start + 32).calls == 32);

  using namespace scv_voice;
  const char* name = "すたっくちゃん";
  assert(wakePrefixBytes("すたっくちゃん、おはよう", name) == strlen(name));
  assert(wakePrefixBytes("すたっく ちゃん おはよう", name) == strlen("すたっく ちゃん"));
  assert(wakePrefixBytes("すたっく　ちゃん。", name) == strlen("すたっく　ちゃん"));
  assert(wakePrefixBytes("すたっく・ちゃん", name) == strlen("すたっく・ちゃん"));
  assert(wakePrefixBytes("すたっく", name) == 0);
  assert(wakePrefixBytes("おはよう すたっくちゃん", name) == 0);
  assert(wakePrefixBytes("stack chan hello", "stack chan") == strlen("stack chan"));
  assert(wakePrefixBytes("stackchan hello", "stack chan") == strlen("stackchan"));
  assert(wakePrefixBytes("", name) == 0);
  assert(callPrefixBytes("すたっくちゃん、おはよう", name) == strlen(name));
  assert(callPrefixBytes("はい、すたっくちゃん", name) == strlen("はい、すたっくちゃん"));
  assert(callPrefixBytes("はい すたっく ちゃん きょうは", name) == strlen("はい すたっく ちゃん"));
  assert(callPrefixBytes("ねえ、すたっくちゃん", name) == strlen("ねえ、すたっくちゃん"));
  assert(callPrefixBytes("はいすたっくちゃん", name) == strlen("はいすたっくちゃん"));
  assert(callPrefixBytes("hi, stack chan", "stack chan") == strlen("hi, stack chan"));
  assert(callPrefixBytes("はい、わかりました", name) == 0);
  assert(callPrefixBytes("はい", name) == 0);
  assert(callPrefixBytes("おはよう すたっくちゃん", name) == 0);
  assert(greetingBytes("おーい！すたっくちゃん") == strlen("おーい！"));
  assert(greetingBytes("すたっくちゃん") == 0);
  assert(pcRequestPrefixBytes("ぱそこん、きょうのよていは") == strlen("ぱそこん"));
  assert(pcRequestPrefixBytes("ぱそこん きょうのよていは") == strlen("ぱそこん"));
  assert(pcRequestPrefixBytes("ぱそこん，3たす5は") == strlen("ぱそこん"));
  assert(pcRequestPrefixBytes("ぱそこん,3たす5は") == strlen("ぱそこん"));
  assert(pcRequestPrefixBytes("ぱそこん") == strlen("ぱそこん"));
  assert(pcRequestPrefixBytes("ぱそこんのおすすめは") == 0);
  assert(pcRequestPrefixBytes("えーじぇんと、3たす5は") == 0);
  assert(pcRequestPrefixBytes("") == 0);
  assert(!strcmp(openCodeEffort("deepseek-v4.1-flash"), "low"));
  assert(!strcmp(openCodeEffort("gemini-4-argon"), "low"));
  assert(!strcmp(openCodeEffort("hy4-flash"), "none"));
  assert(openCodeEffort("mimo-v2.6-flash") == nullptr);
  assert(faceSearchAllowed(-1, 0));
  assert(faceSearchAllowed(8, 0));
  assert(!faceSearchAllowed(7, 0));
  assert(!faceSearchAllowed(1000, kFaceMonthlySearchCap));
  assert(faceCallAllowed(-1) && faceCallAllowed(2) && !faceCallAllowed(1));
  assert(faceStillKnown(1000, 0, true));
  assert(!faceStillKnown(1000, 0, false));
  assert(!faceStillKnown(kFaceRememberMs, 0, true));
  assert(faceStillKnown(500, UINT32_MAX - 500, true));
}
