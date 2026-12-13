#pragma once
#include <M5StackChan.h>
#include <mutex>
#include "scv_sensor_policy.h"

namespace {

// ---- センサーで起きたことへの動作 ----------------------------------------------------
// 頭のタッチ（K151 の Si12T、前・中・後ろ）、加速度（CoreS3 の BMI270）、近接と照度（CoreS3 の
// LTR-553ALS）を専用のタスクで読み、起きたことを loop へ渡す。loop は「せってい」で選んだ動作をする。
// loop は音声の処理で数十ms〜数秒止まるので、短いタッチを取りこぼさないよう読むのは別タスクにした。
// 内部 I2C は M5GFX がポートごとに排他するので、loop の画面タッチの読み取りと同時に使ってよい。

// LTR-553ALS。M5Unified は読まないので、近接と照度を測る設定だけをする。
class LightSensor : public m5::I2C_Device {
 public:
  LightSensor() : m5::I2C_Device(0x23, 400000, &m5::In_I2C) {}
  bool begin() {
    if (readRegister8(0x86) != 0x92) return false;  // PART_ID
    return writeRegister8(0x82, 0x7B) &&  // PS_LED: 60kHz, 100%, 50mA
           writeRegister8(0x83, 0x04) &&  // PS_N_PULSES: 4
           writeRegister8(0x84, 0x00) &&  // PS_MEAS_RATE: 50ms
           writeRegister8(0x85, 0x01) &&  // ALS: 積分100ms, 100msごと
           writeRegister8(0x80, 0x0D) &&  // ALS: 動作, 利得8倍（scv_sensor::kAlsGain）
           writeRegister8(0x81, 0x03);    // PS: 動作
  }
  bool proximity(uint16_t& value) const {
    uint8_t data[2];
    if (!readRegister(0x8D, data, 2)) return false;
    value = data[0] | (data[1] & 0x07) << 8;
    return true;
  }
  // CH1, CH0 の順に4バイト続けて読む（途中で区切ると値がずれる）。
  bool light(uint16_t& ch0, uint16_t& ch1) const {
    uint8_t data[4];
    if (!readRegister(0x88, data, 4)) return false;
    ch1 = data[0] | data[1] << 8;
    ch0 = data[2] | data[3] << 8;
    return true;
  }
};

Si12T headSensor(SI12T_Type_High, SI12T_Sensitivity_Level_4);  // StackChan-BSP と同じ感度
LightSensor lightSensor;
bool headReady = false, imuReady = false, lightReady = false;

struct SensorReadings {
  uint8_t head[3] = {0, 0, 0};  // 前・中・後ろ（0〜3）
  float accelG = 0, lux = 0;
  uint16_t proximity = 0;
  int8_t lastEvent = -1;
  uint16_t lastAction = 0;
  uint32_t lastEventAt = 0, counts[scv_sensor::kEventCount] = {};
};
std::mutex sensorMutex;
SensorReadings sensorReadings;

// 起きたことと時刻。loop は呼びかけを聞くための文字起こしなどで数秒止まるので、そのあいだのタッチは
// 少し遅れても動く。kSensorStaleMs より古いものは捨てる。test は管理画面の「試す」。
struct SensorEventItem {
  uint8_t event;
  bool test;
  uint32_t at;
};
constexpr uint32_t kSensorStaleMs = 5000, kSensorSettleMs = 1000;
QueueHandle_t sensorQueue = nullptr;
uint32_t sensorStartedAt = 0;  // 頭のタッチは動き始めに基準を測るので、少しの間は起きたことにしない
// 判定の状態はセンサーのタスクだけが持つ。
scv_sensor::HeadGesture headGesture;
scv_sensor::ShakeDetector shakeDetector;
scv_sensor::Proximity handDetector;
scv_sensor::Light roomLight;
// 動作した時刻は loop だけが持つ。
uint32_t sensorActedAt[scv_sensor::kEventCount] = {};
bool sensorActed[scv_sensor::kEventCount] = {};

bool sensorAvailable(int event) {
  switch (event) {
    case scv_sensor::HeadTap: case scv_sensor::HeadStroke: case scv_sensor::HeadHold: return headReady;
    case scv_sensor::Shake: return imuReady;
    default: return lightReady;
  }
}

void sensorEmit(int event, uint32_t now) {
  if (event == scv_sensor::kEventCount || now - sensorStartedAt < kSensorSettleMs) return;
  const SensorEventItem item{uint8_t(event), false, now};
  xQueueSend(sensorQueue, &item, 0);  // いっぱいなら捨てる（loop が長く止まっている）
}

// 読む間隔はセンサーごとに決める。読んだ値は管理画面のために写す。
void sensorsPoll() {
  static uint32_t headAt = 0, imuAt = 0, lightAt = 0;
  static uint8_t head[3] = {0, 0, 0};
  static float accelG = 0, lux = 0;
  static uint16_t proximity = 0;
  const uint32_t now = millis();
  if (headReady && now - headAt >= 20) {
    headAt = now;
    uint8_t raw = 0;
    if (headSensor.readRegister(SI12T_OUTPUT1_ADDR, &raw, 1)) {
      // 2ビットずつ、下から後ろ・中・前。
      head[0] = (raw >> 4) & 3;
      head[1] = (raw >> 2) & 3;
      head[2] = raw & 3;
    }
    sensorEmit(scv_sensor::headUpdate(headGesture, head, now), now);
  }
  if (imuReady && now - imuAt >= 20) {
    imuAt = now;
    float x, y, z;
    if (M5.Imu.getAccel(&x, &y, &z)) {
      accelG = sqrtf(x * x + y * y + z * z);
      if (scv_sensor::shakeUpdate(shakeDetector, accelG, now)) sensorEmit(scv_sensor::Shake, now);
    }
  }
  if (lightReady && now - lightAt >= 100) {
    lightAt = now;
    uint16_t ch0, ch1;
    if (lightSensor.proximity(proximity) && scv_sensor::proximityUpdate(handDetector, proximity, now))
      sensorEmit(scv_sensor::HandOver, now);
    if (lightSensor.light(ch0, ch1)) {
      lux = scv_sensor::luxFrom(ch0, ch1);
      sensorEmit(scv_sensor::lightUpdate(roomLight, lux, now), now);
    }
  }
  std::lock_guard<std::mutex> guard(sensorMutex);
  for (int i = 0; i < 3; ++i) sensorReadings.head[i] = head[i];
  sensorReadings.accelG = accelG;
  sensorReadings.proximity = proximity;
  sensorReadings.lux = lux;
}

void sensorTask(void*) {
  for (;;) {
    sensorsPoll();
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void sensorsBegin() {
  // StackChan-BSP の M5StackChan.begin() はサーボも動かすので、頭のタッチだけを初期化する。
  headReady = M5.In_I2C.scanID(SI12T_GND_ADDRESS);
  if (headReady) headSensor.begin();
  imuReady = M5.Imu.isEnabled();
  lightReady = lightSensor.begin();
  sensorQueue = xQueueCreate(8, sizeof(SensorEventItem));
  sensorStartedAt = millis();
  // loop より優先して読み、すぐ眠る（CPU はほとんど使わない）。
  if (!sensorQueue || xTaskCreate(sensorTask, "scv_sensors", 3072, nullptr, 2, nullptr) != pdPASS)
    headReady = imuReady = lightReady = false;
  Serial.printf("SCV_SENSORS head=%d imu=%d light=%d\n", int(headReady), int(imuReady), int(lightReady));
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
      autonomyPaused = true;
      sleepRequested = true;
      behaviorTick(false);
    }
    return;
  }
  const bool wasAsleep = asleep;
  noteActivity();
  behaviorTick(false);
  g_listenGazeH = 0;
  switch (action) {
    case Listen: {
      const uint16_t voice = behaviorSnapshot().voiceMode;
      if (voice && recBuffer) {
        loopStage = "sensor_listen";
        handleInteraction();
      } else {
        moodHappy();
        say(voice ? "録音の準備ができていないよ。" : "音声入力がOFFだよ。ながおしで せってい。", 4000);
      }
      break;
    }
    case Wake:
      if (wasAsleep) {
        moodHappy();
        say("おはよう！", 3000);
      } else {
        moodListening();
        say("ん？", 2000);
      }
      break;
    case Happy: {
      static const char* const kLines[] = {"えへへ", "うれしいな", "ふふっ"};
      moodHappy();
      say(kLines[random(3)], 3000);
      nod(2);
      break;
    }
    case Surprise:
      emote(Expression::Doubt, 10, -0.5f, 0, 1.1f);
      say("わっ！", 2500);
      break;
    case Speak:
      loopStage = "sensor_speak";
      if (scv_features::has(scv_features::AiChat)) sensorSpeak(event);
      break;
    default:
      break;
  }
}

void sensorRun(int event, bool tested) {
  const uint16_t action = behaviorSnapshot().sensorActions[event];
  const uint32_t now = millis();
  // 試すときは間を空けずに動かす。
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

void sensorsJson(JsonObject out) {
  std::lock_guard<std::mutex> guard(sensorMutex);
  const auto& r = sensorReadings;
  out["head_ready"] = headReady;
  out["imu_ready"] = imuReady;
  out["light_ready"] = lightReady;
  JsonArray head = out["head"].to<JsonArray>();
  for (uint8_t zone : r.head) head.add(zone);
  out["accel_g"] = roundf(r.accelG * 100) / 100;
  out["proximity"] = r.proximity;
  out["lux"] = roundf(r.lux * 10) / 10;
  out["last_event"] = r.lastEvent >= 0 ? scv_sensor::kEventKeys[r.lastEvent] : "";
  out["last_action"] = r.lastAction;
  out["last_event_age_ms"] = r.lastEvent >= 0 ? millis() - r.lastEventAt : 0;
  JsonArray counts = out["event_counts"].to<JsonArray>();
  for (uint32_t count : r.counts) counts.add(count);
}

// 管理画面の「試す」。名前で受け取り、センサーで起きたことと同じ順番で loop が動かす。
bool queueSensorTest(const char* key) {
  if (!key || !sensorQueue) return false;
  for (int i = 0; i < scv_sensor::kEventCount; ++i)
    if (!strcmp(key, scv_sensor::kEventKeys[i])) {
      const SensorEventItem item{uint8_t(i), true, millis()};
      return xQueueSend(sensorQueue, &item, 0) == pdTRUE;
    }
  return false;
}

}  // namespace
