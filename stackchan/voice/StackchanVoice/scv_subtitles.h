#pragma once
#include <cstddef>

// 1行分の UTF-8 バイト数と、次の行の開始位置を返す。改行は描画しない。
struct SubtitleLine {
  size_t bytes;
  size_t next;
};

template <typename Measure>
SubtitleLine subtitleLine(const char* text, int width, Measure measure) {
  size_t pos = 0;
  int used = 0;
  while (text[pos] && text[pos] != '\n') {
    size_t end = pos + 1;
    while ((static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) ++end;
    int glyph = measure(text + pos, end - pos);
    if (pos && used + glyph > width) break;
    used += glyph;
    pos = end;
  }
  return {pos, pos + (text[pos] == '\n')};
}
