#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace scv_timer {
constexpr uint32_t kMaxSeconds = 24 * 60 * 60;
constexpr size_t kLabelBytes = 72;
enum class State { Idle, Running, Paused, Done };
enum class Action { None, Start, Pause, Resume, Cancel, Snooze, Status, Invalid };

inline bool validLabel(std::string_view label) {
  if (label.size() > kLabelBytes) return false;
  for (unsigned char c : label) if (c < 32 || c == 127) return false;
  return true;
}

// いま動いている1件だけをRAMで持つ。時刻合わせや millis() の一周に影響されない。
struct Timer {
  State state = State::Idle;
  uint32_t revision = 1, started = 0, duration = 0, remaining = 0;
  std::string label;

  void update(uint32_t now) {
    if (state == State::Running && now - started >= remaining) {
      state = State::Done;
      remaining = 0;
      ++revision;
    }
  }
  uint32_t left(uint32_t now) const {
    if (state != State::Running) return remaining;
    return now - started >= remaining ? 0 : remaining - (now - started);
  }
  // 左右に同じ数のランプを点灯する。1秒未満でも最後の1つを残す。
  unsigned segments(uint32_t now) const {
    return duration ? (left(now) * 6 + duration - 1) / duration : 0;
  }
  bool change(Action action, uint32_t now, uint32_t seconds = 0, std::string_view message = {}) {
    update(now);
    switch (action) {
      case Action::Start:
        if (state != State::Idle || !seconds || seconds > kMaxSeconds || !validLabel(message)) return false;
        label = message;
        started = now;
        remaining = duration = seconds * 1000;
        state = State::Running;
        break;
      case Action::Pause:
        if (state != State::Running) return false;
        remaining = left(now);
        state = State::Paused;
        break;
      case Action::Resume:
        if (state != State::Paused) return false;
        started = now;
        state = State::Running;
        break;
      case Action::Snooze:
        if (state != State::Done) return false;
        started = now;
        remaining = duration = 300000;
        state = State::Running;
        break;
      case Action::Cancel:
        if (state == State::Idle) return false;
        state = State::Idle;
        remaining = duration = 0;
        label.clear();
        break;
      default: return false;
    }
    ++revision;
    return true;
  }
};

struct Request {
  Action action = Action::None;
  uint32_t seconds = 0;
  std::string label;
  Request(Action a, uint32_t s = 0, std::string_view l = {}) : action(a), seconds(s), label(l) {}
};

inline bool take(std::string_view& s, std::string_view part) {
  if (s.substr(0, part.size()) != part) return false;
  s.remove_prefix(part.size());
  return true;
}
inline bool suffix(std::string_view& s, std::string_view part) {
  if (s.size() < part.size() || s.substr(s.size() - part.size()) != part) return false;
  s.remove_suffix(part.size());
  return true;
}
inline void trim(std::string_view& s) {
  while (take(s, " ") || take(s, "　") || take(s, "、")) {}
  while (suffix(s, " ") || suffix(s, "　") || suffix(s, "、")) {}
}

// 音声認識の「三分」「十五分」「二十五分」も数える。
inline unsigned kanjiDigit(std::string_view& s) {
  constexpr std::string_view digits[] = {"一","二","三","四","五","六","七","八","九"};
  for (unsigned i = 0; i < 9; ++i) if (take(s, digits[i])) return i + 1;
  return 0;
}
inline unsigned number(std::string_view& s) {
  const unsigned first = kanjiDigit(s);
  if (take(s, "十")) return (first ? first : 1) * 10 + kanjiDigit(s);
  if (first) return first;
  unsigned n = 0;
  constexpr std::string_view wide[] = {"０","１","２","３","４","５","６","７","８","９"};
  while (!s.empty()) {
    unsigned digit = 0;
    if (s[0] >= '0' && s[0] <= '9') {
      digit = s[0] - '0';
      s.remove_prefix(1);
    } else {
      while (digit < 10 && !take(s, wide[digit])) ++digit;
      if (digit == 10) break;
    }
    // 上限を超えたら値を増やさず、単位まで読み進めて範囲エラーにする。
    if (n <= kMaxSeconds) n = n * 10 + digit;
  }
  return n;
}

// タイマーについての普通の質問や、時刻を含むだけの会話を操作として扱わない。
inline Request parse(std::string_view s) {
  trim(s);
  if (s == "タイマー、あと何分" || s == "タイマー、あと何秒" || s == "タイマーあと何分" || s == "タイマーあと何秒" || s == "タイマーの残り時間" ||
      s == "タイマーを確認" || s == "タイマーの残り" || s == "タイマーはあと何分") return Action::Status;
  if (s == "タイマーを一時停止" || s == "タイマー一時停止" || s == "タイマーを一時停止して") return Action::Pause;
  if (s == "タイマーを再開" || s == "タイマー再開" || s == "タイマーを再開して") return Action::Resume;
  if (s == "タイマーを止めて" || s == "タイマー止めて" || s == "タイマーをキャンセル" ||
      s == "タイマー停止" || s == "タイマーを消して") return Action::Cancel;
  if (s == "タイマーをあと5分" || s == "タイマーをもう5分" || s == "タイマーをあと５分") return Action::Snooze;
  const bool first = take(s, "タイマー");
  if (first) { take(s, "を"); trim(s); }
  const auto before = s.size();
  const unsigned n = number(s);
  if (s.size() == before) return Action::None;
  trim(s);
  const unsigned unit = take(s, "秒") ? 1 : take(s, "分") ? 60 : take(s, "時間") ? 3600 : 0;
  if (!unit) return Action::None;
  trim(s);
  if (!first && (take(s, "後に") || take(s, "後、"))) {
    if (!(suffix(s, "教えて") || suffix(s, "知らせて") || suffix(s, "思い出させて"))) return Action::None;
    trim(s);
    if (!suffix(s, "って") && s.size() >= 3 && s.substr(s.size() - 3) == "と") {
      // 「休憩と知らせて」の助詞だけを落とす。ひらがなの語尾はそのままにする。
      if (s.size() >= 6 && static_cast<unsigned char>(s[s.size() - 6]) >= 0xe4) suffix(s, "と");
    }
    trim(s);
  } else {
    if (!first) {
      take(s, "の");
      trim(s);
      if (!take(s, "タイマー")) return Action::None;
    }
    trim(s);
    if (!(s.empty() || s == "をセットして" || s == "セットして" || s == "をかけて" ||
          s == "かけて" || s == "お願い" || s == "をお願い" || s == "にセットして" || s == "でお願い" || s == "をセットしてください" || s == "にして")) return Action::None;
    s = {};
  }
  if (!n || n > kMaxSeconds / unit || !validLabel(s)) return Action::Invalid;
  return {Action::Start, n * unit, s};
}
}  // namespace scv_timer
