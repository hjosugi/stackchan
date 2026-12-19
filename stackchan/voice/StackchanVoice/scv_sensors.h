#pragma once
#include "scv_sensor_hw.h"

namespace {

// ---- センサーで起きたことに動く（loop） ----------------------------------------------
// 起きたことと時刻は scv_sensor_hw.h のタスクがキューへ入れる。loop は取り出して「せってい」で
// 選んだ動作をする。HTTP 待ちだけ、頭のタッチで起きる処理をセンサー側に渡す。
uint32_t sensorActedAt[scv_sensor::kEventCount] = {};
bool sensorActed[scv_sensor::kEventCount] = {};
// 同じ動作をした時刻（起きたことをまたいで）。頭をさわろうとした手が顔の前を通ると、手かざしと頭の
// タッチが続けて起きる。どちらも「起きる」なら、最初の1回だけ答える。
uint32_t sensorActionAt[scv_sensor::kActionCount] = {};
bool sensorActionRan[scv_sensor::kActionCount] = {};

// 前回と違う1行を選ぶ。last は動作ごとに持つ。
const char* sensorLine(const char* const* lines, int count, int& last) {
  last = scv_sensor::nextLine(count, last, random(count));
  return lines[last];
}

// 「ことばで返す」: 起きたことを LLM に伝えて、ひとことで反応する。
void sensorSpeak(int event) {
  const String prompt = scv_sensor::kEventPrompts[event];
  String answer;
  moodThinking();
  if (!askLlm(prompt, false, answer)) {
    moodSad();
    return;
  }
  noteActivity();
  if (scv_features::has(scv_features::History)) memLog(prompt, answer);
  answer.replace("[[listener]]", "あなた");
  moodByPersonality();
  if (!backendLocal && estimatedCostUsd() > SCV_MONTHLY_BUDGET_USD) answer += " ［予算超過］";
  showAnswer(prompt, answer, lastAnswerCached);
}

// 「起きて聞く」: 画面をタップしたときと同じに、声を録って答える。
void sensorListen() {
  const uint16_t voice = behaviorSnapshot().voiceMode;
  if (voice && recBuffer) {
    loopStage = "sensor_listen";
    handleInteraction();
  } else {
    moodHappy();
    say(voice ? "録音の準備ができていないよ。" : "音声入力がOFFだよ。ながおしで せってい。", 4000);
  }
}

// 「起きる」: 眠っていれば「おはよう」と起きて、起きていれば「なに？」と振り向く。それぞれ5通り。
void sensorWake(bool wasAsleep) {
  static const char* const kMorning[] = {"おはよう！", "ふあぁ…おはよう", "おきたよ！", "んん…よんだ？", "あ、おはよう！"};
  static const char* const kAwake[] = {"なに？", "ん？", "どうしたの？", "よんだ？", "はーい！"};
  static int lastMorning = -1, lastAwake = -1;
  if (wasAsleep) {
    moodHappy();
    say(sensorLine(kMorning, 5, lastMorning), 3000);
  } else {
    moodListening();
    say(sensorLine(kAwake, 5, lastAwake), 2500);
  }
}

void sensorHappy() {
  static const char* const kLines[] = {"えへへ", "うれしいな", "ふふっ"};
  static int last = -1;
  moodHappy();
  say(sensorLine(kLines, 3, last), 3000);
  nod(2);
}

void sensorSurprise() {
  emote(Expression::Doubt, 10, -0.5f, 0, 1.1f);
  say("わっ！", 2500);
}

// 起きたこと event に動作 action をする。None は何もしない。呼ぶ前に動作の間（sensorRun）を確認済み。
void sensorAct(int event, uint16_t action, uint32_t at) {
  using namespace scv_sensor;
  Serial.printf("SCV_SENSOR event=%s action=%u\n", kEventKeys[event], unsigned(action));
  {
    std::lock_guard<std::mutex> guard(sensorMutex);
    sensorReadings.lastEvent = event;
    sensorReadings.lastAction = action;
    sensorReadings.lastEventAt = millis();
    sensorReadings.lastDelay = sensorReadings.lastEventAt - at;
    ++sensorReadings.counts[event];
  }
  if (action == None) return;
  if (action == Sleep) {
    if (!asleep) {
      requestSleep();
      behaviorTick(false);
    }
    return;
  }
  const bool wasAsleep = asleep;
  noteActivity();
  updateSleepDisplay(false);
  g_listenGazeH = 0;
  switch (action) {
    case Listen: sensorListen(); break;
    case Wake: sensorWake(wasAsleep); break;
    case Happy: sensorHappy(); break;
    case Surprise: sensorSurprise(); break;
    case Speak:
      // ことばで返すは AI会話を導入した本体だけ。
      loopStage = "sensor_speak";
      if (scv_features::has(scv_features::AiChat)) sensorSpeak(event);
      break;
    default: break;
  }
}

// 動作の間を守って sensorAct を呼ぶ。同じ起きたことでも、別の起きたことの同じ動作でも、間を空ける。
// 試すときは間を空けずに動かす。
void sensorRun(const SensorEventItem& item, uint16_t action) {
  using namespace scv_sensor;
  const int event = item.event;
  const uint32_t now = millis();
  const bool repeated = action != None && action < kActionCount &&
                        !actionAllowed(now, sensorActionAt[action], sensorActionRan[action], action);
  if (!item.test && (repeated || !actionAllowed(now, sensorActedAt[event], sensorActed[event], action))) return;
  sensorActedAt[event] = now;
  sensorActed[event] = true;
  if (action < kActionCount) {
    sensorActionAt[action] = now;
    sensorActionRan[action] = true;
  }
  sensorAct(event, action, item.at);
}

// 録音・通信・首の動作は loop に残す。先行する別のイベントの順番も変えない。
void sensorWakeDuringHttp() {
  std::lock_guard<std::mutex> lock(wakeDispatchMutex);
  SensorEventItem item;
  if (!dispatchDuringHttp || inMenu || xQueuePeek(sensorQueue, &item, 0) != pdTRUE ||
      item.event != scv_sensor::HeadTap || behaviorSnapshot().sensorActions[item.event] != scv_sensor::Wake) return;
  if (xQueueReceive(sensorQueue, &item, 0) == pdTRUE && (item.test || millis() - item.at <= kSensorStaleMs))
    sensorRun(item, scv_sensor::Wake);
}

// loop から毎回呼ぶ。メニュー中に起きたことは捨てる。
void sensorTick() {
  SensorEventItem item;
  while (sensorQueue && xQueueReceive(sensorQueue, &item, 0) == pdTRUE) {
    if (inMenu) continue;
    // 部屋の明るさと「試す」は、loop が止まっていた後でも動く（眠る・起きるを取りこぼさない）。
    const bool interactive = item.event < scv_sensor::RoomDark && !item.test;
    if (interactive && millis() - item.at > kSensorStaleMs) continue;
    loopStage = "sensors";
    sensorRun(item, scv_behavior::sensorAction(behaviorSnapshot(), item.event));
  }
}

}  // namespace
