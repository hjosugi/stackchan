#include <cassert>
#include <climits>
#include <cmath>
#include "../../../stackchan/voice/StackchanVoice/scv_behavior_policy.h"
#include "../../../stackchan/voice/StackchanVoice/scv_usage_policy.h"
#include "../../../stackchan/voice/StackchanVoice/scv_voice_policy.h"
#include <cstring>
#include <initializer_list>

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
  // 呼ばれた後の会話: 0.7.4 までの保存（前の7項目）に足した2項目は、既定で応答継続・3分。
  assert(kSettingsV1Bytes == 14 && sizeof(Settings) == 18);
  assert(Settings{}.followMode == 1 && Settings{}.followMinutes == 3);
  Settings follow;
  for (uint16_t mode = 0; mode <= 2; ++mode) {
    follow.followMode = mode;
    assert(valid(follow));
  }
  follow.followMode = 3;
  assert(!valid(follow));
  follow = {};
  for (uint16_t minutes : {1, 3, 5, 10}) {
    follow.followMinutes = minutes;
    assert(valid(follow));
  }
  for (uint16_t minutes : {0, 2, 30, 60}) {
    follow.followMinutes = minutes;
    assert(!valid(follow));
  }
  follow = {};
  follow.voiceMode = 3;
  Follow called = followStarted(1000);
  assert(!following(Follow{}, follow, 1000));          // 呼ばれる前は名前が要る
  assert(following(called, follow, 1000 + 179999));     // 返事の後3分は名前なし
  assert(!following(called, follow, 1000 + 180000));
  called.repliedAt = 1000 + 170000;                     // 続けて話すと、返事のたびに3分延びる
  assert(following(called, follow, 1000 + 340000));
  called.repliedAt = 1000 + kFollowLimitMs - 1000;      // 呼ばれてから60分で名前が要る状態へ戻る
  assert(following(called, follow, 1000 + kFollowLimitMs - 1));
  assert(!following(called, follow, 1000 + kFollowLimitMs));
  follow.followMode = 2;                                // 絶対応答継続は時間で戻らない
  assert(following(called, follow, 1000 + 5 * kFollowLimitMs));
  follow.voiceMode = 1;                                 // 呼びかけを聞かない設定では続けない
  assert(!following(called, follow, 1000));
  follow.voiceMode = 2;
  follow.followMode = 0;                                // 毎回名前で呼ぶ
  assert(!following(followStarted(1000), follow, 1000));
  follow.followMode = 1;
  follow.followMinutes = 1;
  const Follow wrapped = followStarted(UINT32_MAX - 1000);  // millis() が一周しても数える
  assert(following(wrapped, follow, 58998));
  assert(!following(wrapped, follow, 58999));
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
