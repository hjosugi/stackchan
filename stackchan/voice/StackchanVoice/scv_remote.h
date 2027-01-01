#pragma once
#include "scv_lights_policy.h"
#include "scv_remote_policy.h"
#include <ESPmDNS.h>
#include <M5StackChan.h>
#include <NimBLEDevice.h>
#include <drivers/FTServo_Arduino/src/SCSCL.h>
#include <drivers/PY32IOExpander/PY32IOExpander.hpp>
#include <esp_http_server.h>
#include <map>
#include <mutex>

namespace {
constexpr const char *kRemoteService = "9c2a0001-cc26-4a80-bb17-6a4a19ef43a1";
constexpr const char *kRemoteCommand = "9c2a0002-cc26-4a80-bb17-6a4a19ef43a1";
constexpr const char *kRemoteReply = "9c2a0003-cc26-4a80-bb17-6a4a19ef43a1";
std::mutex remoteMutex;
struct RemoteState {
  bool ready = false, active = false, stop = false, autonomous = false;
  float yaw = 0, pitch = 0, targetYaw = 0, targetPitch = 0, speed = 25;
  uint32_t lastCommand = 0;
  const char *reason = "starting";
} remoteState;
SCSCL remoteBus;
m5::PY32IOExpander_Class remotePower;
int remoteZeroYaw = 460, remoteZeroPitch = 620;
NimBLECharacteristic *remoteBleReply = nullptr;
std::map<uint16_t, String> remoteBleReplies;
std::mutex remoteBleMutex;
uint16_t remoteBleClient = BLE_HS_CONN_HANDLE_NONE;
constexpr const char *kAuthenticateFirst =
    "{\"ok\":false,\"error\":\"authenticate_first\"}";
uint32_t remoteChatId = 0;
enum class ChatState { Idle, Pending, Working, Done, Error };
ChatState remoteChatState = ChatState::Idle;
String remoteChatQuestion, remoteChatAnswer;
bool remoteResetRequested = false, remoteAnswerCached = false;
uint32_t remoteInputTokens = 0, remoteCachedTokens = 0, remoteOutputTokens = 0;

String remoteClipText(const String &text, size_t limit) {
  if (text.length() <= limit)
    return text;
  while (limit && (static_cast<uint8_t>(text[limit]) & 0xC0) == 0x80)
    --limit;
  return text.substring(0, limit) + "…";
}

void remoteChatTick() {
  if (inMenu)
    return;
  String completed, action;
  bool remoteResult = false, expired = false;
  {
    std::lock_guard<std::mutex> lock(agentMutex);
    // 返事が届いた後は、メニューや会話で受け取りが遅れても時間切れにしない
    expired = (agentPhase == AgentPhase::Queued || agentPhase == AgentPhase::Running) &&
              millis() - agentStarted > 105000;
    if (agentPhase == AgentPhase::Answered || expired) {
      completed = expired ? "PCの管理アプリが応答しなかったよ。" : agentAnswer;
      action = expired ? "" : agentAction;
      remoteResult = agentFromRemote;
      agentQuestion = agentAnswer = agentAction = "";
      agentPhase = AgentPhase::Idle;
    }
  }
  if (completed.length()) {
    say(completed, 30000);
    if (action == "sleep") { autonomyPaused = true; sleepRequested = true; }
    if (action == "wake") noteActivity();
    if (!remoteResult) recordListening(expired ? ListeningOutcome::ReplyError : ListeningOutcome::Replied);
    if (remoteResult) {
      std::lock_guard<std::mutex> guard(remoteMutex);
      remoteChatAnswer = completed;
      remoteChatState = expired ? ChatState::Error : ChatState::Done;
    }
  }
  String question;
  {
    std::lock_guard<std::mutex> guard(remoteMutex);
    if (remoteResetRequested) {
      clearConversation();
      remoteResetRequested = false;
    }
    if (remoteChatState != ChatState::Pending)
      return;
    question = remoteChatQuestion;
    remoteChatState = ChatState::Working;
  }
  bool success =
      processText(question, speakerNow(), true); // Arduino loop owns the face, memory and audio.
  {
    std::lock_guard<std::mutex> guard(remoteMutex);
    remoteChatAnswer = remoteClipText(speechBacking, 300);
    remoteAnswerCached = lastAnswerCached;
    remoteInputTokens = lastInputTokens;
    remoteCachedTokens = lastCachedTokens;
    remoteOutputTokens = lastOutputTokens;
    std::lock_guard<std::mutex> lock(agentMutex);
    if (agentPhase == AgentPhase::Idle || !agentFromRemote)
      remoteChatState = success ? ChatState::Done : ChatState::Error;
  }
}

bool remoteTokenMatches(const char *supplied) {
  if (strlen(SCV_REMOTE_TOKEN) != 64 || strlen(supplied) != 64)
    return false;
  uint8_t diff = 0;
  for (size_t i = 0; i < 64; ++i)
    diff |= supplied[i] ^ SCV_REMOTE_TOKEN[i];
  return diff == 0;
}

// 省略できる項目を読む。送られなければ今の値を保ち、値が uint16_t でなければ false。
bool readOptionalUint16(JsonVariantConst input, const char *name, uint16_t &value) {
  const JsonVariantConst field = input[name];
  if (field.isNull()) return true;
  if (!field.is<uint16_t>()) return false;
  value = field.as<uint16_t>();
  return true;
}

// センサーの動作（0.7.6 から）。起きたことの数だけ並んだ、動作の番号。送られなければ今の値を保つ。
bool readSensorActions(JsonVariantConst input, uint16_t (&actions)[scv_sensor::kEventCount]) {
  const JsonVariantConst field = input["sensor_actions"];
  if (field.isNull()) return true;
  const JsonArrayConst list = field.as<JsonArrayConst>();
  if (list.isNull() || list.size() != scv_sensor::kEventCount) return false;
  for (size_t i = 0; i < scv_sensor::kEventCount; ++i) {
    if (!list[i].is<uint16_t>()) return false;
    actions[i] = list[i].as<uint16_t>();
  }
  return true;
}

// Callbacks only change targets. All servo IO, including the deadman, has one
// owner.
String remoteRequest(const char *body, size_t size) {
  ScvJsonDocument input, output;
  const char *error = nullptr;
  if (size > 512 || deserializeJson(input, body, size))
    error = "invalid_json";
  else if (!remoteTokenMatches(input["token"] | ""))
    error = "unauthorized";
  output["id"] = input["id"] | 0;
  if (!error) {
    std::lock_guard<std::mutex> guard(remoteMutex);
    const String op = input["op"] | "";
    bool chatOperation =
        op == "chat" || op == "chat_status" || op == "chat_reset";
    bool micOperation = op == "mic_settings" || op == "mic_config" || op == "mic_calibrate" || op == "mic_cancel";
    bool screenOperation = op == "screen_settings" || op == "screen_config";
    bool behaviorOperation =
        op == "behavior_settings" || op == "behavior_config" || op == "sleep" ||
        op == "wake" || op == "autonomy_resume" || op == "autonomy_pause";
    if (op == "timer") {
      error = timerCommand(input.as<JsonObjectConst>(), output.as<JsonObject>());
    } else if (op == "agent_take" || op == "agent_reply") {
      if (!agentCommand(op, input.as<JsonObject>(), output.as<JsonObject>())) error = "invalid_job";
    } else if (op == "speaker" || op == "assistant_config") {
      const char* raw = input["name"].as<const char*>();
      String name = raw ? raw : "";
      if (!raw || (!(op == "speaker" && name.isEmpty()) && !validLabel(name))) error = "invalid_name";
      else {
        std::lock_guard<std::mutex> lock(assistantMutex);
        if (op == "speaker") { recognizedSpeaker = name; speakerSeen = millis(); }
        else { assistantName = name; assistantDirty = true; }
      }
    } else if (op == "assistant_settings") {
      // Read only.
    } else if (op == "memory" || op == "memory_delete" || op == "memory_organize" || op == "memory_summary" ||
               op == "memory_config" || op == "brain") {
      if (!scv_features::has(scv_features::Memory))
        error = "feature_not_installed";
      else if (op == "memory_config" &&
               (!input["organize_mode"].is<unsigned>() || !setOrganizeMode(input["organize_mode"].as<unsigned>())))
        error = "invalid_organize_mode";
      else if (op == "memory" &&
               (!input["index"].is<unsigned>() ||
                input["index"].as<unsigned>() >= scv_memory::Capacity))
        error = "invalid_memory_index";
      else if (op == "memory_delete" &&
               (!input["entry_id"].is<uint32_t>() ||
                !forgetFact(input["entry_id"].as<uint32_t>())))
        error = "memory_not_found";
      else if (op == "memory_organize")
        output["removed"] = organizeMemory();
    } else if (op == "behavior_config") {
      scv_behavior::Settings s = behaviorSnapshot();
      // 0.7.4 までの管理アプリは「呼ばれた後の会話」を、0.7.5 までの管理アプリはセンサーの動作を送らない。
      // 送られなければ今の値を保つ。
      if (!readOptionalUint16(input, "follow_mode", s.followMode) ||
          !readOptionalUint16(input, "follow_minutes", s.followMinutes) ||
          !readOptionalUint16(input, "wake_only", s.wakeOnly) ||
          !readOptionalUint16(input, "voice_lights", s.voiceLights) ||
          !readSensorActions(input, s.sensorActions))
        error = "invalid_behavior";
      const char *names[] = {"sleep_after_s", "dim_percent",
                             "history_mode",  "voice_mode",
                             "autonomy_mode", "autonomy_interval_s"};
      for (const char *name : names)
        if (!input[name].is<uint16_t>())
          error = "invalid_behavior";
      if (!input["sleep_enabled"].is<bool>())
        error = "invalid_behavior";
      s.sleepEnabled = input["sleep_enabled"].as<bool>();
      s.sleepAfter = input["sleep_after_s"].as<uint16_t>();
      s.dimPercent = input["dim_percent"].as<uint16_t>();
      s.historyMode = input["history_mode"].as<uint16_t>();
      s.voiceMode = input["voice_mode"].as<uint16_t>();
      s.autonomyMode = input["autonomy_mode"].as<uint16_t>();
      s.autonomyInterval = input["autonomy_interval_s"].as<uint16_t>();
      if (!error && !updateBehavior(s))
        error = "invalid_behavior";
    } else if (op == "sensor_test") {
      // 管理画面の「試す」。本体のメニュー中は動かさない。
      if (inMenu)
        error = "menu_open";
      else if (!queueSensorTest(input["event"].as<const char *>()))
        error = "invalid_sensor_event";
    } else if (op == "sensors") {
      // Read only.
    } else if (op == "sleep") {
      requestSleep();
    } else if (op == "wake") {
      noteActivity();
    } else if (op == "autonomy_pause") {
      autonomyPaused = true;
    } else if (op == "autonomy_resume") {
      if (!scv_features::has(scv_features::Autonomy) ||
          !behaviorSnapshot().autonomyMode)
        error = "feature_not_installed";
      else {
        noteActivity();
        autonomyPaused = false;
      }
    } else if (op == "device_update_ack") {
      if (!input["request_id"].is<uint32_t>() ||
          !input["state"].is<uint8_t>() ||
          !acknowledgePlugin(input["request_id"], input["state"]))
        error = "invalid_update_request";
    } else if (op == "usage" || op == "listening_stats") {
      if ((!input["from"].isNull() && !input["from"].is<uint32_t>()) ||
          (!input["to"].isNull() && !input["to"].is<uint32_t>()))
        error = "invalid_period";
    } else if (op == "history") {
      if (!input["index"].is<uint8_t>() ||
          input["index"].as<unsigned>() >= kConversationTurns)
        error = "invalid_history_index";
    } else if (op == "hardware" || op == "budget" || op == "behavior_settings" ||
               op == "device_update") {
      // These reads neither wake the face nor renew a motor command.
    } else if (op == "screen_config") {
      if (!input["font_size"].is<int>() || !input["bubble_width"].is<int>() ||
          !input["scroll_speed"].is<int>() ||
          !scv_screen::valid(input["font_size"].as<int>(),
                             input["bubble_width"].as<int>(),
                             input["scroll_speed"].as<int>()))
        error = "invalid_display";
      else
        updateScreenSettings({input["font_size"].as<uint16_t>(),
                              input["bubble_width"].as<uint16_t>(),
                              input["scroll_speed"].as<uint16_t>()});
    } else if (op == "screen_settings") {
      // Display settings are part of the base firmware.
    } else if (op == "mic_calibrate" || op == "mic_cancel") {
      if (!scv_features::has(scv_features::Microphone))
        error = "feature_not_installed";
      else if (op == "mic_cancel")
        error = cancelTrial(input["trial_id"].is<uint32_t>() ? input["trial_id"].as<uint32_t>() : 0);
      else if (!input["level_only"].is<bool>())
        error = "invalid_microphone";
      else
        error = requestTrial(input["level_only"].as<bool>());
    } else if (op == "mic_config") {
      auto source = micSnapshot().source;  // 古い管理アプリからの保存でも接続先を保つ
      if (!scv_features::has(scv_features::Microphone))
        error = "feature_not_installed";
      else if (trialBusy())
        error = "mic_busy";
      else if ((!input["source"].isNull() && !scv_mic::parseSource(input["source"].as<const char*>(), source)) ||
               !input["gain"].is<int>() || !input["sensitivity"].is<int>() ||
               !input["silence_ms"].is<int>() ||
               !input["wait_start_ms"].is<int>() ||
               !input["max_record_ms"].is<int>() ||
               !scv_mic::valid(input["gain"].as<int>(),
                               input["sensitivity"].as<int>(),
                               input["silence_ms"].as<int>(),
                               input["wait_start_ms"].as<int>(),
                               input["max_record_ms"].as<int>()))
        error = "invalid_microphone";
      else
        updateMicSettings({input["gain"].as<uint16_t>(),
                           input["sensitivity"].as<uint16_t>(),
                           input["silence_ms"].as<uint16_t>(),
                           input["wait_start_ms"].as<uint16_t>(),
                           input["max_record_ms"].as<uint16_t>(), source});
    } else if (op == "mic_settings") {
      // Query only; neither settings nor reads renew the motion deadman.
      if (!scv_features::has(scv_features::Microphone))
        error = "feature_not_installed";
    } else if (op == "chat_reset") {
      if (remoteChatState == ChatState::Pending ||
          remoteChatState == ChatState::Working)
        error = "chat_busy";
      else {
        remoteResetRequested = true;
        remoteChatAnswer = "";
        remoteChatState = ChatState::Idle;
        remoteInputTokens = remoteCachedTokens = remoteOutputTokens = 0;
        remoteAnswerCached = false;
      }
    } else if (op == "chat") {
      String text = input["text"] | "";
      text.trim();
      if (text.length() == 0 || text.length() > 280)
        error = "invalid_message";
      else if (remoteChatState == ChatState::Pending ||
               remoteChatState == ChatState::Working)
        error = "chat_busy";
      else {
        remoteChatId = input["id"] | 0;
        remoteChatQuestion = text;
        remoteChatAnswer = "";
        remoteChatState = ChatState::Pending;
      }
    } else if (op == "chat_status") {
      // Query only: never renews the servo deadman.
    } else if (op == "stop") {
      // The PC also sends stop by itself (page hidden, transport switch,
      // update), so it is not human activity and must not wake a sleeping
      // device. Interrupting a movement still pauses autonomy, so the neck
      // cannot start moving again without an explicit resume.
      if (remoteState.active)
        autonomyPaused = true;
      remoteState.active = false;
      remoteState.stop = true;
      if (remoteState.ready)
        remoteState.reason = "stopped";
    } else if (op == "heartbeat") {
      if (remoteState.active && !remoteState.autonomous)
        remoteState.lastCommand = millis();
    } else if (op == "move" || op == "home") {
      float yaw = op == "home" ? 0 : input["yaw"].as<float>();
      float pitch =
          op == "home" ? scv_remote::kPitchHome : input["pitch"].as<float>();
      float speed = input["speed"] | 25.0f;
      if (!scv_features::has(scv_features::Motion))
        error = "feature_not_installed";
      else if (!input["speed"].isNull() && !input["speed"].is<float>())
        error = "invalid_pose";
      else if (op == "move" &&
               (!input["yaw"].is<float>() || !input["pitch"].is<float>()))
        error = "invalid_pose";
      else if (!scv_remote::validPose(yaw, pitch, speed))
        error = "invalid_pose";
      else if (!remoteState.ready)
        error = "servo_unavailable";
      else {
        noteActivity();
        remoteState.autonomous = false;
        remoteState.targetYaw = yaw;
        remoteState.targetPitch = pitch;
        remoteState.speed = speed;
        remoteState.lastCommand = millis();
        remoteState.active = true;
        remoteState.stop = false;
        remoteState.reason = "moving";
      }
    } else if (op != "status")
      error = "unknown_operation";
    if (!error) {
      output["firmware"] = "stackchan-voice-remote-1";
      if (op == "timer" || op == "agent_take" || op == "agent_reply") { /* reply filled above */ }
      else if (op == "speaker" || op == "assistant_settings" || op == "assistant_config")
        assistantJson(output.as<JsonObject>());
      else if (op == "hardware")
        hardwareJson(output.as<JsonObject>());
      else if (op == "budget")
        budgetJson(output.as<JsonObject>());
      else if (op == "usage" || op == "listening_stats") {
        if (!usageJson(output.as<JsonObject>(), input["from"] | 0u,
                       input["to"] | 0u, op == "listening_stats"))
          error = "invalid_period";
      } else if (op == "history")
        conversationJson(output.as<JsonObject>(),
                         input["index"].as<unsigned>());
      else if (op == "memory_summary" || op == "memory_config")
        memorySummaryJson(output.as<JsonObject>());
      else if (op == "brain")
        brainJson(output.as<JsonObject>());
      else if (op == "memory" || op == "memory_delete" ||
               op == "memory_organize")
        memoryJson(output.as<JsonObject>(), input["index"] | 0u);
      else if (op == "device_update" || op == "device_update_ack")
        pluginRequestJson(output.as<JsonObject>());
      else if (op == "sensors" || op == "sensor_test")
        sensorsJson(output.as<JsonObject>());
      else if (behaviorOperation)
        behaviorJson(output.as<JsonObject>());
      else if (screenOperation) {
        screenSettingsJson(output.as<JsonObject>());
      } else if (micOperation) {
        micSettingsJson(output.as<JsonObject>());
        trialJson(output.as<JsonObject>());
        if (op == "mic_settings" && scv_behavior::transcribeAmbient(behaviorSnapshot()) &&
            !trialBusy() && scv_features::has(scv_features::LiveVoice))
          listeningReport.json(output.as<JsonObject>());
      } else if (chatOperation) {
        const char *states[] = {"idle", "pending", "working", "done", "error"};
        output["chat_id"] = remoteChatId;
        output["chat_state"] = states[static_cast<int>(remoteChatState)];
        output["answer"] = remoteChatAnswer;
        output["input_tokens"] = remoteInputTokens;
        output["cached_input_tokens"] = remoteCachedTokens;
        output["output_tokens"] = remoteOutputTokens;
        output["answer_cached"] = remoteAnswerCached;
      } else {
        output["servo_ready"] = remoteState.ready;
        output["active"] = remoteState.active;
        output["yaw"] = remoteState.yaw;
        output["pitch"] = remoteState.pitch;
        output["reason"] = remoteState.reason;
        output["wifi_connected"] = WiFi.status() == WL_CONNECTED;
        output["wifi_ip"] = WiFi.localIP().toString();
        output["voice_agent"] = true;
        output["version"] = SCV_FIRMWARE_VERSION;
        output["timer_rev"] = timerRevision();
        output["build_id"] = SCV_BUILD_ID;
        output["plugins_mask"] = scv_features::Mask;
        output["microphone_running"] = M5.Mic.isRunning();
        output["hands_free"] = scv_behavior::callListens(behaviorSnapshot().voiceMode);
        output["wake_word"] = wakeWordState();
        output["wake_hits"] = wakeWord.hits.load();
        output["loop_age_ms"] = millis() - loopBeat.load();
        output["loop_stage"] = voiceStage();
        output["menu_open"] = inMenu.load();
        output["asleep"] = asleep.load();
        output["speech_visible"] = !asleep && speechExpires != 0;
      }
    }
  }
  output["ok"] = error == nullptr;
  if (error)
    output["error"] = error;
  // 長い呼び名などで BLE の上限を超える場合も、設定と感度テストの結果は必ず返す。
  if (output["listening"].is<JsonObject>() && measureJson(output) > 512) output.remove("listening");
  if (!output["week_limit"].isNull() && measureJson(output) > 512) {
    output.remove("chat_model");
    output.remove("stt_model");
  }
  for (const char *field : {"answer", "text", "question"}) {
    if (measureJson(output) <= 512 || !output[field].is<String>())
      continue;
    const String answer = output[field].as<String>();
    output[field] = "";
    if (measureJson(output) + 3 <= 512) {
      const size_t budget = 512 - measureJson(output) - 3;
      output[field] =
          answer.substring(0, scv_remote::jsonPrefix(answer.c_str(),
                                                     answer.length(), budget)) +
          "…";
    }
  }
  if (measureJson(output) > 512) {
    output.clear();
    output["id"] = input["id"] | 0;
    output["ok"] = false;
    output["error"] = "reply_too_large";
  }
  String result;
  serializeJson(output, result);
  return result;
}

class RemoteBleCommands : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *characteristic,
               NimBLEConnInfo &info) override {
    {
      std::lock_guard<std::mutex> guard(remoteBleMutex);
      if (info.getConnHandle() != remoteBleClient)
        return;
    }
    auto body = characteristic->getValue();
    String reply = remoteRequest(body.c_str(), body.length());
    std::lock_guard<std::mutex> guard(remoteBleMutex);
    remoteBleReplies[info.getConnHandle()] = reply;
  }
};
class RemoteBleReplies : public NimBLECharacteristicCallbacks {
  void onRead(NimBLECharacteristic *characteristic,
              NimBLEConnInfo &info) override {
    std::lock_guard<std::mutex> guard(remoteBleMutex);
    const auto found = remoteBleReplies.find(info.getConnHandle());
    characteristic->setValue(found == remoteBleReplies.end()
                                 ? String(kAuthenticateFirst)
                                 : found->second);
  }
};
class RemoteBleServer : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *server, NimBLEConnInfo &info) override {
    bool reject;
    {
      std::lock_guard<std::mutex> guard(remoteBleMutex);
      reject = remoteBleClient != BLE_HS_CONN_HANDLE_NONE;
      if (!reject) {
        remoteBleClient = info.getConnHandle();
        remoteBleReply->setValue(kAuthenticateFirst);
      }
    }
    // NimBLE long reads share the characteristic buffer. One PC at a time also
    // prevents interleaved Read Blob requests from mixing different replies.
    if (reject)
      server->disconnect(info.getConnHandle());
  }
  void onDisconnect(NimBLEServer *, NimBLEConnInfo &info, int) override {
    {
      std::lock_guard<std::mutex> guard(remoteBleMutex);
      remoteBleReplies.erase(info.getConnHandle());
      if (remoteBleClient == info.getConnHandle()) {
        remoteBleClient = BLE_HS_CONN_HANDLE_NONE;
        remoteBleReply->setValue(kAuthenticateFirst);
      }
    }
    // The shared deadman expires commands on either transport. A BLE status
    // client disconnecting must not cancel a different, active Wi-Fi
    // controller.
    NimBLEDevice::startAdvertising();
  }
};

