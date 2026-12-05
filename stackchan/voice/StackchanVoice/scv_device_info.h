#pragma once
#include <utility/power/INA226_Class.hpp>

namespace {
struct HardwareInfo {
  int batteryPercent = -1, batteryMv = 0, currentMa = 0;
  bool batteryReady = false, sdMounted = false;
  uint64_t sdTotal = 0, sdUsed = 0;
  uint32_t sampled = 0;
};
std::mutex hardwareMutex;
HardwareInfo hardwareInfo;
m5::INA226_Class batteryMonitor(0x41);
bool batteryMonitorReady = false;
void hardwareBegin() {
  // Initialize only the battery sensor: M5StackChan.begin() also moves servos.
  m5::INA226_Class::config_t config;
  config.shunt_res = .01f;
  config.max_expected_current = 8.19f;
  batteryMonitor.config(config);
  batteryMonitorReady = batteryMonitor.begin();
}
HardwareInfo hardwareSnapshot() {
  std::lock_guard<std::mutex> guard(hardwareMutex);
  return hardwareInfo;
}
void hardwareTick(bool force = false) {
  static uint32_t last = 0;
  if (!force && millis() - last < 5000) return;
  last = millis();
  HardwareInfo value;
  if (batteryMonitorReady) {
    value.batteryMv = lroundf(batteryMonitor.getBusVoltage() * 1000);
    value.currentMa = lroundf(batteryMonitor.getShuntCurrent() * 1000);
    value.batteryPercent = scv_behavior::batteryEstimate(value.batteryMv);
    value.batteryReady = value.batteryPercent >= 0;
  }
  value.sdMounted = sdReady;
  if (sdReady) {
    value.sdTotal = SD.totalBytes();
    value.sdUsed = SD.usedBytes();
    value.sdMounted = value.sdTotal > 0 && value.sdUsed <= value.sdTotal;
  }
  value.sampled = millis();
  std::lock_guard<std::mutex> guard(hardwareMutex);
  hardwareInfo = value;
}
const char* chargeState(const HardwareInfo& info) {
  return !info.batteryReady     ? "unknown"
         : info.currentMa < -20 ? "charging"
         : info.currentMa > 20  ? "discharging"
                                : "idle";
}
String formatBytes(uint64_t value) {
  if (value >= 1024ULL * 1024 * 1024) return String(double(value) / (1024 * 1024 * 1024), 1) + " GiB";
  return String(double(value) / (1024 * 1024), 1) + " MiB";
}
void hardwareJson(JsonObject out) {
  const auto h = hardwareSnapshot();
  out["battery_percent"] = h.batteryPercent;
  out["battery_estimated"] = true;
  out["battery_mv"] = h.batteryMv;
  out["battery_current_ma"] = h.currentMa;
  out["charge_state"] = chargeState(h);
  out["sd_mounted"] = h.sdMounted;
  out["sd_total"] = h.sdTotal;
  out["sd_used"] = h.sdUsed;
  out["sd_free"] = h.sdTotal >= h.sdUsed ? h.sdTotal - h.sdUsed : 0;
  out["age_ms"] = millis() - h.sampled;
  out["version"] = SCV_FIRMWARE_VERSION;
}
bool handleDeviceQuery(const String& question) {
  String q = question;
  q.toLowerCase();
  bool battery = q.indexOf("電池") >= 0 || q.indexOf("バッテリー") >= 0 || q.indexOf("充電") >= 0 ||
                 q.indexOf("battery") >= 0;
  bool storage = q.indexOf("sd") >= 0 || q.indexOf("カード") >= 0 || q.indexOf("空き容量") >= 0;
  bool plugins = q.indexOf("プラグイン") >= 0 || q.indexOf("機能") >= 0 || q.indexOf("何ができ") >= 0 ||
                 q.indexOf("なにができ") >= 0;
  bool device = q.indexOf("本体情報") >= 0 || q.indexOf("バージョン") >= 0 || q.indexOf("version") >= 0;
  if (!battery && !storage && !plugins && !device) return false;
  const bool asking = q.indexOf("教") >= 0 || q.indexOf("？") >= 0 || q.indexOf('?') >= 0 ||
                      q.indexOf("残") >= 0 || q.indexOf("確認") >= 0 || q.indexOf("情報") >= 0 ||
                      q.indexOf("空き") >= 0 || device || q.indexOf("何ができ") >= 0 ||
                      q.indexOf("なにができ") >= 0;
  if (!asking && q != "プラグイン" && q != "バッテリー" && q != "電池" && q != "sd" && q != "battery")
    return false;
  hardwareTick(true);
  const auto h = hardwareSnapshot();
  String answer;
  if (battery || device)
    answer = h.batteryReady
                 ? String("電池は約") + h.batteryPercent + "%。" + (h.currentMa < -20 ? "充電中です。" : "")
                 : "電池はまだ確認できません。";
  if (storage || device)
    answer += h.sdMounted ? String("SDの空きは") + formatBytes(h.sdTotal - h.sdUsed) + "です。"
                          : "SDは未認識です。";
  if (device) answer = String("StackChanAKFM ") + SCV_FIRMWARE_VERSION + "。" + answer;
  if (plugins) {
    answer = "導入は本体の情報から選び、PCとUSB接続して行います。今は";
    if (scv_features::has(scv_features::AiChat)) answer += "テキスト会話、";
    if (scv_features::has(scv_features::Camera)) answer += "カメラ、";
    if (scv_features::has(scv_features::Motion)) answer += "首の操作、";
    answer += scv_features::has(scv_features::Microphone) ? "音声入力を導入済みです。" : "音声OFFです。";
  }
  say(answer);
  return true;
}
}  // namespace
