#include "../stackchan/voice/StackchanVoice/scv_subtitles.h"

#include <cassert>
#include <string>

int main() {
  auto width = [](const char*, size_t n) { return n == 1 ? 4 : 8; };
  auto exact = subtitleLine("猫ab\n犬", 16, width);
  assert(exact.bytes == 5 && exact.next == 6);
  auto narrow = subtitleLine("猫🐈a", 8, width);
  assert(narrow.bytes == 3 && narrow.next == 3);
  assert(subtitleLine("🐈a", 3, width).next == 4);
  auto blank = subtitleLine("\n続き", 16, width);
  assert(blank.bytes == 0 && blank.next == 1);
  std::string longText;
  for (int i = 0; i < 150; ++i) longText += "あ";
  size_t offset = 0;
  for (int i = 0; i < 3; ++i) offset += subtitleLine(longText.c_str() + offset, 312, width).next;
  assert(offset == 117 * 3);
  assert(offset + subtitleLine(longText.c_str() + offset, 312, width).bytes == longText.size());
}
