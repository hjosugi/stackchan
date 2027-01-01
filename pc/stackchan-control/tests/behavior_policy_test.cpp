#include <cassert>
#include <climits>
#include <cmath>
#include "../../../stackchan/voice/StackchanVoice/scv_behavior_policy.h"
#include "../../../stackchan/voice/StackchanVoice/scv_lights_policy.h"
#include "../../../stackchan/voice/StackchanVoice/scv_listening_policy.h"
#include "../../../stackchan/voice/StackchanVoice/scv_usage_policy.h"
#include "../../../stackchan/voice/StackchanVoice/scv_voice_policy.h"
#include <cstring>
#include <initializer_list>

static void testListeningLedger() {
  using namespace scv_listening;
  const uint32_t start = scv_usage::toDay(20261231);
  Day stored[scv_usage::RetainedDays]{};
  unsigned writes = 0;
  bool writable = true;
  auto save = [&](uint32_t index, const Day& value) {
    ++writes;
    if (!writable) return false;
    stored[index] = value;
    return true;
  };
  Ledger ledger;
  ledger.record(0, Outcome::Replied);
  ledger.tick(0, 1, save);
  assert(writes == 0);
  const uint32_t boot = UINT32_MAX - 1000;
  ledger.tick(start, boot, save);
  assert(writes == 1);
  assert(ledger.between(start - 1, start - 1, start).days == 0);
  const auto zero = ledger.between(start, start, start);
  assert(zero.first == start && zero.days == 1 && zero.counts == Counts{});
  for (int i = 0; i < 100; ++i) {
    ledger.record(start, Outcome::Noise);
    ledger.tick(start, boot + i * 1000, save);
  }
  ledger.record(start, Outcome::Short);
  assert(writes == 1 && ledger.between(start, start, start).counts[0] == 100);
  ledger.tick(start, boot + Ledger::SaveIntervalMs, save);
  assert(writes == 2);  // millis() が一周しても雑音をまとめて保存
  for (auto outcome : {Outcome::Empty, Outcome::Error, Outcome::NoName, Outcome::Replied, Outcome::ReplyError})
    ledger.record(start, outcome);
  const uint32_t then = boot + Ledger::SaveIntervalMs + 1;
  ledger.tick(start, then, save);
  assert(writes == 3);
  Ledger rebooted;
  for (unsigned i = 0; i < scv_usage::RetainedDays; ++i) rebooted.restore(i, stored[i]);
  rebooted.tick(start, 1, save);
  assert(writes == 3);
  assert((rebooted.between(start, start, start).counts == Counts{100, 1, 1, 1, 1, 1, 1}));
  // 日付が変わったら前日の未保存分も確定する。時刻同期待ちや電源オフの日を0件と誤表示しない。
  rebooted.record(start, Outcome::Short);
  rebooted.tick(start + 2, 2, save);
  assert(writes == 5 && stored[start % scv_usage::RetainedDays].counts[1] == 2);
  writable = false;
  rebooted.record(start + 2, Outcome::Replied);
  rebooted.tick(start + 2, 3, save);
  assert(rebooted.saveError() && writes == 6);
  rebooted.record(start + 2, Outcome::NoName);
  rebooted.tick(start + 2, 4, save);
  assert(writes == 6);
  writable = true;
  rebooted.tick(start + 2, 3 + Ledger::SaveIntervalMs, save);
  assert(!rebooted.saveError() && writes == 7);
  const auto both = rebooted.between(start, start + 2, start + 2);
  assert(both.days == 2 && both.first == start);
  assert((both.counts == Counts{100, 2, 1, 1, 2, 2, 1}));
  assert(rebooted.between(start, start, start + 32).days == 0);
  rebooted.tick(start + 32, 5, save);
  assert(rebooted.between(start + 32, start + 32, start + 32).counts == Counts{});
}

