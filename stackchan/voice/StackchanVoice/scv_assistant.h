#pragma once

namespace {

enum class TalkMode : uint8_t { Chat, English, Lookup, Custom };
const char* const modeNames[] = {"雑談", "英会話", "調べもの", "カスタム"};
TalkMode talkMode = TalkMode::Chat;
String lastQuestion, lastReply, weatherArea;
uint32_t lastReplyAt = 0;
bool lastWasLookup = false;
struct SearchSource { String url, title; };
SearchSource sources[4];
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

int addSource(const char* address, const char* title) {
  String url(address);
  if (url.length() > 2048 || (!url.startsWith("https://") && !url.startsWith("http://"))) return -1;
  for (size_t i = 0; i < sourceCount; ++i) if (url == sources[i].url) return i;
  if (sourceCount >= sizeof(sources) / sizeof(sources[0])) return -1;
  sources[sourceCount] = {url, String(title)};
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

// 短い字幕用の回答。端末から必要な記憶だけを添えて送信する。
bool askLlm(const String& question, String& answer, bool search, const String& photo) {
  JsonDocument req;
  req["model"] = SCV_OPENAI_MODEL;
  req["store"] = false;
  req["max_output_tokens"] = search ? 512 : kResponseTokenLimit;
  if (kTerra) req["reasoning"]["effort"] = "none";
  String instructions = String("あなたは優しい卓上ロボット、スタックちゃん。字幕用に短く3文以内。気分: ") +
                        moodLabel() + "、" + energyLabel() + "。" + memContext();
  if (talkMode == TalkMode::English) instructions += "英会話の相手として短い英語で返し、日本語で一言ヒントを添える。";
  if (talkMode == TalkMode::Custom) instructions += "\n" + customInstructions();
  if (search) {
    req["tools"][0]["type"] = "web_search";
    req["tools"][0]["search_context_size"] = "low";
    req["max_tool_calls"] = 1;
    req["tool_choice"] = wantsSearch(question) ? "required" : "auto";
    req["include"][0] = "web_search_call.action.sources";
    instructions += "最新情報・予報は検索して出典を付ける。天気は地域と対象日を明記する。"
                    "地域が不明なら検索せず質問する。回答の日時や天気を推測しない。";
    if (weatherArea.length()) instructions += "指定のないときの予報地域: " + weatherArea;
    struct tm now;
    char date[24];
    if (getLocalTime(&now, 0) && strftime(date, sizeof(date), "%Y-%m-%d JST", &now))
      instructions += String(" 今日: ") + date;
  }
  req["instructions"] = instructions;
  JsonArray input = req["input"].to<JsonArray>();
  if (recentConversation()) {
    auto previous = input.add<JsonObject>();
    previous["role"] = "user";
    previous["content"] = lastQuestion;
    auto previousAnswer = input.add<JsonObject>();
    previousAnswer["role"] = "assistant";
    previousAnswer["content"] = lastReply;
  }
  auto turn = input.add<JsonObject>();
  turn["role"] = "user";
  if (photo.isEmpty()) turn["content"] = question;
  else {
    auto content = turn["content"].to<JsonArray>();
    auto prompt = content.add<JsonObject>();
    prompt["type"] = "input_text";
    prompt["text"] = question;
    auto image = content.add<JsonObject>();
    image["type"] = "input_image";
    image["image_url"] = photo;
    image["detail"] = "low";
  }

  String body, resp;
  serializeJson(req, body);
  int status = httpPost("/v1/responses", "application/json",
                        reinterpret_cast<const uint8_t*>(body.c_str()), body.length(), resp);
  if (status != 200) {
    showStatus((String("GPT エラー ") + status).c_str(), TFT_RED);
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, resp)) {
    showStatus("応答の解析に失敗", TFT_RED);
    return false;
  }
  addUsage(doc["usage"]["input_tokens"] | 0, doc["usage"]["output_tokens"] | 0, 0);
  sourceCount = 0;
  for (JsonObject item : doc["output"].as<JsonArray>()) {
    if (item["type"] == "web_search_call") prefs.putUInt("web_calls", prefs.getUInt("web_calls", 0) + 1);
    if (item["type"] != "message") continue;
    for (JsonObject part : item["content"].as<JsonArray>()) {
      if (part["type"] == "output_text") answer += (part["text"] | "");
      for (JsonObject ref : part["annotations"].as<JsonArray>()) {
        if (ref["type"] != "url_citation") continue;
        int i = addSource(ref["url"] | "", ref["title"] | "");
        if (i >= 0) answer.replace("(" + sources[i].url + ")", String("[") + (i + 1) + "]");
      }
      if (part["type"] == "refusal") answer += (part["refusal"] | "");
    }
  }
  if (search && !sourceCount) {
    for (JsonObject item : doc["output"].as<JsonArray>()) {
      if (item["type"] != "web_search_call") continue;
      for (JsonObject source : item["action"]["sources"].as<JsonArray>())
        addSource(source["url"] | "", source["title"] | "");
    }
  }
  answer.trim();
  if (answer.isEmpty()) say("へんじの もじが とどかなかったよ");
  return !answer.isEmpty();
}

}  // namespace
