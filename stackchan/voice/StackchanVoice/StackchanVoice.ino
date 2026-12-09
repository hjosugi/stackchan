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
#include "scv_audio.h"         // 録音・STT・LLM・processSamples
#include "scv_plugin.h"        // 本体で選んだ構成をPCへ渡す
#include "scv_menu.h"          // 設定/自発/メニュー
#include "scv_remote.h"        // Wi-Fi / BLE遠隔操作（音声処理とは別タスク）
#include "scv_video.h"         // 本体の顔とカメラを認証付きHTTPで配信
#include "scv_cloudface.h"     // PCなしの顔照合（RapidAPI、任意）


bool wifiStarted = false;
void wifiTick() {
  static bool wasConnected = false;
  static uint32_t lastAttempt = 0;
  if (!wifiStarted) return;
  if (WiFi.status() != WL_CONNECTED) {
    wasConnected = false;
    if (millis() - lastAttempt >= 30000) {
      lastAttempt = millis();
      WiFi.reconnect();
    }
    return;
  }
  if (wasConnected) return;
  wasConnected = true;
  // Core 3.3.8 can clear DNS callbacks outside the lwIP lock during HTTPS lookup
  // (arduino-esp32 #13055). Give SNTP a resolved address so it has no pending DNS.
  static String ntpAddress;
  IPAddress ntp;
  if (WiFi.hostByName("ntp.nict.jp", ntp) || WiFi.hostByName("pool.ntp.org", ntp)) {
    ntpAddress = ntp.toString();
    configTime(9 * 3600, 0, ntpAddress.c_str());  // JST。月次リセット判定用
  }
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
  loadSettings();
  loadConversation();
  sdReady = SD.begin();
  hardwareBegin(); hardwareTick(true);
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
  const uint16_t voice = behaviorSnapshot().voiceMode;
  // 呼び名だけで呼べる（文字起こしで探す）。本体の中では「ハイ、スタックチャン」も聞き取る。
  const String call = String("「") + robotName() + "」と よんでね。";
  const String howToTalk = voice == 3 ? "タッチか" + call
                         : voice == 2 ? call
                         : voice == 1 ? String("タッチして はなしてね。")
                                      : String();
  say(voice ? String("こんにちは（") + (backendLocal ? "local" : "cloud") + "）。" + howToTalk + "ながおしで せってい。"
            : String("こんにちは。ながおしで せっていを ひらくよ。"));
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
  screenSettingsTick();
  menuMicTick();
  assistantTick();
  remoteChatTick();
  autonomyTick();

  // 呼びかけ: 本体の WakeNet が「ハイ、スタックチャン」を聞き取る。同じ音の流れで話し声も切り出し、
  // 話し終わったら文字起こしして先頭の呼び名（「スタックチャン」だけでもよい）を探す。呼ばれてから30秒は呼びかけなしで話せる。
  // モデルを読めないときは、0.5 までと同じく1回ずつ録音して文字起こしの先頭で呼び名を探す。
  if (scv_features::has(scv_features::LiveVoice) && scv_behavior::callListens(behaviorSnapshot().voiceMode) &&
      !inMenu && M5.Touch.getCount() == 0) {
    const bool session = wakeConversationUntil && static_cast<int32_t>(wakeConversationUntil - millis()) > 0;
    if (!session && wakeWordReady()) {
      const WakeEvent event = wakeWordListen();
      if (event == WakeEvent::Call) {
        loopStage = "answer";
        answerCall();
      } else if (event == WakeEvent::Speech) {
        loopStage = "transcribe";
        processSamples(wakeSpeech.captured, true, wakeSpeech.speaker);
      }
    } else {
      loopStage = "transcribe";
      String speaker;
      size_t s = recordUtterance(false, speaker);
      if (s >= kSampleRate / 3) processSamples(s, true, speaker);
    }
  }

  if (M5.Touch.getCount() > 0) {
    loopStage = "touch";
    const bool wasAsleep=asleep;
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
        // 触った側へ顔を向けて話しかける。
        g_listenGazeH = (160.0f - detail.x) / 160.0f * 0.6f;
        if (wasAsleep) poseReset();
        // 眠っていても、タップで話す設定なら起きてそのまま聞く（起こすだけのタップで話し声を捨てない）。
        if (scv_features::has(scv_features::Microphone) && scv_behavior::tapListens(behaviorSnapshot().voiceMode))
          handleInteraction();
        else if (wasAsleep) say("");
        else if (scv_behavior::callListens(behaviorSnapshot().voiceMode)) say(String("「") + robotName() + "」と よんでね。");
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
  delay(10);
}
