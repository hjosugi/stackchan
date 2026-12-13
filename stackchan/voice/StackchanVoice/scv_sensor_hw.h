#pragma once
#include <M5StackChan.h>
#include <mutex>
#include "scv_sensor_policy.h"

namespace {

// ---- センサーを読む（別タスク） ----------------------------------------------------
// 頭のタッチ（K151 の Si12T、前・中・後ろ）、加速度（CoreS3 の BMI270）、近接と照度（CoreS3 の
// LTR-553ALS）を専用のタスクで読み、起きたことをキューへ入れる。取り出して動くのは loop（scv_sensors.h）。
// loop は音声の処理で数十ms〜数秒止まるので、短いタッチを取りこぼさないよう読むのは別タスクにした。
// 内部 I2C は M5GFX がポートごとに排他するので、loop の画面タッチの読み取りと同時に使ってよい。
// このファイルの関数のうち、sensorsBegin・sensorTask・sensorAvailable・sensorsJson・queueSensorTest は
// loop や遠隔操作のタスクから呼ぶ。ほかはセンサーのタスクだけが使う。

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

// 感度は StackChan 量産ファームウェア（1.4.3 の hal_head_touch.cpp）と同じ Low・3（0x33、値が小さいほど敏感）。
// StackChan-BSP の例の High・4（0xCC）では、頭のカバーごしに触れても反応しなかった。
Si12T headSensor(SI12T_Type_Low, SI12T_Sensitivity_Level_3);
LightSensor lightSensor;
bool headReady = false, imuReady = false, lightReady = false;
// 頭のタッチのレジスタ 0x02〜0x12（感度・CTRL・チャンネル・出力）を1秒ごとに読んだ値。
constexpr uint8_t kHeadRegFirst = SI12T_SENSITIVITY1_ADDR, kHeadRegCount = SI12T_OUTPUT3_ADDR - kHeadRegFirst + 1;
constexpr uint32_t kHeadPollMs = 20, kImuPollMs = 20, kLightPollMs = 100;

// 管理画面に見せる値。センサーのタスクが値を写し、loop が最後に反応したことを書く。
struct SensorReadings {
  uint8_t head[3] = {0, 0, 0};  // 前・中・後ろ（0〜3）
  uint8_t headRaw = 0;          // 頭のタッチの出力（0x10）そのもの
  uint32_t headReads = 0, headErrors = 0;
  uint8_t headRegs[kHeadRegCount] = {};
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

// 前回読んだ時刻と値、判定の状態。センサーのタスクだけが持つ。
struct SensorSamples {
  uint32_t headAt = 0, imuAt = 0, lightAt = 0, headRegsAt = 0;
  uint8_t head[3] = {0, 0, 0}, headRaw = 0, headRegs[kHeadRegCount] = {};
  uint32_t headReads = 0, headErrors = 0;  // 読めた回数と読めなかった回数（読めないと頭は 0 のまま）
  float accelG = 0, lux = 0;
  uint16_t proximity = 0;
};
SensorSamples samples;
scv_sensor::HeadGesture headGesture;
scv_sensor::ShakeDetector shakeDetector;
scv_sensor::Proximity handDetector;
scv_sensor::Light roomLight;

bool sensorAvailable(int event) {
  switch (event) {
    case scv_sensor::HeadTap: case scv_sensor::HeadStroke: case scv_sensor::HeadHold: return headReady;
    case scv_sensor::Shake: return imuReady;
    default: return lightReady;
  }
}

// キューへ入れる。いっぱいなら捨てる（loop が長く止まっている）。
bool sensorEnqueue(int event, bool test, uint32_t at) {
  if (!sensorQueue) return false;
  const SensorEventItem item{uint8_t(event), test, at};
  return xQueueSend(sensorQueue, &item, 0) == pdTRUE;
}

// 起きたことがなければ kEventCount。動き始めの kSensorSettleMs の間は起きたことにしない。
void sensorEmit(int event, uint32_t now) {
  if (event != scv_sensor::kEventCount && now - sensorStartedAt >= kSensorSettleMs) sensorEnqueue(event, false, now);
}

void pollHead(uint32_t now) {
  if (!headReady || now - samples.headAt < kHeadPollMs) return;
  samples.headAt = now;
  uint8_t raw = 0;
  if (!headSensor.readRegister(SI12T_OUTPUT1_ADDR, &raw, 1)) {
    ++samples.headErrors;
  } else {
    ++samples.headReads;
    samples.headRaw = raw;
    // 2ビットずつ、下から後ろ・中・前。
    samples.head[0] = (raw >> 4) & 3;
    samples.head[1] = (raw >> 2) & 3;
    samples.head[2] = raw & 3;
  }
  sensorEmit(scv_sensor::headUpdate(headGesture, samples.head, now), now);
  if (now - samples.headRegsAt >= 1000) {
    samples.headRegsAt = now;
    for (uint8_t i = 0; i < kHeadRegCount; ++i) headSensor.readRegister(kHeadRegFirst + i, &samples.headRegs[i], 1);
  }
}

void pollImu(uint32_t now) {
  if (!imuReady || now - samples.imuAt < kImuPollMs) return;
  samples.imuAt = now;
  float x, y, z;
  if (!M5.Imu.getAccel(&x, &y, &z)) return;
  samples.accelG = sqrtf(x * x + y * y + z * z);
  if (scv_sensor::shakeUpdate(shakeDetector, samples.accelG, now)) sensorEmit(scv_sensor::Shake, now);
}

void pollLight(uint32_t now) {
  if (!lightReady || now - samples.lightAt < kLightPollMs) return;
  samples.lightAt = now;
  uint16_t ch0, ch1;
  if (lightSensor.proximity(samples.proximity) &&
      scv_sensor::proximityUpdate(handDetector, samples.proximity, now))
    sensorEmit(scv_sensor::HandOver, now);
  if (lightSensor.light(ch0, ch1)) {
    samples.lux = scv_sensor::luxFrom(ch0, ch1);
    sensorEmit(scv_sensor::lightUpdate(roomLight, samples.lux, now), now);
  }
}

// 読んだ値は管理画面のために写す。
void sensorsPoll() {
  const uint32_t now = millis();
  pollHead(now);
  pollImu(now);
  pollLight(now);
  std::lock_guard<std::mutex> guard(sensorMutex);
  for (int i = 0; i < 3; ++i) sensorReadings.head[i] = samples.head[i];
  sensorReadings.headRaw = samples.headRaw;
  sensorReadings.headReads = samples.headReads;
  sensorReadings.headErrors = samples.headErrors;
  memcpy(sensorReadings.headRegs, samples.headRegs, kHeadRegCount);
  sensorReadings.accelG = samples.accelG;
  sensorReadings.proximity = samples.proximity;
  sensorReadings.lux = samples.lux;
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

void sensorsJson(JsonObject out) {
  std::lock_guard<std::mutex> guard(sensorMutex);
  const auto& r = sensorReadings;
  out["head_ready"] = headReady;
  out["imu_ready"] = imuReady;
  out["light_ready"] = lightReady;
  JsonArray head = out["head"].to<JsonArray>();
  for (uint8_t zone : r.head) head.add(zone);
  // 頭のタッチが動かないときの手がかり。
  out["head_raw"] = r.headRaw;
  out["head_reads"] = r.headReads;
  out["head_errors"] = r.headErrors;
  char regs[kHeadRegCount * 2 + 1];
  for (uint8_t i = 0; i < kHeadRegCount; ++i) snprintf(regs + i * 2, 3, "%02x", r.headRegs[i]);
  out["head_regs"] = regs;  // 0x02 から順に16進2桁ずつ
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
    if (!strcmp(key, scv_sensor::kEventKeys[i])) return sensorEnqueue(i, true, millis());
  return false;
}

}  // namespace
