#pragma once
#include "scv_calibration_policy.h"

namespace {
// HTTP/BLE は開始・中止の予約と進捗の読み出しだけ。録音と送信は loop に限る。
struct MicTrial {
  uint32_t id = 0, queuedAt = 0, room = 0, peak = 0, sttMs = 0;
  unsigned levels = 0, suggested = 0;
  bool levelOnly = false, busy = false, cancel = false, sending = false;
  String name;
  const char* state = "idle";
};
std::mutex trialMutex;
MicTrial trial;

bool trialBusy() {
  std::lock_guard<std::mutex> lock(trialMutex);
  return trial.busy;
}
const char* requestTrial(bool levelOnly) {
  if (inMenu) return "menu_open";
  if (!behaviorSnapshot().voiceMode) return "voice_off";
  std::lock_guard<std::mutex> lock(trialMutex);
  if (trial.busy) return "mic_busy";
  const uint32_t id = trial.id + 1;
  trial = {};
  trial.id = id ? id : 1;
  trial.name = robotName();
  trial.queuedAt = millis();
  trial.state = "queued";
  trial.levelOnly = levelOnly;
  trial.busy = true;
  return nullptr;
}
const char* cancelTrial(uint32_t id) {
  std::lock_guard<std::mutex> lock(trialMutex);
  if (!trial.busy || trial.sending || id != trial.id) return "trial_ended";
  trial.cancel = true;
  trial.state = "stopping";
  return nullptr;
}
void trialJson(JsonObject out) {
  std::lock_guard<std::mutex> lock(trialMutex);
  JsonObject t = out["calibration"].to<JsonObject>();
  t["id"] = trial.id;
  t["state"] = trial.state;
  t["name"] = trial.busy ? trial.name : robotName();
  t["level_only"] = trial.levelOnly;
  t["room"] = trial.room;
  t["peak"] = trial.peak;
  t["levels"] = trial.levels;
  t["suggested"] = trial.suggested;
  t["stt_ms"] = trial.sttMs;
}

constexpr size_t kTrialSamples = 5 * kSampleRate;
static_assert(kTrialSamples + kChunkSamples <= kMaxSamples);
bool trialStopped() {
  std::lock_guard<std::mutex> lock(trialMutex);
  return trial.cancel || !behaviorSnapshot().voiceMode;
}

// 呼びかけと同じ左右の平均と録音音量で測る。準備中の音は文字起こしに含めない。
const char* runTrial(const scv_mic::Settings& settings, bool levelOnly) {
  wakeWordRelease();
  M5.Speaker.end();
  if (!startMic()) return "mic_error";
  constexpr size_t settle = kMicSettleMs * kSampleRate / 1000 / kChunkSamples;
  constexpr size_t quiet = kSampleRate / kChunkSamples;
  constexpr size_t start = settle + quiet;
  uint32_t room = 0, peak = 0, clipped = 0;
  for (size_t block = 0; block < start + kTrialSamples / kChunkSamples; ++block) {
    if (trialStopped()) return "cancelled";
    if (block == start) {
      loopStage = "mic_record";
      room /= quiet;
      say(levelOnly ? String("話してね") : robotName() + "、おはよう", 5500);
      std::lock_guard<std::mutex> lock(trialMutex);
      trial.state = "recording";
      trial.room = room;
    }
    loopBeat = millis();
    const size_t offset = block < start ? 0 : (block - start) * kChunkSamples;
    int16_t* buffer = recBuffer + offset;
    if (!M5.Mic.record(buffer, 2 * kChunkSamples, kSampleRate, true)) return "mic_error";
    while (M5.Mic.isRecording()) delay(1);
    if (block < settle) continue;
    for (size_t i = 0; i < kChunkSamples; ++i) {
      const int32_t mix = (int32_t(buffer[2 * i]) + buffer[2 * i + 1]) / 2;
      buffer[i] = scv_mic::amplify(int16_t(mix), settings.gain);
      if (block >= start && (buffer[i] == 32767 || buffer[i] == -32768)) ++clipped;
    }
    const uint32_t level = uint32_t(chunkRms(buffer, kChunkSamples));
    if (block < start) room += level;
    else {
      peak = std::max(peak, level);
      std::lock_guard<std::mutex> lock(trialMutex);
      trial.peak = peak;
    }
  }
  M5.Mic.end();
  if (trialStopped()) return "cancelled";
  if (clipped >= kTrialSamples / 1000) return "clipped";
  if (!scv_calibration::aboveRoom(1, room, settings.source) || (room > 100 && peak < room * 2)) return "noisy";
  const auto comparison = scv_calibration::compare(recBuffer, kTrialSamples, room, settings);
  {
    std::lock_guard<std::mutex> lock(trialMutex);
    trial.levels = comparison.detected;
    if (!comparison.sensitivity) return "quiet";
    if (levelOnly) return "measured";
    if (trial.cancel || !behaviorSnapshot().voiceMode || trial.name != robotName()) return "cancelled";
    trial.sending = true;
    trial.state = "recognizing";
  }
  loopStage = "mic_transcribe";
  say("聞き取り中…");
  const auto& segment = comparison.chosen;
  const uint32_t started = millis();
  String heard;
  bool received = false;
  transcribe(recBuffer + segment.offset, segment.length, segment.length * 1000 / kSampleRate, heard, &received);
  const uint32_t elapsed = millis() - started;
  std::lock_guard<std::mutex> lock(trialMutex);
  trial.sttMs = elapsed;
  if (!received) return "stt_error";
  if (heard.isEmpty()) return "empty";
  trimSpeech(heard);
  trimSpeech(heard);  // 引用符の内側に句点があるときも外す。
  if (trial.name != robotName() ||
      !scv_calibration::matches(foldReading(heard).c_str(), foldReading(trial.name).c_str())) return "mismatch";
  trial.suggested = comparison.sensitivity;
  return "matched";
}

bool calibrationTick() {
  bool levelOnly;
  {
    std::lock_guard<std::mutex> lock(trialMutex);
    if (!trial.busy) return false;
    if (trial.cancel || inMenu || !behaviorSnapshot().voiceMode || millis() - trial.queuedAt > 10000) {
      trial.state = trial.cancel ? "cancelled" : "unavailable";
      trial.busy = false;
      return true;
    }
    trial.state = "preparing";
    levelOnly = trial.levelOnly;
  }
  loopStage = "mic_test";
  noteActivity();
  behaviorTick(false);
  lastSentSamples = 0;
  say("静かにしてね");
  const char* result = recBuffer ? runTrial(micSnapshot(), levelOnly) : "mic_error";
  loopStage = "mic_test";
  if (M5.Mic.isRunning()) M5.Mic.end();
  if (recBuffer) memset(recBuffer, 0, (kTrialSamples + kChunkSamples) * sizeof(int16_t));
  {
    std::lock_guard<std::mutex> lock(trialMutex);
    trial.state = trial.cancel ? "cancelled" : result;
    trial.busy = false;
  }
  say(!strcmp(result, "matched") ? "聞き取れたよ！" : "テスト終了", 2500);
  return true;
}

// Wi-Fi がなくても呼びかけ待機中に USB で入力を切り替えられる。音量テストだけを予約する。
bool microphoneSerialCommand(const char* command) {
  ScvJsonDocument reply;
  bool queued = false;
  if (!strcmp(command, "status")) {
    reply["version"] = SCV_FIRMWARE_VERSION;
    reply["build_id"] = SCV_BUILD_ID;
    reply["plugins_mask"] = scv_features::Mask;
    reply["wifi_connected"] = WiFi.status() == WL_CONNECTED;
    reply["voice_mode"] = behaviorSnapshot().voiceMode;
    micSettingsJson(reply.as<JsonObject>());
    {
      std::lock_guard<std::mutex> lock(trialMutex);
      reply["test"] = trial.state;
      reply["room"] = trial.room;
      reply["peak"] = trial.peak;
      reply["levels"] = trial.levels;
    }
    const uint32_t date = scv_usage::fromDay(currentUsageDay());
    usageJson(reply["stats"].to<JsonObject>(), date, date, true);
    if (wakeAudioLast.chunks) {
      auto audio = reply["audio"].to<JsonObject>();
      audio["chunks"] = wakeAudioLast.chunks;
      audio["rms_min"] = wakeAudioLast.rmsMin;
      audio["rms_max"] = wakeAudioLast.rmsMax;
      audio["diff"] = wakeAudioLast.diffMax;
      audio["clip"] = wakeAudioLast.clipped;
      audio["gaps"] = wakeAudioLast.gaps;
    }
  } else {
    auto settings = micSnapshot();
    const bool level = !strcmp(command, "level");
    if (!level && !scv_mic::parseSource(command, settings.source)) reply["error"] = "invalid_source";
    else if (const char* error = requestTrial(true)) reply["error"] = error;
    else {
      if (!level) updateMicSettings(settings);
      queued = true;
      reply["queued"] = true;
    }
  }
  Serial.print("SCV_MIC ");
  serializeJson(reply, Serial);
  Serial.println();
  return queued;
}
}  // namespace
