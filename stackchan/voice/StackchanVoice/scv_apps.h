#pragma once

namespace {

enum class AppPage { Face, Launcher, Body, Remote, Timer, Photos, Status };
AppPage appPage = AppPage::Face;
bool focusRunning = false, focusBreak = false;
uint32_t focusStarted = 0;
File photoDir;

void panelTitle(const char* title) {
  auto& d = M5.Display;
  d.fillScreen(TFT_BLACK);
  d.setFont(&fonts::lgfxJapanGothic_16);
  d.setTextSize(1);
  d.setTextDatum(TL_DATUM);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  d.drawString(title, 8, 4);
}

void tile(int x, int y, int w, int h, const char* label, uint16_t bg = TFT_NAVY) {
  auto& d = M5.Display;
  d.fillRoundRect(x + 2, y + 2, w - 4, h - 4, 6, bg);
  d.setFont(&fonts::lgfxJapanGothic_16);
  d.setTextDatum(MC_DATUM);
  d.setTextColor(TFT_WHITE, bg);
  d.drawString(label, x + w / 2, y + h / 2);
}

void openApps() {
  stopRemote();
  if (photoDir) photoDir.close();
  appPage = AppPage::Launcher;
  panelTitle("アプリ");
  const char* labels[] = {"会話の設定", "撮って質問", "スマホ・MCP", "首とライト",
                          "集中タイマー", "SD 写真", "時計・センサー", "顔に戻る"};
  for (int i = 0; i < 8; ++i) tile((i % 2) * 160, 28 + (i / 2) * 52, 160, 52, labels[i]);
}

void returnToFace(const String& message) {
  appPage = AppPage::Face;
  M5.Display.fillScreen(TFT_BLACK);
  resetProactiveTimer();
  poseReset();
  say(message);
}

void drawBody() {
  panelTitle(hasBody ? "ボディ操作" : "CoreS3 単体（ボディ未検出）");
  const char* labels[] = {"左", "正面", "右", "青緑", "消灯", "笑顔"};
  for (int i = 0; i < 6; ++i) tile((i % 3) * 106, 42 + (i / 3) * 68, 106, 68, labels[i]);
  tile(0, 198, 320, 42, "アプリに戻る", TFT_DARKGREEN);
}

void drawPairing() {
  panelTitle("スマホ・MCP");
  String url = "http://" + WiFi.localIP().toString() + "/";
  auto& d = M5.Display;
  d.qrcode((url + "#" + accessKey).c_str(), 5, 31, 148, 5, true);
  d.setFont(&fonts::lgfxJapanGothic_16);
  d.setTextDatum(TL_DATUM);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  d.drawString("同じWi-Fiで読む", 157, 45);
  d.drawString(WiFi.localIP().toString(), 157, 70);
  d.drawString("接続キー", 157, 96);
  d.drawString(accessKey.substring(0, 16), 157, 116);
  d.drawString(accessKey.substring(16), 157, 136);
  tile(0, 194, 106, 46, "終了");
  tile(106, 194, 106, 46, "キー更新");
  tile(212, 194, 108, 46, "顔を表示");
}

uint32_t timerSeconds() { return (focusBreak ? 5u : 25u) * 60; }

void tickFocusTimer() {
  if (!focusRunning || millis() - focusStarted < timerSeconds() * 1000) return;
  focusRunning = false;
  focusBreak = !focusBreak;
  M5.Mic.end();
  if (M5.Speaker.begin()) {
    M5.Speaker.setVolume(85);
    M5.Speaker.tone(660, 180);
    delay(190);
    M5.Speaker.end();
  }
  if (appPage == AppPage::Face && !inMenu) say(focusBreak ? "休憩しよう" : "休憩おしまい");
}

void drawTimer() {
  panelTitle(focusBreak ? "休憩" : "集中タイマー");
  uint32_t elapsed = focusRunning ? (millis() - focusStarted) / 1000 : 0;
  uint32_t left = timerSeconds() - std::min(elapsed, timerSeconds());
  char time[12];
  snprintf(time, sizeof(time), "%02u:%02u", unsigned(left / 60), unsigned(left % 60));
  auto& d = M5.Display;
  d.setTextSize(3);
  d.drawString(time, 75, 80);
  d.setTextSize(1);
  tile(0, 192, 160, 48, "戻る");
  tile(160, 192, 160, 48, focusRunning ? "リセット" : "スタート");
}

void drawDeviceInfo() {
  panelTitle("時計・センサー");
  auto& d = M5.Display;
  struct tm now;
  char localTime[32] = "時刻を同期待ち";
  if (getLocalTime(&now, 0)) strftime(localTime, sizeof(localTime), "%Y-%m-%d %H:%M:%S", &now);
  JsonDocument state;
  deviceStatus(state);
  d.drawString(localTime, 10, 38);
  d.drawString(String("電池 ") + state["battery_percent"].as<int>() + "%  " +
               (sdReady ? "SD 接続" : "SD なし"), 10, 67);
  d.drawString(String("ボディ ") + (hasBody ? "接続" : "未検出") + "  頭タッチ " + headTouches, 10, 97);
  if (state["accel_g"].is<JsonArray>()) {
    char acceleration[62];
    snprintf(acceleration, sizeof(acceleration), "IMU   %.2f   %.2f   %.2f g",
             state["accel_g"][0].as<float>(), state["accel_g"][1].as<float>(), state["accel_g"][2].as<float>());
    d.drawString(acceleration, 10, 127);
  }
  if (envEnabled && envValid) {
    char climate[48];
    snprintf(climate, sizeof(climate), "ENV IV    %.1f °C    %.0f %%", temperatureC, humidityPercent);
    d.drawString(climate, 10, 157);
  } else d.drawString(envEnabled ? "ENV IV を接続してください" : WiFi.localIP().toString(), 10, 157);
  tile(0, 198, 160, 42, "戻る", TFT_DARKGREEN);
  tile(160, 198, 160, 42, envEnabled ? "ENV IV を終了" : "ENV IV を読む");
}

void showNextPhoto() {
  panelTitle("SD 写真");
  bool drawn = false;
  if (photoDir && photoDir.isDirectory()) {
    // 次の JPEG を探す。末尾に着いたときだけ先頭から一度探し直す。
    for (int pass = 0; pass < 2 && !drawn; ++pass) {
      File file;
      while ((file = photoDir.openNextFile())) {
        String name = file.name();
        name.toLowerCase();
        if (!file.isDirectory() && (name.endsWith(".jpg") || name.endsWith(".jpeg"))) {
          drawn = M5.Display.drawJpgFile(SD, file.path(), 0, 26, 320, 164);
          if (drawn) break;
        }
      }
      if (!drawn) photoDir.rewindDirectory();
    }
  }
  if (!drawn) M5.Display.drawString("SD の /photos に JPEG を入れてね", 10, 75);
  tile(0, 192, 160, 48, "戻る");
  tile(160, 192, 160, 48, "次の写真");
}

void tickAppPage() {
  static uint32_t lastRefresh = 0;
  if (appPage == AppPage::Remote) {
    if (WiFi.status() != WL_CONNECTED) {
      stopRemote();
      returnToFace("Wi-Fi が切れたのでリモコンを終了しました");
      return;
    }
    bool wasPairing = pairingVisible;
    personalServer.handleClient();
    if (!pairingVisible) {
      if (wasPairing) { M5.Display.fillScreen(TFT_BLACK); drawSubtitlePage(0); }
      displayTick();
    }
  }
  if (millis() - lastRefresh >= 1000) {
    if (appPage == AppPage::Timer) drawTimer();
    if (appPage == AppPage::Status) drawDeviceInfo();
    lastRefresh = millis();
  }
  auto t = M5.Touch.getDetail();
  if (!t.wasClicked()) return;
  if (appPage == AppPage::Remote) {
    if (!pairingVisible) { pairingVisible = true; drawPairing(); }
    else if (t.y >= 194) {
      if (t.x < 106) openApps();
      else if (t.x < 212) { if (makeAccessKey()) drawPairing(); }
      else { pairingVisible = false; M5.Display.fillScreen(TFT_BLACK); say("タッチで接続画面"); }
    }
    return;
  }
  if (appPage == AppPage::Launcher) {
    if (t.y < 28 || t.y >= 236) return;
    int item = 2 * ((t.y - 28) / 52) + (t.x >= 160);
    switch (item) {
      case 0: appPage = AppPage::Face; inMenu = true; secondMenuPage = false; drawMenuPanel(); break;
      case 1:
        returnToFace("");
        if (recBuffer && openAiKey.length() && WiFi.status() == WL_CONNECTED) handleInteraction(true);
        else say("撮影して質問するには Wi-Fi と OpenAI キーが必要です");
        break;
      case 2:
        if (startRemote()) { appPage = AppPage::Remote; drawPairing(); }
        else returnToFace("Wi-Fi に接続してからリモコンを開いてね");
        break;
      case 3: appPage = AppPage::Body; drawBody(); break;
      case 4: appPage = AppPage::Timer; drawTimer(); break;
      case 5: appPage = AppPage::Photos; if (sdReady) photoDir = SD.open("/photos"); showNextPhoto(); break;
      case 6: appPage = AppPage::Status; drawDeviceInfo(); break;
      case 7: returnToFace(""); break;
    }
  } else if (appPage == AppPage::Body && t.y >= 42 && t.y < 178) {
    int col = std::min(2, int(t.x / 106));
    if (t.y < 110) moveHead((col - 1) * 30, 40);
    else if (col < 2) setRing(col == 0 ? 0x007850 : 0);
    else { returnToFace(""); moodHappy(); }
  } else if (t.y >= 192) {
    if (appPage == AppPage::Status && t.x >= 160) {
      envEnabled = !envEnabled && M5.Ex_I2C.begin();
      envValid = false;
      lastEnvRead = millis() - 5000;
      drawDeviceInfo();
    } else if (appPage == AppPage::Timer && t.x >= 160) {
      focusRunning = !focusRunning;
      focusStarted = millis();
      drawTimer();
    } else if (appPage == AppPage::Photos && t.x >= 160) showNextPhoto();
    else openApps();
  }
}

}  // namespace
