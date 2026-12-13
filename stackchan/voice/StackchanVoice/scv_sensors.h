#pragma once
#include "scv_sensor_hw.h"

namespace {

// ---- センサーで起きたことに動く（loop） ----------------------------------------------
// 起きたことと時刻は scv_sensor_hw.h のタスクがキューへ入れる。loop は取り出して「せってい」で
// 選んだ動作をする。動作した時刻は loop だけが持つ。
uint32_t sensorActedAt[scv_sensor::kEventCount] = {};
bool sensorActed[scv_sensor::kEventCount] = {};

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

// 「起きる」: 眠っていれば起こして、起きていれば振り向く。
void sensorWake(bool wasAsleep) {
  if (wasAsleep) {
    moodHappy();
    say("おはよう！", 3000);
  } else {
    moodListening();
    say("ん？", 2000);
  }
}

void sensorHappy() {
  static const char* const kLines[] = {"えへへ", "うれしいな", "ふふっ"};
  moodHappy();
  say(kLines[random(3)], 3000);
  nod(2);
}

void sensorSurprise() {
  emote(Expression::Doubt, 10, -0.5f, 0, 1.1f);
  say("わっ！", 2500);
}

// 起きたこと event に動作 action をする。None は何もしない。呼ぶ前に動作の間（sensorRun）を確認済み。
void sensorAct(int event, uint16_t action) {
  using namespace scv_sensor;
  Serial.printf("SCV_SENSOR event=%s action=%u\n", kEventKeys[event], unsigned(action));
  {
    std::lock_guard<std::mutex> guard(sensorMutex);
    sensorReadings.lastEvent = event;
    sensorReadings.lastAction = action;
    sensorReadings.lastEventAt = millis();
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
  behaviorTick(false);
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

// 動作の間を守って sensorAct を呼ぶ。試すときは間を空けずに動かす。
void sensorRun(int event, bool tested) {
  const uint16_t action = behaviorSnapshot().sensorActions[event];
  const uint32_t now = millis();
  if (!tested && !scv_sensor::actionAllowed(now, sensorActedAt[event], sensorActed[event], action)) return;
  sensorActedAt[event] = now;
  sensorActed[event] = true;
  sensorAct(event, action);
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
    sensorRun(item.event, item.test);
  }
}

}  // namespace
