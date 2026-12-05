// Copyright (c) Shinya Ishikawa. All rights reserved.
// Licensed under the MIT license. See LICENSE file in the project root for full
// license information.
//
// StackChan用の自前パッチ。文字サイズ・幅・速度を本体の設定から読み、
// 長い文を横スクロールさせる。描画タスク以外からLCDのフォントを変更しない。
// build.sh がビルド前にライブラリへ上書きする。

#ifndef BALLOON_H_
#define BALLOON_H_
#define LGFX_USE_V1
#include <M5Unified.h>
#include "DrawContext.h"
#include "Drawable.h"

#ifndef ARDUINO
#include <string>
typedef std::string String;
#endif  // ARDUINO

extern "C" void scv_balloon_style(uint16_t*, uint16_t*, uint16_t*) __attribute__((weak));

namespace m5avatar {
class Balloon final : public Drawable {
 public:
  // constructor
  Balloon() = default;
  ~Balloon() = default;
  Balloon(const Balloon &other) = default;
  Balloon &operator=(const Balloon &other) = default;
  void draw(M5Canvas *spi, BoundingRect rect,
            DrawContext *drawContext) override {
    String text = drawContext->getspeechText();
    uint16_t fontSize = 12, maxWidth = 160, scrollSpeed = 38;
    if (scv_balloon_style) scv_balloon_style(&fontSize, &maxWidth, &scrollSpeed);
    const lgfx::IFont *font = fontSize == 24 ? &fonts::lgfxJapanGothic_24 :
                             fontSize == 20 ? &fonts::lgfxJapanGothic_20 :
                             fontSize == 16 ? &fonts::lgfxJapanGothic_16 : &fonts::lgfxJapanGothic_12;
    if (text.length() == 0) {
      return;
    }
    ColorPalette *cp = drawContext->getColorPalette();
    uint16_t primaryColor = cp->get(COLOR_BALLOON_FOREGROUND);
    uint16_t backgroundColor = cp->get(COLOR_BALLOON_BACKGROUND);
    spi->setTextSize(1);
    spi->setFont(font);
    spi->setTextColor(primaryColor, backgroundColor);
    int textWidth = spi->textWidth(text.c_str());

    // 吹き出しの大きさ。幅は上限つき（長文でも固定窓にしてスクロールさせる）。
    int drawW = min<int>(maxWidth, max<int>(64, textWidth + 28));
    int rx = drawW / 2;
    int ry = (spi->fontHeight() + 14) / 2;
    const int cx = 160;
    const int cy = 240 - ry - (rx * 18 + 99) / 100 - 8;

    // 枠→背景の順で塗り、小さなしっぽを口元へ向ける。
    spi->fillEllipse(cx, cy, rx + 2, ry + 2, primaryColor);
    spi->fillTriangle(cx - rx - 12, cy - ry - 14, cx - rx + 6, cy - 4,
                      cx - rx + 20, cy - 2, primaryColor);
    spi->fillEllipse(cx, cy, rx, ry, backgroundColor);
    spi->fillTriangle(cx - rx - 8, cy - ry - 10, cx - rx + 8, cy - 6,
                      cx - rx + 18, cy - 4, backgroundColor);

    // 文字を出せる内側の窓。
    int innerW = rx * 2 - 24;
    int clipX = cx - rx + 12;
    int clipY = cy - ry + 1;
    int clipH = ry * 2 - 2;
    spi->setClipRect(clipX, clipY, innerW, clipH);
    if (textWidth <= innerW) {
      // 収まる: 中央固定。
      spi->setTextDatum(MC_DATUM);
      spi->drawString(text.c_str(), cx, cy, font);
    } else {
      // はみ出す: 電光掲示板のように右→左へ流す。
      int period = textWidth + innerW;  // 流れ切ってから再登場するまで
      int off = static_cast<int>((static_cast<uint64_t>(millis()) * scrollSpeed / 1000) % period);
      int x = clipX + innerW - off;  // 右端から入ってくる
      spi->setTextDatum(ML_DATUM);
      spi->drawString(text.c_str(), x, cy, font);
    }
    spi->clearClipRect();
  }
};

}  // namespace m5avatar

#endif  // BALLOON_H_
