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

// 古い行を消して最新 kMemMaxLines 行だけを残す。内部RAMは Wi-Fi・TLS で残り少ないので、全行を String で
// 持たず、行を数えてから1行ずつ一時ファイルへ写して置き換える。
void memTrim() {
  if (!sdReady || !SD.exists(kMemPath)) return;
  File f = SD.open(kMemPath, FILE_READ);
  if (!f) return;
  size_t lines = 0;
  while (f.available()) {
    String ln = f.readStringUntil('\n');
    ln.trim();
    if (ln.length()) ++lines;
  }
  f.close();
  if (lines <= kMemMaxLines) return;  // 上限内ならそのまま
  const char* const tmpPath = "/dsv_mem.tmp";
  f = SD.open(kMemPath, FILE_READ);
  File w = SD.open(tmpPath, FILE_WRITE);
  if (!f || !w) {
    f.close();
    w.close();
    return;
  }
  size_t skip = lines - kMemMaxLines;
  bool ok = true;
  while (ok && f.available()) {
    String ln = f.readStringUntil('\n');
    ln.trim();
    if (!ln.length()) continue;
    if (skip) {
      --skip;
      continue;
    }
    ok = w.println(ln) == ln.length() + 2;
  }
  f.close();
  w.close();
  if (ok && SD.remove(kMemPath)) SD.rename(tmpPath, kMemPath);
  else SD.remove(tmpPath);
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
