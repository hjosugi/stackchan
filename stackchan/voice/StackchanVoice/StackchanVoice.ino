// AKFW: K151の顔・テキスト会話・遠隔操作ファームウェア。
// 標準は音声OFF。プラグイン構成はscv_features.h、使い方はMkDocsを参照。
// 長押しで会話・マイク・表示の設定を開く。回答は吹き出しに表示する。

#include <ArduinoJson.h>
#include <memory>
#include <Avatar.h>
#include <HTTPClient.h>
#include <M5Unified.h>
#include <Preferences.h>
#include <SD.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_system.h>  // esp_random()
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>
#include <mbedtls/platform.h>

#if __has_include("stackchan_voice_secrets.h")
#include "stackchan_voice_secrets.h"
#else
#include "stackchan_voice_secrets.example.h"
#endif
#include "scv_features.h"
#include "scv_json.h"
#include "scv_voice_policy.h"

using namespace m5avatar;

// 単一translation unitを機能ごとのモジュールヘッダへ分割している。
// 各ヘッダは #pragma once の後、自身を無名namespaceで包む（同一TU内の
// 複数の無名namespaceは同じ名前空間を共有するのでグローバルは相互に見える）。
// 依存順（定義は使用より前）に include すること。
#include "scv_globals.h"       // 定数・Endpoint表・小さなグローバル
#include "scv_sensor_hw.h"      // 頭のタッチ・ゆれ・手かざし・明るさを別タスクで読み、起きたことをキューへ入れる
#include "scv_mic.h"           // 本体・管理画面で共有するマイク設定
#include "scv_screen.h"        // 吹き出し・文字サイズ
#include "scv_display.h"       // say/showStatus/showAnswer と表情・モーション
#include "scv_behavior.h"      // 待機・履歴・音声・自律モード
#include "scv_usage.h"         // usage/予算(NVS)
#include "scv_device_info.h"   // 電池・SDの実測値と本体情報への質問
#include "scv_cache.h"         // SDキャッシュ + SHA
#include "scv_http.h"          // buildUrl/httpPost
#include "scv_memory.h"        // 自己学習メモリ
#include "scv_personality.h"   // 個性・感性（学習）
#include "scv_chat.h"          // 会話の文脈とキャッシュ利用量
#include "scv_assistant.h"
#include "scv_voice_agent.h"
#include "scv_chat_request.h"   // 会話データを組み立て、送信前に一時領域を解放
#include "scv_wakeword.h"      // 本体で「ハイ、スタックチャン」を聞き取り、話し声を切り出す（esp-sr WakeNet9）
#include "scv_audio.h"         // 録音・WAV・音声認識
#include "scv_plugin.h"        // 本体で選んだ構成をPCへ渡す
#include "scv_menu.h"          // 設定/自発/メニュー
#include "scv_calibration.h"   // マイクの音量測定と指定文のテスト
#include "scv_timer.h"         // 本体で数えるタイマーと用件
#include "scv_conversation.h"  // 返事（LLM）と、タップ・呼びかけ・名前なしの続きの会話
#include "scv_sensors.h"       // キューから取り出した起きたことに、選んだ動作をする
#include "scv_remote.h"        // Wi-Fi / BLE遠隔操作（音声処理とは別タスク）
#include "scv_video.h"         // 本体の顔とカメラを認証付きHTTPで配信
#include "scv_cloudface.h"     // PCなしの顔照合（RapidAPI、任意）

