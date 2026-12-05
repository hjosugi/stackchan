#pragma once
#include <cstdint>
namespace scv_screen {
struct Settings { uint16_t fontSize = 12, width = 160, speed = 38; };
inline bool valid(int fontSize, int width, int speed) {
  return (fontSize == 12 || fontSize == 16 || fontSize == 20 || fontSize == 24) &&
         (width == 160 || width == 220 || width == 280) && (speed == 20 || speed == 38 || speed == 60);
}
}
