#pragma once
#include "scv_subtitles.h"

namespace {

constexpr int kSubtitleRows = 3;
uint8_t subtitlePx = 16;
uint8_t readingFamily = 0;
bool speechBubble = false;
const char* const fontNames[] = {"ゴシック", "明朝", "可変幅ゴシック"};
constexpr size_t kFontFamilies = sizeof(fontNames) / sizeof(fontNames[0]);
const lgfx::IFont* const readingFonts[kFontFamilies][3] = {
    {&fonts::lgfxJapanGothic_8, &fonts::lgfxJapanGothic_16, &fonts::lgfxJapanGothic_20},
    {&fonts::lgfxJapanMincho_8, &fonts::lgfxJapanMincho_16, &fonts::lgfxJapanMincho_20},
    {&fonts::lgfxJapanGothicP_8, &fonts::lgfxJapanGothicP_16, &fonts::lgfxJapanGothicP_20},
};

int readingLineHeight() { return subtitlePx + 3; }
int subtitleHeight() { return readingLineHeight() * kSubtitleRows + (speechBubble ? 16 : 2); }

void selectReadingFont() {
  auto& d = M5.Display;
  d.setFont(readingFonts[readingFamily][subtitlePx == 8 ? 0 : subtitlePx == 20 ? 2 : 1]);
  d.setTextSize(1);
  d.setTextDatum(TL_DATUM);
}

int glyphWidth(const char* ptr, size_t n) {
  char glyph[5] = {};
  memcpy(glyph, ptr, std::min(n, sizeof(glyph) - 1));
  return M5.Display.textWidth(glyph);
}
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

// このページの行を測ってから配置する。本文と字幕で同じ字幅を使う。
struct TextRow { size_t start, bytes; };
size_t layoutRows(const char* text, size_t start, int width, TextRow* rows, int limit, int& count) {
  size_t pos = start;
  count = 0;
  while (count < limit && text[pos]) {
    const auto line = subtitleLine(text + pos, width, glyphWidth);
    rows[count++] = {pos, line.bytes};
    pos += line.next;
  }
  return pos;
}

void paintRows(const char* text, const TextRow* rows, int count, int x, int y) {
  for (int i = 0; i < count; ++i, y += readingLineHeight()) {
    M5.Display.drawString(String(text + rows[i].start, rows[i].bytes), x, y);
  }
}

size_t paintCaption(const String& message, size_t start, uint16_t color) {
  auto& d = M5.Display;
  const int height = subtitleHeight(), top = d.height() - height;
  const int inset = speechBubble ? 16 : 4;
  selectReadingFont();
  TextRow rows[kSubtitleRows];
  int count;
  size_t next = layoutRows(message.c_str(), start, d.width() - 2 * inset, rows, kSubtitleRows, count);
  d.fillRect(0, top, d.width(), height, TFT_BLACK);
  if (count) {
    int bottom = d.height() - (speechBubble ? 7 : 2), y = bottom - count * readingLineHeight();
    if (speechBubble) {
      d.drawRoundRect(5, y - 3, d.width() - 10, bottom - y + 8, 7, TFT_WHITE);
      d.drawLine(30, y - 3, 34, y - 9, TFT_WHITE);
      d.drawLine(34, y - 9, 42, y - 3, TFT_WHITE);
      d.drawFastHLine(31, y - 3, 11, TFT_BLACK);
    }
    d.setTextColor(color, TFT_BLACK);
    paintRows(message.c_str(), rows, count, inset, y);
  }
  return next;
}

void drawSubtitlePage(size_t start) {
  nextPage = paintCaption(subtitle, start, subtitleColor);
  if (start == 0) subtitlePaged = nextPage < subtitle.length();
  pageStarted = millis();
}

AppPage typographyParent = AppPage::Settings;

void openTypography(AppPage parent) {
  typographyParent = parent;
  appPage = AppPage::Typography;
  panelTitle("文字と吹き出し");
  tile(0, 24, 320, 33, (String("書体　") + fontNames[readingFamily]).c_str());
  tile(0, 57, 320, 33, (String("大きさ　") + subtitlePx + " px").c_str());
  tile(0, 90, 320, 33, speechBubble ? "表示　吹き出し" : "表示　字幕帯");
  tile(0, 125, 320, 30, "戻る", TFT_DARKGREEN);
  paintCaption("明日の横浜は晴れ。気温は 23°C です。", 0, TFT_WHITE);
}

void changeTypography(int y) {
  if (y < 24 || y >= 123) return;
  if (y < 57) {
    readingFamily = (readingFamily + 1) % kFontFamilies;
    prefs.putUChar("txt_family", readingFamily);
  } else if (y < 90) {
    subtitlePx = subtitlePx == 16 ? 20 : subtitlePx == 20 ? 8 : 16;
    prefs.putUChar("subtitle_px", subtitlePx);
  } else {
    speechBubble = !speechBubble;
    prefs.putBool("txt_bubble", speechBubble);
  }
  sizeFaceForSubtitles();
  openTypography(typographyParent);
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