esp_err_t remoteHttpRequest(httpd_req_t *request) {
  if (request->content_len <= 0 || request->content_len > 512) {
    httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                        "invalid request length");
    return ESP_OK;
  }
  char body[513];
  size_t received = 0;
  while (received < request->content_len) {
    int n = httpd_req_recv(request, body + received,
                           request->content_len - received);
    if (n <= 0)
      return ESP_FAIL;
    received += n;
  }
  body[received] = 0;
  String reply = remoteRequest(body, received);
  httpd_resp_set_type(request, "application/json");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_send(request, reply.c_str(), reply.length());
}

bool remoteReadAngles(float &yaw, float &pitch) {
  int y = 0, p = 0, reads = 0;
  if (!scv_remote::readPositionPair(
          [&](int id) {
            ++reads;
            return remoteBus.ReadPos(id);
          },
          y, p)) {
    Serial.printf("SCV_SERVO feedback_failed uart_error=%d\n",
                  int(remoteBus.getLastError()));
    return false;
  }
  if (reads > 2)
    Serial.println("SCV_SERVO feedback_recovered");
  yaw = (y - remoteZeroYaw) * 0.3125f;
  pitch = (p - remoteZeroPitch) * 0.3125f;
  return true;
}
bool remoteWriteAngles(float yaw, float pitch) {
  int y = constrain(lroundf(remoteZeroYaw + yaw * 3.2f), 0L, 1000L);
  int p = constrain(lroundf(remoteZeroPitch + pitch * 3.2f), 0L, 1000L);
  // Short, finite position moves; never use continuous rotation.
  return remoteBus.WritePos(1, y, 40, 0) > 0 &&
         remoteBus.WritePos(2, p, 40, 0) > 0;
}
// 左右6個ずつのランプ。サーボと同じ拡張ICなので書き込みは所有タスクでまとめて行う。
// マイクやHTTPの完了を待たずに満了を知らせる。変化がなければI2Cに触らない。
void updateStatusLights() {
  if (!timerLedsReady) return;
  static scv_lights::Pattern previous{0, 7};
  unsigned count;
  scv_timer::State state;
  {
    std::lock_guard<std::mutex> lock(timerMutex);
    const uint32_t now = millis();
    updateTimerLocked(now);
    state = deskTimer.state;
    count = deskTimer.segments(now);
  }
  const auto pattern = scv_lights::choose(state, count, behaviorSnapshot().voiceLights, voiceStage());
  if (previous == pattern) return;
  previous = pattern;
  uint8_t pixels[24] = {};
  for (unsigned i = 0; i < 12; ++i) if (i % 6 < pattern.count) {
    pixels[i * 2] = pattern.color & 255;
    pixels[i * 2 + 1] = pattern.color >> 8;
  }
  remotePower.setLedData(pixels, sizeof(pixels));
  remotePower.refreshLeds();
}