int main() {
  testListeningLedger();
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
  // 呼ばれた後の会話: 0.7.3 までの保存（前の7項目）に足した2項目は、既定で応答継続・3分。
  assert(kSettingsV1Bytes == 14 && kSettings074Bytes == 18 && kSettingsV2Bytes == 18);
  // 0.7.6 でセンサーの動作を後ろに足した。0.7.5 までの18バイトを読むと既定値になる。
  assert(kSettingsV3Bytes == 32 && sizeof(Settings) == 36);
  {
    Settings saved;
    saved.voiceMode = 3;
    saved.followMode = 2;
    saved.sensorActions[scv_sensor::RoomDark] = scv_sensor::Listen;
    Settings upgraded;
    std::memcpy(static_cast<void*>(&upgraded), &saved, kSettingsV3Bytes);
    assert(valid(upgraded) && upgraded.wakeOnly == 0 && upgraded.voiceLights == 1);
    assert(transcribeAmbient(upgraded) && following(followStarted(0), upgraded, 1));
    assert(sensorAction(upgraded, scv_sensor::RoomDark) == scv_sensor::Listen);
    assert(!strcmp(hearingMode(false, false), "transcription"));
    assert(!strcmp(hearingMode(false, true), "device"));
    upgraded.wakeOnly = 1;
    assert(valid(upgraded) && !transcribeAmbient(upgraded));
    assert(!following(followStarted(0), upgraded, 1));
    assert(!strcmp(hearingMode(true, true), "trigger"));
    assert(!strcmp(hearingMode(true, false), "no_trigger"));
    for (int i = 0; i < scv_sensor::kEventCount; ++i) {
      upgraded.sensorActions[i] = scv_sensor::Listen;
      assert(sensorAction(upgraded, i) == (i <= scv_sensor::HeadHold ? scv_sensor::Listen : scv_sensor::Wake));
      assert(upgraded.sensorActions[i] == scv_sensor::Listen);
    }
    upgraded.wakeOnly = 2;
    assert(!valid(upgraded));
    upgraded.wakeOnly = 0;
    upgraded.voiceLights = 2;
    assert(!valid(upgraded));
    upgraded.voiceLights = 0;
    upgraded.voiceMode = 1;
    assert(valid(upgraded) && !transcribeAmbient(upgraded));
  }
  {
    using scv_timer::State;
    using scv_lights::choose;
    const auto off = choose(State::Idle, 0, false, "record");
    const auto recording = choose(State::Idle, 0, true, "record");
    const auto recognizing = choose(State::Running, 3, true, "transcribe");
    const auto preparing = choose(State::Paused, 2, true, "reply");
    assert(!off.count && off == choose(State::Idle, 0, true, "wake:listen"));
    assert(recording.count == 2 && recognizing.count == 4 && preparing.count == 6);
    assert(recording == choose(State::Idle, 0, true, "mic_record"));
    assert(recognizing == choose(State::Idle, 0, true, "mic_transcribe"));
    assert(recording.color != recognizing.color && recognizing.color != preparing.color);
    assert(choose(State::Running, 3, false, "reply") == choose(State::Running, 3, true, "ticks"));
    assert(choose(State::Paused, 2, false, "record").count == 2);
    assert(choose(State::Done, 0, true, "record") == choose(State::Done, 0, false, "ticks"));
    assert(choose(State::Done, 0, true, "record").count == 6);
  }
  {
    const Settings fresh;
    assert(fresh.sensorActions[scv_sensor::HeadTap] == scv_sensor::Listen);
    assert(fresh.sensorActions[scv_sensor::HeadStroke] == scv_sensor::Happy);
    assert(fresh.sensorActions[scv_sensor::Shake] == scv_sensor::Surprise);
    assert(fresh.sensorActions[scv_sensor::RoomDark] == scv_sensor::None);
    Settings bad;
    bad.sensorActions[scv_sensor::RoomBright] = scv_sensor::kActionCount;
    assert(!valid(bad));
    bad.sensorActions[scv_sensor::RoomBright] = scv_sensor::Speak;
    assert(valid(bad));
  }
  // 0.7.4 の sessionMode / sessionMinutes（3, 10, 30, 60、0 は無効）は同じ位置。分だけ選べる値に合わせる。
  Settings saved074;
  saved074.followMode = 2;
  for (uint16_t minutes : {3, 10}) {
    saved074.followMinutes = minutes;
    assert(migrated074(saved074).followMinutes == minutes && migrated074(saved074).followMode == 2);
  }
  saved074.followMinutes = 30;
  assert(migrated074(saved074).followMinutes == 10);
  saved074.followMinutes = 60;
  assert(migrated074(saved074).followMinutes == 10);
  saved074.followMinutes = 0;
  assert(migrated074(saved074).followMinutes == 3 && valid(migrated074(saved074)));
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
  // 使用量の質問だけを本体で答え、ふつうの「いくら」は会話へ回す。
  for (const char* asked : {"今日の使用量", "usage", "今月いくら使った？", "トークンをどれくらい使った",
                            "apiの残高は", "いくらかかった？", "opencodeの料金"})
    assert(usageQuestion(asked));
  for (const char* chat : {"このりんごはいくら？", "いくらが好き", "トークンって何？", "銀行の残高", "電車の料金は？"})
    assert(!usageQuestion(chat));
  assert(std::abs(DeepSeekRates.cost(1000000, 500000, 1000000) - 1.37) < 1e-9);
  assert(std::abs(TerraRates.cost(1000000, 500000, 1000000) - 5.525) < 1e-9);
  assert(std::abs(Gpt4oMiniRates.cost(1000000, 2000000, 1000000) - 0.675) < 1e-9);
  assert(std::abs(AbacusDeepSeekFlashRates.cost(1000000, 500000, 1000000) - 1.353) < 1e-9);
  assert(std::abs(AbacusFlashLiteRates.cost(1000000, 0, 1000000) - 2.8) < 1e-9);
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
  assert(kFaceMonthlySearchCap == 22);  // 無料の50クレジットから予備の6を引き、1回2クレジット
  assert(faceCallAllowed(-1) && faceCallAllowed(2) && !faceCallAllowed(1));
  assert(faceStillKnown(1000, 0, true));
  assert(!faceStillKnown(1000, 0, false));
  assert(!faceStillKnown(kFaceRememberMs, 0, true));
  assert(faceStillKnown(500, UINT32_MAX - 500, true));
}