bool wifiStarted = false;
void wifiTick() {
  static bool wasConnected = false, clockSet = false;
  static uint32_t lastAttempt = 0, lastClockTry = 0;
  if (!wifiStarted) return;
  if (WiFi.status() != WL_CONNECTED) {
    wasConnected = clockSet = false;
    if (millis() - lastAttempt >= 30000) {
      lastAttempt = millis();
      WiFi.reconnect();
    }
    return;
  }
  // 時計は configTime だけで合わせる。つながった直後に名前を引けなかったら、30秒ごとに引き直す
  // （引き直さないと、次に Wi-Fi が切れるまで時刻が1970年のままで、記憶や使用量の日付が付かない）。
  if (wasConnected && (clockSet || millis() - lastClockTry < 30000)) return;
  lastClockTry = millis();
  // Core 3.3.8 can clear DNS callbacks outside the lwIP lock during HTTPS lookup
  // (arduino-esp32 #13055). Give SNTP a resolved address so it has no pending DNS.
  static String ntpAddress;
  IPAddress ntp;
  if (WiFi.hostByName("ntp.nict.jp", ntp) || WiFi.hostByName("pool.ntp.org", ntp)) {
    ntpAddress = ntp.toString();
    configTime(9 * 3600, 0, ntpAddress.c_str());  // JST。月次リセット判定用
    clockSet = true;
  }
  if (wasConnected) return;
  wasConnected = true;
  Serial.printf("SCV_REMOTE_READY wifi=%s mdns=stackchan-voice.local\n", WiFi.localIP().toString().c_str());
}

