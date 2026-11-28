#pragma once

namespace {

enum class TalkMode : uint8_t { Chat, English, Lookup, Custom };
const char* const modeNames[] = {"雑談", "英会話", "調べもの", "カスタム"};
TalkMode talkMode = TalkMode::Chat;
String lastQuestion, lastReply, weatherArea;
uint32_t lastReplyAt = 0;
bool lastWasLookup = false;
String sources[4];
size_t sourceCount = 0;

bool recentConversation() {
  return !lastReply.isEmpty() && millis() - lastReplyAt < 120000;
}

bool wantsSearch(const String& q) {
  const char* cues[] = {"検索", "調べ", "しらべ", "天気", "てんき", "予報", "気温", "雨", "最新", "ニュース",
                        "weather", "forecast", "search", "look up"};
  String lower = q;
  lower.toLowerCase();
  for (const char* cue : cues) if (lower.indexOf(cue) >= 0) return true;
  return talkMode == TalkMode::Lookup;
}

bool needsWeatherArea(const String& question) {
  if (weatherArea.length() || (recentConversation() && lastWasLookup)) return false;
  if (question.indexOf("天気") < 0 && question.indexOf("てんき") < 0) return false;
  String rest = question;
  const char* words[] = {"お天気", "天気", "てんき", "予報", "きょう", "今日", "あした", "明日",
                         "明後日", "今週", "週末", "の", "を", "は", "教えて", "ください", "どう",
                         "ですか", "かな", "？", "?", "。", "、", " "};
  for (const char* word : words) rest.replace(word, "");
  return rest.isEmpty();
}

int addSource(const char* address) {
  String url(address);
  if (!url.startsWith("https://") && !url.startsWith("http://")) return -1;
  for (size_t i = 0; i < sourceCount; ++i) if (url == sources[i]) return i;
  if (sourceCount >= sizeof(sources) / sizeof(sources[0])) return -1;
  sources[sourceCount] = url;
  return sourceCount++;
}

String customInstructions() {
  if (!sdReady) return "";
  File f = SD.open("/stackchan.txt");
  if (!f || f.size() > 512) return "";
  String instructions = f.readString();
  instructions.trim();
  return instructions;
}

bool setWeatherArea(const String& q) {
  const char* prefix = "天気の地域は";
  if (!q.startsWith(prefix)) return false;
  String area = q.substring(strlen(prefix));
  area.trim();
  if (area.endsWith("。")) area.remove(area.length() - strlen("。"));
  if (area.isEmpty() || area.length() > 96) {
    say("「天気の地域は横浜」のように市区町村を指定してね");
  } else if (prefs.putString("weather_area", area)) {
    weatherArea = area;
    lastReply = "";
    say("天気の地域を " + area + " にしたよ");
  } else {
    say("地域を保存できなかったよ");
  }
  return true;
}

void rememberTurn(const String& q, const String& a, bool lookup) {
  lastQuestion = q;
  lastReply = a;
  lastReplyAt = millis();
  lastWasLookup = lookup;
}

void showSources() {
  if (!sourceCount) { say("この回答には検索の出典がないよ"); return; }
  auto& d = M5.Display;
  for (size_t i = 0; i < sourceCount; ++i) {
    d.fillScreen(TFT_BLACK);
    d.setFont(&fonts::lgfxJapanGothic_12);
    d.setTextColor(TFT_WHITE, TFT_BLACK);
    d.setTextDatum(TL_DATUM);
    int host = sources[i].indexOf("://") + 3;
    int end = sources[i].indexOf('/', host);
    d.drawString(sources[i].substring(host, end < 0 ? sources[i].length() : end), 4, 2);
    // 長いURLから巨大なQRを割り当てない。必要なら字幕で全文を確認できる。
    if (sources[i].length() > 450) { say(sources[i]); return; }
    uint8_t version = sources[i].length() > 200 ? 10 : (sources[i].length() > 80 ? 6 : 3);
    d.qrcode(sources[i].c_str(), 68, 20, 184, version, true);
    d.drawString(String(i + 1) + "/" + sourceCount + "  タッチで次へ", 4, 217);
    while (M5.Touch.getCount()) { M5.update(); delay(10); }
    do { M5.update(); delay(10); } while (!M5.Touch.getCount());
  }
  d.fillScreen(TFT_BLACK);
  say(lastReply);
}

}  // namespace
