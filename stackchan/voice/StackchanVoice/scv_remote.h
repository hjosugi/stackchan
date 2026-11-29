#pragma once
#include "scv_web.h"

namespace {

WebServer personalServer(80);
String accessKey;
bool pairingVisible = true;
bool remoteStarted = false;

bool makeAccessKey() {
  uint8_t randomBytes[16];
  esp_fill_random(randomBytes, sizeof(randomBytes));
  char encoded[33];
  for (size_t i = 0; i < sizeof(randomBytes); ++i) snprintf(encoded + 2 * i, 3, "%02x", randomBytes[i]);
  if (!prefs.putString("control_key", encoded)) return false;
  accessKey = encoded;
  return true;
}

void apiError(int code, const char* message) {
  JsonDocument error;
  error["error"] = message;
  String text;
  serializeJson(error, text);
  personalServer.send(code, "application/json", text);
}

void apiCall() {
  personalServer.sendHeader("Cache-Control", "no-store");
  if (accessKey.length() != 32 || personalServer.header("Authorization") != "Bearer " + accessKey) {
    apiError(401, "本体の接続キーを確認してください");
    return;
  }
  String body = personalServer.arg("plain");
  JsonDocument args, output;
  if (body.length() > 2048 || deserializeJson(args, body) || !args.is<JsonObject>()) {
    apiError(400, "JSON オブジェクトが必要です");
    return;
  }
  String name = personalServer.uri().substring(5);
  if (name == "status") {
    deviceStatus(output);
  } else if (name == "take_photo") {
    pairingVisible = false;
    String photo;
    if (!takePhoto(photo)) { apiError(503, "カメラを利用できません"); return; }
    // JPEG は base64 データなので JSON 用の追加エスケープは不要。
    personalServer.setContentLength(photo.length() + 12);
    personalServer.send(200, "application/json", "");
    personalServer.sendContent("{\"image\":\"");
    personalServer.sendContent(photo);
    personalServer.sendContent("\"}");
    return;
  } else if (name == "move_head") {
    if (!hasBody) { apiError(409, "K151 ボディが必要です"); return; }
    if (!args["yaw"].is<int>() || !args["pitch"].is<int>() ||
        !moveHead(args["yaw"].as<int>(), args["pitch"].as<int>())) {
      apiError(400, "yaw は -90〜90、pitch は 5〜85 度です"); return;
    }
  } else if (name == "set_led") {
    if (!hasBody) { apiError(409, "K151 ボディが必要です"); return; }
    String rgb = args["rgb"] | "";
    if (rgb.length() != 6 || strspn(rgb.c_str(), "0123456789abcdefABCDEF") != 6) {
      apiError(400, "RGB を 6 桁の16進数で指定してください"); return;
    }
    setRing(strtoul(rgb.c_str(), nullptr, 16));
  } else if (name == "set_face") {
    if (!setFace(args["face"] | "")) { apiError(400, "未対応の表情です"); return; }
    pairingVisible = false;
  } else if (name == "notify" || name == "speak") {
    String message = args["text"] | "";
    message.trim();
    if (!message.length() || message.length() > 384) { apiError(400, "字幕は1〜384バイトです"); return; }
    pairingVisible = false;
    say(message);
    if (name == "speak" && !speakText(message)) { apiError(503, "読み上げに失敗しました"); return; }
  } else if (name == "listen") {
    if (!recBuffer || !openAiKey.length()) { apiError(503, "マイクまたは文字起こしの準備が必要です"); return; }
    pairingVisible = false;
    size_t count = recordUtterance(true);
    String words;
    if (!count || !transcribe(recBuffer, count, count * 1000 / kSampleRate, words)) {
      apiError(503, "音声を認識できませんでした"); return;
    }
    say(words);
    output["text"] = words;
  } else {
    apiError(404, "この操作はありません"); return;
  }
  if (output.isNull()) output["ok"] = true;
  String text;
  serializeJson(output, text);
  personalServer.send(200, "application/json", text);
}

bool startRemote() {
  if (WiFi.status() != WL_CONNECTED) return false;
  accessKey = prefs.getString("control_key", "");
  if (accessKey.length() != 32 && !makeAccessKey()) return false;
  static bool configured = false;
  if (!configured) {
    const char* headers[] = {"Authorization"};
    personalServer.collectHeaders(headers, 1);
    personalServer.on("/", HTTP_GET, []() {
      personalServer.sendHeader("Cache-Control", "no-store");
      personalServer.sendHeader("X-Frame-Options", "DENY");
      personalServer.send_P(200, "text/html; charset=utf-8", kRemoteWeb);
    });
    personalServer.onNotFound([]() {
      if (personalServer.method() == HTTP_POST && personalServer.uri().startsWith("/api/")) apiCall();
      else apiError(404, "この操作はありません");
    });
    configured = true;
  }
  personalServer.begin();
  pairingVisible = true;
  remoteStarted = true;
  return true;
}

void stopRemote() {
  if (remoteStarted) personalServer.stop();
  remoteStarted = false;
  accessKey = "";
}

}  // namespace
