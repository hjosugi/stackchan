#pragma once

namespace {

// CoreS3 の横長画面に収まる 10列×4行。最終行は操作キー。
bool enterWifiField(const char* label, String& value, bool password) {
  static const char* const layouts[] = {
      "1234567890qwertyuiopasdfghjkl-zxcvbnm,./",
      "1234567890QWERTYUIOPASDFGHJKL_ZXCVBNM:;?",
      "!@#$%^&*()[]{}<>+=|~`'\"\\/.,:;?-_ ",
  };
  auto& d = M5.Display;
  unsigned layout = 0;
  const int col = d.width() / 10, row = 36, top = 48;
  for (;;) {
    d.fillScreen(TFT_BLACK);
    d.setFont(&fonts::lgfxJapanGothic_12);
    d.setTextDatum(TL_DATUM);
    d.setTextColor(TFT_WHITE, TFT_BLACK);
    d.drawString(label, 4, 2);
    String preview = value;
    if (password) for (size_t i = 0; i < preview.length(); ++i) preview.setCharAt(i, '*');
    d.drawString(preview.substring(preview.length() > 38 ? preview.length() - 38 : 0), 4, 23);
    const char* keys = layouts[layout];
    for (size_t i = 0; keys[i]; ++i) {
      int x = (i % 10) * col, y = top + (i / 10) * row;
      d.drawRect(x, y, col, row, TFT_DARKGREY);
      d.drawString(keys[i] == ' ' ? "_" : String(keys[i]), x + 9, y + 10);
    }
    const char* actions[] = {"abc/ABC/記号", "けす", "やめる", "決定"};
    for (int i = 0; i < 4; ++i) d.drawString(actions[i], i * (d.width() / 4) + 2, 207);
    while (M5.Touch.getCount()) { M5.update(); delay(10); }
    do { M5.update(); delay(10); } while (!M5.Touch.getCount());
    auto touch = M5.Touch.getDetail();
    if (touch.y >= top + row * 4) {
      int action = touch.x / (d.width() / 4);
      if (action == 0) layout = (layout + 1) % 3;
      if (action == 1 && value.length()) value.remove(value.length() - 1);
      if (action == 2) return false;
      if (action == 3 && (password || value.length())) return true;
    } else if (touch.y >= top) {
      size_t index = ((touch.y - top) / row) * 10 + touch.x / col;
      if (index < strlen(keys) && value.length() < (password ? 64u : 32u)) value += keys[index];
    }
  }
}

bool joinWifi(const String& ssid, const String& password) {
  if (ssid.isEmpty()) return false;
  say("Wi-Fi にせつぞく中…");
  WiFi.begin(ssid.c_str(), password.c_str());
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) delay(100);
  return WiFi.status() == WL_CONNECTED;
}

void setupWifiOnDevice() {
  String ssid, password;
  if (!enterWifiField("2.4GHz Wi-Fi の SSID", ssid, false) ||
      !enterWifiField("Wi-Fi のパスワード", password, true)) {
    say("Wi-Fi せっていを とじたよ");
  } else if (joinWifi(ssid, password)) {
    prefs.putString("wifi_ssid", ssid);
    prefs.putString("wifi_pass", password);
    say("Wi-Fi につながったよ");
  } else {
    say("Wi-Fi にせつぞくできないよ。ながおしで もういちど");
  }
}

}  // namespace