void setup() {
  auto cfg = M5.config();
  cfg.internal_mic = scv_features::has(scv_features::Microphone);
  cfg.internal_spk = false;  // 音声出力は使わない
  M5.begin(cfg);
  // BLE + camera use internal RAM; TLS buffers can safely use K151's PSRAM.
  if (psramFound()) mbedtls_platform_set_calloc_free(
      [](size_t count, size_t size) -> void* {
        return heap_caps_calloc(count, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      }, heap_caps_free);
  M5.Display.setRotation(1);
  Serial.begin(115200);
  if (scv_features::has(scv_features::Camera) && strlen(SCV_REMOTE_TOKEN) == 64) videoCameraReady = videoCameraBegin();

  // StackChanの顔を起動（別タスクで常時描画）。テキストは小さな吹き出しに出す。
  avatar.init();
  avatar.setSpeechFont(&fonts::lgfxJapanGothic_12);  // 少し大きめ（吹き出しはBalloon側で小さく）
  poseReset();

  if (scv_features::has(scv_features::Microphone)) {
    recBuffer = static_cast<int16_t*>(ps_malloc(kMaxSamples * sizeof(int16_t)));
    if (!recBuffer) {
      Serial.println("SCV_SETUP ps_malloc failed for recBuffer");
      showStatus("録音バッファの確保に失敗しました。", TFT_RED);
    }
  }
  prefs.begin("dsv", false);
  assistantName = prefs.getString("robot_name", "スタックちゃん");
  loadMicSettings();
  loadScreenSettings();
  loadBehavior();
  loadUsageLedger();
  loadBudget();
  loadSettings();
  loadConversation();
  sdReady = SD.begin();
  hardwareBegin(); hardwareTick(true);
  deskTimer.revision = esp_random();  // 再起動前の画面からの古い操作を拒否
  sensorsBegin();
  loadMemory(); memoryTick();  // 長期記憶と、きぶんなど自分のパラメーター
  randomSeed(esp_random());  // 気まぐれ用の乱数を実機ごとにばらす

  if (!configUsable()) {
    showStatus("設定が必要です。build.shで生成してください。", TFT_RED);
    return;
  }

  showStatus("Wi-Fi接続中…");
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(SCV_WIFI_SSID, SCV_WIFI_PASSWORD);
  wifiStarted = true;
  // 常駐する BLE・HTTP サーバーの通常の確保は、各関数の中で外部 RAM に寄せる（WakeNet とマイク用の内部 RAM を残す）。
  // サーボの起動待ちや Wi-Fi の接続中は寄せない。
  remoteBegin();  // Wi-Fi接続に失敗した場合もBLEで操作・状態確認できる
  videoBegin();
  uint32_t deadline = millis() + 20000;
  while (WiFi.status() != WL_CONNECTED && static_cast<int32_t>(deadline - millis()) > 0) delay(100);
  wifiTick();

  if (scv_features::has(scv_features::Memory)) memTrim();
  backendLocal = SCV_PREFER_LOCAL;  // 既定モード。実行中は上部タップで切替可。
  if (WiFi.status() != WL_CONNECTED) {
    showStatus("Wi-Fiに再接続中。Bluetoothで操作できます。", TFT_RED);
    return;
  }
  // 話し始め方を案内する。頭のタッチで聞く設定なら頭、そうでなく画面のタップで聞くなら画面。
  const auto behavior = behaviorSnapshot();
  const uint16_t voice = behavior.voiceMode;
  String ways;
  if (voice && headReady && behavior.sensorActions[scv_sensor::HeadTap] == scv_sensor::Listen)
    ways = "あたまを さわる";
  else if (scv_behavior::tapListens(voice))
    ways = "がめんを タッチする";
  // 呼び名だけで呼べる（文字起こしで探す）。本体の中では「ハイ、スタックチャン」も聞き取る。
  if (scv_behavior::callListens(voice))
    ways += String(ways.isEmpty() ? "「" : "か、「") +
            (behavior.wakeOnly ? String("ハイ、スタックチャン") : robotName()) + "」と よぶ";
  say(ways.isEmpty() ? String("こんにちは。ながおしで せっていを ひらくよ。")
                     : "こんにちは。" + ways + "と はなせるよ。ながおしで せってい。");
}

// 画面に触れた（指が触れている間だけ loop から呼ぶ）。メニュー中は触った行を切り替える。メニューを
// 閉じているときは、短く触ると話しかけるか起こし、700ms 押し続けると設定メニューを開く。
void handleScreenTouch() {
  loopStage = "touch";
  const bool wasAsleep = asleep;
  noteActivity(); behaviorTick(inMenu);
  auto detail = M5.Touch.getDetail();

  if (inMenu) {
    // メニュー中: 触った項目を切替。「とじる」で保存して終了。
    menuTouch(detail.x, detail.y);
  } else {
    // 画面を短タップ=話しかける / 長押し(700ms)=設定メニュー。
    uint32_t pressStart = millis();
    while (M5.Touch.getCount() > 0 && millis() - pressStart < 700) {
      M5.update();
      delay(10);
    }
    if (M5.Touch.getCount() > 0) {
      inMenu = true;
      menuPage = 0;
      menuIndex = 0;
      avatarFrameGate.pause();  // LCDや設定ロックを保持したままタスクを止めない
      drawMenuPanel();
    } else {
      if (dismissTimer()) { say(""); moodHappy(); return; }
      // 触った側へ顔を向けて話しかける。
      g_listenGazeH = (160.0f - detail.x) / 160.0f * 0.6f;
      if (wasAsleep) poseReset();
      // 眠っていても、タップで話す設定なら起きてそのまま聞く（起こすだけのタップで話し声を捨てない）。
      if (scv_features::has(scv_features::Microphone) && scv_behavior::tapListens(behaviorSnapshot().voiceMode))
        handleInteraction();
      else if (wasAsleep) say("");
      else if (scv_behavior::callListens(behaviorSnapshot().voiceMode))
        say(behaviorSnapshot().wakeOnly ? String("「ハイ、スタックチャン」と よんでね。")
                                       : String("「") + robotName() + "」と よんでね。");
      else { moodHappy(); say("ながおしで せっていを ひらけるよ。"); }
    }
  }

  // 誤連打防止: 指を離すまで待つ
  while (M5.Touch.getCount() > 0) {
    M5.update();
    delay(10);
  }
  delay(150);
}

void loop() {
  loopBeat = millis();
  loopStage = "ticks";
  M5.update();
  wifiTick(); usageClockTick(); hardwareTick();
  loopStage = "memory";
  memoryTick(); memoryNoticeTick(inMenu || asleep);
  loopStage = "ticks";
  behaviorTick(inMenu);
  speechTick(inMenu || asleep);
  micSettingsTick();
  if (micSourceTick()) voiceFollow.active = false;
  screenSettingsTick();
  menuMicTick();
  assistantTick();
  if (calibrationTick()) return;
  timerTick();
  sensorTick();
  remoteChatTick();
  autonomyTick();

  voiceTick();

  if (M5.Touch.getCount() > 0) handleScreenTouch();
  delay(10);
}
