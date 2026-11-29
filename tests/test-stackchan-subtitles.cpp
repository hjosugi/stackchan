#include "../stackchan/voice/StackchanVoice/scv_subtitles.h"

#include "../stackchan/voice/StackchanVoice/scv_reader_text.h"
#include "../stackchan/voice/StackchanVoice/scv_idle.h"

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
  for (int px : {16, 20}) {
    size_t read = 0;
    const auto measure = [px](const char*, size_t bytes) { return bytes == 1 ? px / 2 : px; };
    for (int row = 0; row < 3; ++row) read += subtitleLine(longText.c_str() + read, 312, measure).next;
    assert(read == size_t((312 / px) * 3 * 3));
    assert((static_cast<unsigned char>(longText[read]) & 0xc0) != 0x80);
  }
  size_t offset = 0;
  for (int i = 0; i < 3; ++i) offset += subtitleLine(longText.c_str() + offset, 312, width).next;
  assert(offset == 117 * 3);
  assert(offset + subtitleLine(longText.c_str() + offset, 312, width).bytes == longText.size());

  assert(reader::validUtf8("あいう🐈", false));
  assert(reader::validUtf8("ab\xe3\x81", true));
  assert(!reader::validUtf8("ab\xe3\x81", false));
  assert(!reader::validUtf8("\x82\xb1", false));
  assert(!reader::validUtf8("ab\xe3X", true));
  bool clipped = false;
  assert(reader::httpsSource("https://example.org/a?q=1"));
  for (const char* url : {"http://example.org/", "https:///no-host", "https://u:p@host/a", "https://a/b\r\nFoo"}) {
    assert(!reader::httpsSource(url));
  }
  auto page = reader::extract("<HEAD><title>隠す</title></HEAD><!--x--><p title='a>b'>猫 &amp; 犬</p>"
                              "<SCRIPT>a<b && x </SCRIPT><style>p{}</style><p>&#x1F408;と&#26085;</p>", true, 100, clipped);
  assert(page == "猫 & 犬\n🐈と日" && !clipped);
  assert(reader::extract("日月火", false, 7, clipped) == "日月" && clipped);
  clipped = false;
  assert(reader::extract("aa\r\n bb \n", false, 20, clipped) == "aa\nbb");
  assert(reader::extract("a<b>猫</b> <script>incomplete", true, 80, clipped) == "a猫");
  assert(reader::extract("a\xf0\x80\x80", false, 8, clipped) == "a");
  assert(!clipped);
  assert(idle::due(20, UINT32_MAX - 10, 30));
  assert(!idle::due(20, UINT32_MAX - 10, 60));
  assert(idle::choose(idle::Style::Curious, 23, false, .8f, .7f, 60) == idle::Action::Rest);
  assert(idle::choose(idle::Style::Friendly, 9, true, .5f, .5f, 12) == idle::Action::Nuzzle);
  assert(idle::choose(idle::Style::Curious, 15, false, .9f, .8f, 23) == idle::Action::Wonder);
}
