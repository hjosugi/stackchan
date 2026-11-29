// StackChan (CoreS3) 音声質問 → OpenAI → 画面下の字幕。
#include <ArduinoJson.h>
#include <SD.h>  // M5GFX の FS/SD アダプタを有効にする
#include <Avatar.h>
#include <HTTPClient.h>
#include <M5Unified.h>
#include <M5StackChan.h>
#include <WebServer.h>
#include <Preferences.h>
#include <SPI.h>
#include <string_view>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_system.h>  // esp_random()
#include <mbedtls/sha256.h>

#include "stackchan_voice_secrets.h"

#include <M5CoreS3.h>
#include <base64.h>
#include <img_converters.h>

using namespace m5avatar;

// 単一translation unitを機能ごとのモジュールヘッダへ分割している。
// 各ヘッダは #pragma once の後、自身を無名namespaceで包む（同一TU内の
// 複数の無名namespaceは同じ名前空間を共有するのでグローバルは相互に見える）。
// 依存順（定義は使用より前）に include すること。
#include "scv_globals.h"       // 録音・モデルの定数
#include "scv_display.h"       // 字幕と表情・モーション
#include "scv_usage.h"         // usage/予算(NVS)
#include "scv_cache.h"         // SDキャッシュ + SHA
#include "scv_http.h"          // OpenAI HTTPS
#include "scv_memory.h"        // 自己学習メモリ
#include "scv_personality.h"   // 個性・感性（学習）
#include "scv_assistant.h"
#include "scv_camera.h"
#include "scv_speech.h"
#include "scv_audio.h"         // 録音・STT・LLM・processSamples
#include "scv_wifi.h"
#include "scv_menu.h"          // 設定/自発/メニュー
#include "scv_body.h"
#include "scv_remote.h"
#include "scv_apps.h"


void setup() {
  auto cfg = M5.config();
  cfg.internal_mic = true;
  cfg.internal_spk = true;
  M5.begin(cfg);
  initBody();
  M5.Display.setRotation(1);
  Serial.begin(115200);

  recBuffer = static_cast<int16_t*>(ps_malloc(kMaxSamples * sizeof(int16_t)));
  prefs.begin("dsv", false);
  loadSettings();
  sizeFaceForSubtitles();
  poseReset();
  weatherArea = prefs.getString("weather_area", "");
  loadPersonality();
  randomSeed(esp_random());  // 気まぐれ用の乱数を実機ごとにばらす

  SPI.begin(36, 35, 37, 4);
  sdReady = SD.begin(4, SPI, 25000000);
  loadApiKeyFromCard();
  memTrim();
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false);
  configTime(9 * 3600, 0, "ntp.nict.jp", "pool.ntp.org");
  bool connected = joinWifi(prefs.getString("wifi_ssid", SCV_WIFI_SSID),
                            prefs.getString("wifi_pass", SCV_WIFI_PASSWORD));
  if (!openAiKey.length()) {
    say("長押しでアプリ。AI会話には OpenAI キーを設定してね");
  } else if (!recBuffer) {
    say("ろくおんメモリがたりないよ");
  } else if (connected) {
    say("こんにちは！ タッチして話してね。長押しでアプリ。");
  } else {
    say("長押し → 会話の設定 → Wi-Fi せってい");
  }
}

void loop() {
  M5.update();
  updateHeadTouch();
  tickFocusTimer();
  if (appPage != AppPage::Face) {
    tickAppPage();
    delay(5);
    return;
  }
  if (!inMenu) displayTick();
  proactiveTick();
  bool canTalk = recBuffer && openAiKey.length() && WiFi.status() == WL_CONNECTED;

  // 呼びかけ会話: 待機中は常時listen。声＋『スタックちゃん』で会話開始。
  if (canTalk && handsFree && !inMenu && M5.Touch.getCount() == 0) {
    size_t s = recordUtterance(false);
    if (s >= kSampleRate / 3) processSamples(s, true);
  }

  if (M5.Touch.getCount() > 0) {
    auto detail = M5.Touch.getDetail();

    if (inMenu) {
      // メニュー中: 触った項目を切替。「とじる」で保存して終了。
      menuIndex = menuRowAt(detail.x, detail.y);
      if (menuIndex >= 0) menuApply();
    } else {
      // 画面を短タップ=話しかける / 長押し(700ms)=設定メニュー。
      uint32_t pressStart = millis();
      while (M5.Touch.getCount() > 0 && millis() - pressStart < 700) {
        M5.update();
        delay(10);
      }
      if (M5.Touch.getCount() > 0) {
        openApps();
      } else {
        // 触った側へ顔を向けて話しかける。
        g_listenGazeH = (160.0f - detail.x) / 160.0f * 0.6f;
        if (canTalk) handleInteraction();
        else say("OpenAI キー・Wi-Fi・ろくおんメモリを 確認してね");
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
