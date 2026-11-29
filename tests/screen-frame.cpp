#include "../stackchan/voice/StackchanVoice/scv_screen_bmp.h"
#include <cstdio>
#include <vector>

// Feed the real firmware header and two corner pixels to the browser decoder.
int main() {
  std::vector<uint8_t> frame(screen_bmp::fileSize);
  screen_bmp::writeHeader(frame.data());
  frame[screen_bmp::headerSize + 2] = 255;  // red, top left
  frame[frame.size() - 3] = 255;           // blue, bottom right
  return std::fwrite(frame.data(), 1, frame.size(), stdout) == frame.size() ? 0 : 1;
}
