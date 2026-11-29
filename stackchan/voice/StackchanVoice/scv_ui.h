#pragma once

namespace {

enum class AppPage { Face, Launcher, Settings, Typography, Sources, Reader, Body, Remote, Timer, Photos, Status };
AppPage appPage = AppPage::Face;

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

}  // namespace