void remoteMotorTask(void *) {
  bool wasActive = false;
  float commandYaw = 0, commandPitch = 0;
  uint32_t lastRead = 0;
  for (;;) {
    {
      std::lock_guard<std::mutex> guard(remoteMutex);
      if (remoteState.ready) {
        if (millis() - lastRead >= 100 || remoteState.stop ||
            (remoteState.active && !wasActive)) {
          lastRead = millis();
          if (!remoteReadAngles(remoteState.yaw, remoteState.pitch)) {
            remoteState.ready = false;
            remoteState.active = false;
            remoteState.reason = "servo_feedback_lost";
            remotePower.digitalWrite(0, false);
          }
        }
        if (remoteState.active &&
            (remoteState.autonomous
                 ? scv_behavior::stopAutonomy(millis(), remoteState.lastCommand,
                                              autonomyPaused, asleep)
                 : scv_remote::expired(millis(), remoteState.lastCommand))) {
          remoteState.active = false;
          remoteState.stop = true;
          remoteState.reason =
              remoteState.autonomous ? "autonomy_paused" : "connection_timeout";
        }
        if (remoteState.ready && remoteState.stop) {
          if (!remoteWriteAngles(remoteState.yaw, remoteState.pitch)) {
            remoteState.ready = false;
            remoteState.active = false;
            remoteState.reason = "servo_write_failed";
            remotePower.digitalWrite(0, false);
          }
          remoteState.stop = false;
        }
        if (remoteState.ready && remoteState.active) {
          if (!wasActive) {
            commandYaw = remoteState.yaw;
            commandPitch = remoteState.pitch;
            remoteBus.EnableTorque(1, 1);
            remoteBus.EnableTorque(2, 1);
          }
          float step = remoteState.speed * 0.02f;
          commandYaw =
              scv_remote::approach(commandYaw, remoteState.targetYaw, step);
          commandPitch =
              scv_remote::approach(commandPitch, remoteState.targetPitch, step);
          if (!remoteWriteAngles(commandYaw, commandPitch)) {
            remoteState.ready = false;
            remoteState.active = false;
            remoteState.reason = "servo_write_failed";
            remotePower.digitalWrite(0, false);
          } else if (scv_remote::arrived(commandYaw, commandPitch,
                                         remoteState.targetYaw,
                                         remoteState.targetPitch,
                                         remoteState.yaw, remoteState.pitch)) {
            remoteState.active = false;
            remoteState.reason = "at_target";
          }
        }
      }
      wasActive = remoteState.active;
    }
    updateStatusLights();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void autonomyTick() {
  const auto s = behaviorSnapshot();
  if (!scv_features::has(scv_features::Autonomy) || !s.autonomyMode ||
      autonomyPaused || asleep || inMenu || speechExpires)
    return;
  if (millis() - lastProactiveMs < s.autonomyInterval * 1000UL)
    return;
  lastProactiveMs = millis();
  std::lock_guard<std::mutex> guard(remoteMutex);
  if (remoteChatState == ChatState::Pending ||
      remoteChatState == ChatState::Working || remoteState.active)
    return;
  emote(random(2) ? Expression::Happy : Expression::Neutral, random(-4, 5), 0,
        random(-3, 4) / 10.0f);
  say("", 0);
  if (s.autonomyMode == 2 && remoteState.ready &&
      scv_behavior::nearHome(remoteState.yaw, remoteState.pitch)) {
    remoteState.targetYaw = random(-8, 9);
    remoteState.targetPitch = random(0, 7);
    remoteState.speed = 8;
    remoteState.lastCommand = millis();
    remoteState.autonomous = true;
    remoteState.active = true;
    remoteState.stop = false;
    remoteState.reason = "autonomous";
  }
}

void remoteBegin() {
  if (strlen(SCV_REMOTE_TOKEN) != 64)
    return; // CI / unconfigured builds stay disabled.
  remoteState.reason = "not_installed";
  if (scv_features::has(scv_features::Motion)) {
    bool powerReady = false;
    for (int i = 0; i < 6 && !powerReady; ++i) {
      powerReady = remotePower.begin();
      if (!powerReady)
        delay(200);
    }
    remoteState.reason = "servo_power_unavailable";
    Serial.printf("SCV_SERVO board=%d power=%d\n", int(M5.getBoard()),
                  int(powerReady));
    if (powerReady) {
      remotePower.setDirection(13, true);
      remotePower.setPullMode(13, true);
      remotePower.setDriveMode(13, false);
      remotePower.setLedCount(12);
      timerLedsReady = true;
      remotePower.setDirection(0, true);
      remotePower.setPullMode(0, true);
      remotePower.digitalWrite(0, true);
      delay(500);
      remoteState.reason = "servo_uart_failed";
      if (remoteBus.begin(UART_NUM_1, 1000000, 6, 7)) {
        remoteBus.IOTimeOut = 20;
        // Reuse factory calibration without rewriting NVS or servo EEPROM.
        Preferences calibration;
        calibration.begin("servo", true);
        remoteZeroYaw = calibration.getInt("zero_pos_1", 460);
        remoteZeroPitch = calibration.getInt("zero_pos_2", 620);
        calibration.end();
        remoteBus.EnableTorque(1, 0);
        remoteBus.EnableTorque(2, 0);
        bool calibrationValid = remoteZeroYaw >= 192 && remoteZeroYaw <= 808 &&
                                remoteZeroPitch >= 0 && remoteZeroPitch <= 760;
        // Refuse wheel/PWM mode: position commands would not be safe there.
        bool feedback = false;
        for (int attempt = 0; attempt < 8 && !feedback; ++attempt) {
          feedback = remoteReadAngles(remoteState.yaw, remoteState.pitch);
          if (!feedback)
            delay(100);
        }
        int yawLimit = remoteBus.readWord(1, SCSCL_MAX_ANGLE_LIMIT_L);
        int pitchLimit = remoteBus.readWord(2, SCSCL_MAX_ANGLE_LIMIT_L);
        bool positionMode = yawLimit > 0 && pitchLimit > 0;
        Serial.printf("SCV_SERVO power_pin=%d uart_error=%d\n",
                      int(remotePower.getWriteValue(0)),
                      int(remoteBus.getLastError()));
        Serial.printf(
            "SCV_SERVO zero=%d,%d limit=%d,%d feedback=%d angle=%.1f,%.1f\n",
            remoteZeroYaw, remoteZeroPitch, yawLimit, pitchLimit, int(feedback),
            remoteState.yaw, remoteState.pitch);
        remoteState.ready = calibrationValid && positionMode && feedback;
        remoteState.reason = !calibrationValid ? "servo_calibration_invalid"
                             : !feedback       ? "servo_feedback_unavailable"
                             : !positionMode   ? "servo_position_mode_required"
                                               : "idle";
      }
      if (!remoteState.ready)
        remotePower.digitalWrite(0, false);
    }
    if (xTaskCreate(remoteMotorTask, "scv_remote_motor", 4096, nullptr, 2,
                    nullptr) != pdPASS) {
      remoteState.ready = false;
      remoteState.reason = "motor_task_failed";
      timerLedsReady = false;
      if (powerReady)
        remotePower.digitalWrite(0, false);
    }
  }
  // 常駐する BLE と HTTP サーバーの通常の確保だけを外部 RAM に寄せ、WakeNet とマイク用の内部 RAM を残す。
  // DMA やタスクスタックのように内部 RAM を指定する確保には影響しない。
  PreferPsram psram;
  if (scv_features::has(scv_features::Bluetooth)) {
    NimBLEDevice::init("Stackchan Remote");
    NimBLEDevice::setMTU(512);
    auto *server = NimBLEDevice::createServer();
    server->setCallbacks(new RemoteBleServer());
    auto *service = server->createService(kRemoteService);
    remoteBleReply =
        service->createCharacteristic(kRemoteReply, NIMBLE_PROPERTY::READ);
    remoteBleReply->setValue(kAuthenticateFirst);
    remoteBleReply->setCallbacks(new RemoteBleReplies());
    auto *command =
        service->createCharacteristic(kRemoteCommand, NIMBLE_PROPERTY::WRITE);
    command->setCallbacks(new RemoteBleCommands());
    auto *advertising = NimBLEDevice::getAdvertising();
    advertising->addServiceUUID(kRemoteService);
    advertising->enableScanResponse(true);
    advertising->setName("Stackchan Remote");
    NimBLEDevice::startAdvertising();
  }
  httpd_handle_t http = nullptr;
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.stack_size = 6144;
  config.recv_wait_timeout = 1;
  config.lru_purge_enable = true;
  if (httpd_start(&http, &config) == ESP_OK) {
    httpd_uri_t endpoint = {};
    endpoint.uri = "/api/remote";
    endpoint.method = HTTP_POST;
    endpoint.handler = remoteHttpRequest;
    httpd_register_uri_handler(http, &endpoint);
  }
  if (MDNS.begin("stackchan-voice"))
    MDNS.addService("scv-remote", "tcp", 80);
  Serial.printf("SCV_REMOTE_STARTED servo=%s ble=Stackchan Remote\n",
                remoteState.ready ? "ready" : "unavailable");
}
} // namespace
