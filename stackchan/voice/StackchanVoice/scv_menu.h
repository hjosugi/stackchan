#pragma once
#include "scv_idle.h"

namespace {

// ---- 会話モード / 自発モード / メニュー -------------------------------------

idle::Style idleStyle = idle::Style::Off;
const char* const idleStyleNames[] = {"オフ", "のんびり", "探検好き", "甘えんぼ"};
bool handsFree = false;
uint32_t proactiveIntervalMs = 5UL * 60 * 1000;
uint32_t lastProactiveMs = 0;

void loadSettings() {
  talkMode = static_cast<TalkMode>(prefs.getUChar("talk_mode", 0) % 4);
  uint8_t oldStyle = prefs.getBool("pro_on", false) ? 2 : 0;
  idleStyle = static_cast<idle::Style>(prefs.getUChar("idle_style", oldStyle) % 4);
  subtitlePx = prefs.getUChar("subtitle_px", 16);
  if (subtitlePx != 8 && subtitlePx != 20) subtitlePx = 16;
  readingFamily = prefs.getUChar("txt_family", 0) % kFontFamilies;
  speechBubble = prefs.getBool("txt_bubble", false);
  spokenReplies = prefs.getBool("speak_reply", false);
  handsFree = prefs.getBool("hf_on", false);
  uint32_t minutes = prefs.getUInt("pro_min", 5);
  minutes = std::clamp<uint32_t>(minutes, 1, 60);
  proactiveIntervalMs = minutes * 60UL * 1000;
  lastProactiveMs = millis();
}

void resetProactiveTimer() { lastProactiveMs = millis(); }

void returnToFace(const String& message) {
  appPage = AppPage::Face;
  M5.Display.fillScreen(TFT_BLACK);
  resetProactiveTimer();
  poseReset();
  say(message);
}

// 設定はパネルで表示する。描画中は顔タスクを止めておく。
// 項目をタッチすると切り替わり、「とじる」で保存して終了する。
constexpr int kMenuCount = 10;
constexpr int kMenuRowsY0 = 27;
constexpr int kMenuRowH = 34;
bool secondMenuPage = false;

int menuRowAt(int x, int y) {
  if (y >= 201) return x < 160 ? 10 : 11;
  if (y < kMenuRowsY0 || y >= kMenuRowsY0 + 5 * kMenuRowH) return -1;
  return (secondMenuPage ? 5 : 0) + (y - kMenuRowsY0) / kMenuRowH;
}

void drawMenuPanel() {
  auto& d = M5.Display;
  uint32_t minutes = proactiveIntervalMs / 60000;
  String rows[kMenuCount];
  rows[0] = "今月の使用量";
  rows[1] = String("かいわ: ") + (handsFree ? "よびかけ" : "タッチ");
  rows[2] = String("自発行動　") + idleStyleNames[static_cast<uint8_t>(idleStyle)];
  rows[3] = String("かんかく: ") + minutes + "ふん";
  rows[4] = "Wi-Fi せってい";
  rows[5] = String("用途: ") + modeNames[static_cast<uint8_t>(talkMode)];
  rows[6] = "見て答える（撮影＋GPTへ送信）";
  rows[7] = "検索の出典";
  rows[8] = "文字と吹き出し";
  rows[9] = String("回答の読み上げ　") + (spokenReplies ? "オン" : "オフ");

  d.startWrite();
  d.fillScreen(TFT_BLACK);
  d.fillRect(0, 0, d.width(), 24, TFT_DARKGREY);
  d.setFont(&fonts::lgfxJapanGothic_16);
  d.setTextDatum(ML_DATUM);
  d.setTextColor(TFT_WHITE, TFT_DARKGREY);
  d.drawString(secondMenuPage ? "会話の設定　2 / 2" : "会話の設定　1 / 2", 10, 12);

  for (int i = 0; i < 5; ++i) {
    int y = kMenuRowsY0 + i * kMenuRowH;
    d.fillRoundRect(5, y, d.width() - 10, kMenuRowH - 3, 5, TFT_NAVY);
    d.setTextColor(TFT_WHITE, TFT_NAVY);
    d.drawString(rows[(secondMenuPage ? 5 : 0) + i], 14, y + 15);
  }
  for (int i = 0; i < 2; ++i) {
    d.fillRoundRect(5 + i * 157, 201, 152, 37, 5, TFT_DARKGREEN);
    d.setTextColor(TFT_WHITE, TFT_DARKGREEN);
    d.drawString(i ? "とじる" : secondMenuPage ? "前のページ" : "次のページ", 18 + i * 157, 219);
  }
  d.endWrite();
}

// 選択中の項目を決定（トグル/変更/閉じる）。
void menuApply(int row) {
  uint32_t minutes = proactiveIntervalMs / 60000;
  switch (row) {
    case 0:
      appPage = AppPage::Face;
      M5.Display.fillScreen(TFT_BLACK);
      poseReset();
      showUsage();
      return;
    case 1:
      handsFree = !handsFree;
      prefs.putBool("hf_on", handsFree);
      break;
    case 2:
      idleStyle = static_cast<idle::Style>((static_cast<uint8_t>(idleStyle) + 1) % 4);
      prefs.putUChar("idle_style", static_cast<uint8_t>(idleStyle));
      resetProactiveTimer();
      break;
    case 3:
      minutes = minutes >= 60 ? 1 : minutes + 1;
      proactiveIntervalMs = minutes * 60UL * 1000;
      prefs.putUInt("pro_min", minutes);
      break;
    case 4:
      appPage = AppPage::Face;
      setupWifiOnDevice();
      M5.Display.fillRect(0, 0, M5.Display.width(), M5.Display.height() - subtitleHeight(), TFT_BLACK);
      poseReset();
      return;
    case 5:
      talkMode = static_cast<TalkMode>((static_cast<uint8_t>(talkMode) + 1) % 4);
      prefs.putUChar("talk_mode", static_cast<uint8_t>(talkMode));
      lastReply = "";
      sourceCount = 0;
      break;
    case 6:
    case 7:
      appPage = AppPage::Face;
      M5.Display.fillScreen(TFT_BLACK);
      poseReset();
      if (row == 7) openSources();
      else if (!recBuffer || !openAiKey.length() || WiFi.status() != WL_CONNECTED)
        say("Wi-Fi と OpenAI の設定を確認してね");
      else handleInteraction(true);
      return;
    case 8:
      openTypography(AppPage::Settings);
      return;
    case 9:
      spokenReplies = !spokenReplies;
      prefs.putBool("speak_reply", spokenReplies);
      break;
    case 10:
      secondMenuPage = !secondMenuPage;
      break;
    default:
      returnToFace(handsFree ? "せってい ほぞんした。『スタックちゃん』とよんでね" : "せってい ほぞんした");
      return;
  }
  drawMenuPanel();
}

// タイマーとタッチだけで動く。録音、撮影、クラウドへの要求は発生しない。
void proactiveTick() {
  static unsigned seenTouches = 0;
  bool petted = seenTouches != headTouches && millis() - lastHeadTouchAt < 1500;
  seenTouches = headTouches;
  if (idleStyle == idle::Style::Off || M5.Touch.getCount() || recentConversation()) return;
  const uint32_t interval = petted ? 3500 : proactiveIntervalMs;
  if (!idle::due(millis(), lastProactiveMs, interval)) return;
  resetProactiveTimer();
  struct tm local;
  int hour = getLocalTime(&local, 0) ? local.tm_hour : -1;
  auto action = idle::choose(idleStyle, hour, petted, persCuriosity, persEnergy, random(100));
  switch (action) {
    case idle::Action::Nuzzle:
      moodHappy(); nod(1); say("なでてくれたの？ もう少しここにいるね。"); break;
    case idle::Action::Hello:
      moodHappy(); say("おはよう。今日はなにから始めようか。"); break;
    case idle::Action::Rest:
      emote(Expression::Sleepy, -4, 0.4f, 0.0f); say(hour >= 22 || (hour >= 0 && hour < 6) ? "夜だね。ここで一緒にひと休み。" : "机のすみで、ひとやすみ。"); break;
    case idle::Action::Smile:
      moodHappy(); nod(1); say(persMood > 0.3f ? "なんだか鼻歌を歌いたい気分。" : "いっしょにいると落ち着くね。"); break;
    case idle::Action::Wonder:
      moodThinking(); say("ふしぎなことを一つ、考え中。"); break;
    default: {
      int direction = action == idle::Action::LookLeft ? -1 : 1;
      emote(Expression::Neutral, direction * 4, -0.2f, direction * 0.5f);
      if (hasBody) {
        int yaw = M5StackChan.Motion.getCurrentYawAngle() / 10;
        int pitch = M5StackChan.Motion.getCurrentPitchAngle() / 10;
        if (yaw >= -75 && yaw <= 75 && pitch >= 5 && pitch <= 85) moveHead(yaw + direction * 6, pitch);
      }
      say(direction < 0 ? "ちょっと左を向いてみたよ。" : "右を向くと、どんな景色かな。");
      break;
    }
  }
}

}  // namespace
