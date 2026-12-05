#pragma once
namespace {
const char* const kMemPath = "/dsv_mem.txt";
constexpr size_t kMemMaxLines = 80;
void memAppendSd(const String& line) {
  if (!sdReady) return;
  File f = SD.open(kMemPath, FILE_APPEND);
  if (!f) return;
  f.println(line);
  f.close();
}

void memTrim() {
  if (!sdReady || !SD.exists(kMemPath)) return;
  File f = SD.open(kMemPath, FILE_READ);
  if (!f) return;
  String ring[kMemMaxLines];
  size_t cnt = 0, head = 0;
  bool over = false;
  while (f.available()) {
    String ln = f.readStringUntil('\n');
    ln.trim();
    if (ln.length() == 0) continue;
    ring[head] = ln;
    head = (head + 1) % kMemMaxLines;
    if (cnt < kMemMaxLines)
      cnt++;
    else
      over = true;
  }
  f.close();
  if (!over) return;  // 上限内ならそのまま
  File w = SD.open(kMemPath, FILE_WRITE);
  if (!w) return;
  size_t start = head;  // overのとき head が最古の位置
  for (size_t i = 0; i < cnt; ++i) w.println(ring[(start + i) % kMemMaxLines]);
  w.close();
}

void memLog(const String& question, const String& answer) {
  if (!behaviorSnapshot().historyMode) return;
  memAppendSd(String("QA\t") + question + "\t" + answer);
  static uint8_t lines = 0;
  if (++lines >= 16) {
    lines = 0;
    memTrim();
  }
}
}  // namespace
