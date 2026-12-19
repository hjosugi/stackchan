#pragma once
#include "scv_timer_policy.h"
#include <mutex>

namespace {
std::mutex timerMutex;
scv_timer::Timer deskTimer;
bool timerNotice = false;
bool timerLedsReady = false;

void updateTimerLocked(uint32_t now) {
  const auto before = deskTimer.state;
  deskTimer.update(now);
  if (before != deskTimer.state) timerNotice = true;
}

uint32_t timerRevision() {
  std::lock_guard<std::mutex> lock(timerMutex);
  updateTimerLocked(millis());
  return deskTimer.revision;
}

String timerTime(uint32_t ms) {
  const uint32_t seconds = (ms + 999) / 1000;
  String s;
  if (seconds >= 3600) s += String(seconds / 3600) + "時間";
  if (seconds / 60 % 60) s += String(seconds / 60 % 60) + "分";
  if (seconds % 60) s += String(seconds % 60) + "秒";
  return s;
}

String timerMessageLocked(uint32_t now) {
  using scv_timer::State;
  if (deskTimer.state == State::Idle) return "タイマーは動いていないよ。";
  const String label = deskTimer.label.c_str();
  if (deskTimer.state == State::Done)
    return label.isEmpty() ? "時間だよ！" : String("時間だよ！ ") + label;
  String msg = deskTimer.state == State::Paused ? "一時停止中。あと" : "あと";
  msg += timerTime(deskTimer.left(now));
  if (!label.isEmpty()) msg += String("。") + label;
  return msg;
}

// 保存された予定やネット上の情報を推測せず、本体で確認できた値だけをまとめる。
String deskSummary() {
  String message;
  struct tm t;
  if (getLocalTime(&t, 0)) {
    const char* days[] = {"日", "月", "火", "水", "木", "金", "土"};
    char timeText[64];
    snprintf(timeText, sizeof(timeText), "%d月%d日%s曜日、%d時%02d分。", t.tm_mon + 1, t.tm_mday,
             days[t.tm_wday], t.tm_hour, t.tm_min);
    message = timeText;
  } else message = "時計を合わせているよ。";
  const auto h = hardwareSnapshot();
  if (h.batteryReady) message += String("電池は約") + h.batteryPercent + "%。";
  std::lock_guard<std::mutex> lock(timerMutex);
  const uint32_t now = millis();
  updateTimerLocked(now);
  if (deskTimer.state != scv_timer::State::Idle) message += String("タイマーは") + timerMessageLocked(now);
  return message;
}

// 会話での操作は顔照合やLLMの前に処理する。ロボットへの質問をPCへ送る命令とは区別する。
bool timerConversation(const String& text) {
  using scv_timer::Action;
  if (text == "今のまとめ" || text == "いまのまとめ" || text == "朝のまとめ" || text == "おはよう、朝のまとめ") {
    moodHappy();
    say(deskSummary(), 20000);
    return true;
  }
  const auto r = scv_timer::parse(text.c_str());
  if (r.action == Action::None) return false;
  String message;
  {
    std::lock_guard<std::mutex> lock(timerMutex);
    const uint32_t now = millis();
    updateTimerLocked(now);
    if (r.action == Action::Invalid) message = "1秒から24時間で、短い用件を教えてね。";
    else if (r.action == Action::Status) message = timerMessageLocked(now);
    else if (deskTimer.change(r.action, now, r.seconds, r.label)) {
      timerNotice = false;
      message = r.action == Action::Cancel ? String("タイマーを止めたよ。") : timerMessageLocked(now);
    } else if (r.action == Action::Start) message = String("先に今のタイマーを止めてね。") + timerMessageLocked(now);
    else message = timerMessageLocked(now);
  }
  say(message);
  return true;
}

// 本体に表示するのは loop だけ。メニューや録音中に満了したら、戻った時点で通知する。
void timerTick() {
  if (inMenu) return;
  String message;
  bool done;
  {
    std::lock_guard<std::mutex> lock(timerMutex);
    const uint32_t now = millis();
    updateTimerLocked(now);
    if (!timerNotice) return;
    timerNotice = false;
    done = deskTimer.state == scv_timer::State::Done;
    message = deskTimer.state == scv_timer::State::Idle ? String("タイマーを止めたよ。") : timerMessageLocked(now);
  }
  noteActivity();
  updateSleepDisplay(false);
  if (done) moodHappy();
  say(message, done ? 30000 : 4000);
}

// 通知が見えている間の短い画面タップは確認に使う。通常の音声入力や長押しの設定はそのまま。
bool dismissTimer() {
  std::lock_guard<std::mutex> lock(timerMutex);
  if (deskTimer.state != scv_timer::State::Done || !speechExpires ||
      speechBacking != timerMessageLocked(millis())) return false;
  deskTimer.change(scv_timer::Action::Cancel, millis());
  timerNotice = false;
  return true;
}

const char* timerCommand(JsonObjectConst input, JsonObject out) {
  using namespace scv_timer;
  const String op = input["action"] | "";
  std::lock_guard<std::mutex> lock(timerMutex);
  const uint32_t now = millis();
  updateTimerLocked(now);
  if (op != "status") {
    if (!input["revision"].is<uint32_t>() || input["revision"].as<uint32_t>() != deskTimer.revision)
      return "timer_changed";
    Action action = Action::None;
    if (op == "start") action = Action::Start;
    else if (op == "pause") action = Action::Pause;
    else if (op == "resume") action = Action::Resume;
    else if (op == "cancel") action = Action::Cancel;
    else if (op == "snooze") action = Action::Snooze;
    if (action == Action::Start && (!input["seconds"].is<uint32_t>() || !input["label"].is<const char*>()))
      return "invalid_timer";
    const auto label = input["label"].as<JsonString>();
    if (!deskTimer.change(action, now, input["seconds"] | 0u,
                          label ? std::string_view(label.c_str(), label.size()) : std::string_view{}))
      return "invalid_timer";
    timerNotice = true;
  }
  const char* states[] = {"idle", "running", "paused", "done"};
  out["state"] = states[static_cast<unsigned>(deskTimer.state)];
  out["revision"] = deskTimer.revision;
  out["label"] = deskTimer.label;
  out["duration_ms"] = deskTimer.duration;
  out["remaining_ms"] = deskTimer.left(now);
  out["lights"] = timerLedsReady;
  return nullptr;
}
}  // namespace
