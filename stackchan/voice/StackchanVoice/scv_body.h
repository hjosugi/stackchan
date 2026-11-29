#pragma once

namespace {

bool hasBody = false;
unsigned headTouches = 0;
uint32_t lastHeadTouchAt = 0;

void initBody() {
  // CoreS3 単体では首の UART と電源に触れない。
  if (!M5.In_I2C.scanID(uint8_t{0x68})) return;
  // ボディの I/O エキスパンダーは本体より遅れて起動することがある。
  for (int attempt = 0; attempt < 6; ++attempt) {
    if (M5.In_I2C.scanID(uint8_t{0x6f})) {
      M5StackChan.begin();
      hasBody = true;
      return;
    }
    delay(200);
  }
}

void updateHeadTouch() {
  static uint32_t last = 0;
  if (!hasBody || millis() - last < 40) return;
  last = millis();
  M5StackChan.TouchSensor.update();
  if (M5StackChan.TouchSensor.wasClicked() || M5StackChan.TouchSensor.wasSwiped()) {
    ++headTouches;
    lastHeadTouchAt = millis();
  }
}

bool moveHead(int yaw, int pitch) {
  if (!hasBody || yaw < -90 || yaw > 90 || pitch < 5 || pitch > 85) return false;
  // BSP は 0.1 度単位。速度を固定し、補間は BSP の Motion タスクに任せる。
  M5StackChan.Motion.move(yaw * 10, pitch * 10, 160);
  return true;
}

void setRing(uint32_t rgb) {
  if (hasBody) M5StackChan.showRgbColor((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
}

bool setFace(const String& name) {
  if (name == "happy") moodHappy();
  else if (name == "thinking") moodThinking();
  else if (name == "sad") moodSad();
  else if (name == "neutral") poseReset();
  else return false;
  return true;
}

bool envEnabled = false;
bool envValid = false;
float temperatureC = 0, humidityPercent = 0;
uint32_t lastEnvRead = 0;

bool validShtWord(const uint8_t* word) {
  uint8_t crc = 0xff;
  for (int i = 0; i < 2; ++i) {
    crc ^= word[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc & 0x80) ? (crc << 1) ^ 0x31 : crc << 1;
  }
  return crc == word[2];
}

bool readEnvironment() {
  auto& bus = M5.Ex_I2C;
  constexpr uint8_t addr = 0x44;
  if (!bus.start(addr, false, 100000)) return false;
  bool sent = bus.write(uint8_t{0xfd});
  if (!bus.stop() || !sent) return false;
  delay(10);
  if (!bus.start(addr, true, 100000)) return false;
  uint8_t data[6];
  bool received = bus.read(data, sizeof(data), true);
  if (!bus.stop() || !received || !validShtWord(data) || !validShtWord(data + 3)) return false;
  temperatureC = -45 + 175.0f * ((data[0] << 8) | data[1]) / 65535;
  humidityPercent = std::clamp(-6 + 125.0f * ((data[3] << 8) | data[4]) / 65535, 0.0f, 100.0f);
  return true;
}

void deviceStatus(JsonDocument& doc) {
  if (envEnabled && millis() - lastEnvRead >= 5000) {
    lastEnvRead = millis();
    envValid = readEnvironment();
  }
  if (envEnabled && envValid) {
    doc["temperature_c"] = temperatureC;
    doc["humidity_percent"] = humidityPercent;
  }
  doc["body"] = hasBody;
  doc["sd"] = sdReady;
  doc["battery_percent"] = M5.Power.getBatteryLevel();
  doc["wifi_rssi"] = WiFi.RSSI();
  doc["uptime_s"] = millis() / 1000;
  doc["head_touches"] = headTouches;
  if (hasBody) {
    for (uint8_t v : M5StackChan.TouchSensor.getIntensities()) doc["head_zones"].add(v);
  }
  float x, y, z;
  if (M5.Imu.getAccel(&x, &y, &z)) {
    for (float value : {x, y, z}) doc["accel_g"].add(value);
  }
}

}  // namespace
