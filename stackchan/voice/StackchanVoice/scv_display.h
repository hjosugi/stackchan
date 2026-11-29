#pragma once
#include "scv_subtitles.h"

namespace {

constexpr int kSubtitleRows = 3;
uint8_t subtitlePx = 16;
int subtitleHeight() { return (subtitlePx + 3) * kSubtitleRows + 2; }
constexpr uint32_t kPageMs = 6000;
String subtitle;
bool subtitlePaged = false;
size_t nextPage = 0;
uint32_t pageStarted = 0;
uint16_t subtitleColor = TFT_WHITE;

// 顔と字幕を同じループで描く。メニュー中や顔の回転・拡大時も字幕帯の位置は固定。
Face face;
void sizeFaceForSubtitles() {
  int height = (M5.Display.height() - subtitleHeight() - 8) & ~7;
  face.getBoundingRect()->setSize(M5.Display.width(), height);
}
ColorPalette facePalette;
Expression expression = Expression::Neutral;
float tilt = 0, gazeV = 0, gazeH = 0, faceScale = 1;
float g_listenGazeH = 0;
float mouthOpen = 0;
int nodOffset = 0;

void drawFace() {
  uint32_t now = millis();
  float blink = (now % 3250 < 150) ? 0.0f : 1.0f;
  Gaze gaze(gazeV, gazeH);
  DrawContext frame(expression, sinf(now / 560.0f), &facePalette, gaze, blink, gaze, blink,
                    mouthOpen, "", tilt, faceScale, 1, BatteryIconStatus::invisible, 0, nullptr);
  face.getBoundingRect()->setPosition(nodOffset, 0);
  face.draw(&frame);
}

void drawSubtitlePage(size_t start) {
  auto& d = M5.Display;
  d.setFont(subtitlePx == 8 ? &fonts::lgfxJapanGothic_8 : subtitlePx == 20 ? &fonts::lgfxJapanGothic_20 : &fonts::lgfxJapanGothic_16);
  d.setTextSize(1);
  d.setTextDatum(TL_DATUM);
  d.setTextColor(subtitleColor, TFT_BLACK);
  int top = d.height() - subtitleHeight();
  d.fillRect(0, top, d.width(), subtitleHeight(), TFT_BLACK);
  String rows[kSubtitleRows];
  size_t pos = start;
  int count = 0;
  while (count < kSubtitleRows && pos < subtitle.length()) {
    auto line = subtitleLine(subtitle.c_str() + pos, d.width() - 8, [&](const char* ptr, size_t n) {
      char glyph[5] = {};
      memcpy(glyph, ptr, std::min(n, sizeof(glyph) - 1));
      return d.textWidth(glyph);
    });
    rows[count++] = subtitle.substring(pos, pos + line.bytes);
    pos += line.next;
  }
  int lineHeight = subtitlePx + 3;
  int y = d.height() - 2 - count * lineHeight;
  for (int i = 0; i < count; ++i, y += lineHeight) d.drawString(rows[i], 4, y);
  if (start == 0) subtitlePaged = pos < subtitle.length();
  nextPage = pos;
  pageStarted = millis();
}

void showStatus(const String& text, uint16_t color = TFT_WHITE) {
  subtitle = text;
  subtitle.replace("\r", "");
  subtitleColor = color;
  drawSubtitlePage(0);
}

void say(const String& text) { showStatus(text); }

void displayTick() {
  static uint32_t lastFrame = 0;
  if (millis() - lastFrame < 75) return;
  lastFrame = millis();
  drawFace();
  if (subtitlePaged && millis() - pageStarted >= kPageMs) {
    drawSubtitlePage(nextPage < subtitle.length() ? nextPage : 0);
  }
}

void emote(Expression exp, float degrees, float vertical, float horizontal, float scale = 1.0f) {
  expression = exp;
  tilt = degrees;
  gazeV = vertical;
  gazeH = horizontal;
  faceScale = scale;
  drawFace();
}

void poseReset() { emote(Expression::Neutral, 0, 0, 0); }
void moodListening() { emote(Expression::Neutral, 0, -0.2f, g_listenGazeH, 1.03f); }
void moodThinking() { emote(Expression::Doubt, 9, -0.4f, 0.5f); }
void moodHappy() { emote(Expression::Happy, -4, -0.15f, 0.0f, 1.05f); }
void moodSad() { emote(Expression::Sad, 6, 0.5f, -0.2f, 0.97f); }

void nod(int times = 2) {
  for (int t = 0; t < times; ++t) {
    nodOffset = 4;
    drawFace();
    delay(110);
    nodOffset = 0;
    drawFace();
    delay(110);
  }
}

}  // namespace
