#include <cassert>
#include "../../../stackchan/voice/StackchanVoice/scv_timer_policy.h"
using namespace scv_timer;

int main() {
  assert(parse("二十五分のタイマーをセットしてください").seconds == 1500);
  assert(parse("十分タイマー").seconds == 600);
  assert(parse("五秒後にしごとって教えて").label == "しごと");
  assert(parse("３分タイマー").seconds == 180);
  assert(parse("タイマーを 25 分にセットして").seconds == 1500);
  assert(parse("24時間後に知らせて").seconds == 86400);
  assert(parse("10分後に水を飲むって教えて").label == "水を飲む");
  assert(parse("5秒後に休憩と知らせて").label == "休憩");
  assert(parse("タイマーあと何分").action == Action::Status);
  assert(parse("タイマーを一時停止して").action == Action::Pause);
  assert(parse("タイマー再開").action == Action::Resume);
  assert(parse("タイマーを止めて").action == Action::Cancel);
  assert(parse("タイマーをもう5分").action == Action::Snooze);
  for (auto s : {"0秒タイマー", "25時間タイマー", "99999999999999999999秒タイマー",
                 "86401秒タイマー", "1441分後に教えて"}) assert(parse(s).action == Action::Invalid);
  for (auto s : {"", "タイマーとは何", "10分後に出かける", "今は3時", "タイマー止めてと言った",
                 "タイマーの使い方", "今日は3分タイマー", "明日の3分タイマーを調べて"})
    assert(parse(s).action == Action::None);
  assert(!validLabel("a\nb") && !validLabel(std::string(73, 'x')) && validLabel(std::string(72, 'x')));

  Timer t;
  assert(!t.change(Action::Pause, 10));
  assert(!t.change(Action::Start, 10, 86401));
  const uint32_t start = UINT32_MAX - 2500;
  assert(t.change(Action::Start, start, 6, "休憩"));
  assert(!t.change(Action::Start, start, 20));
  assert(t.segments(start) == 6 && t.segments(start + 1000) == 5);
  assert(t.change(Action::Pause, start + 1300));
  assert(t.left(9000) == 4700 && t.segments(9000) == 5);
  assert(!t.change(Action::Pause, 9000));
  assert(t.change(Action::Resume, 10000));
  t.update(14699);
  assert(t.left(14699) == 1 && t.segments(14699) == 1);
  const auto version = t.revision;
  t.update(14700);
  assert(t.revision != version && t.state == State::Done && t.left(14700) == 0);
  assert(!t.change(Action::Resume, 14700) && !t.change(Action::Start, 14700, 30));
  assert(t.change(Action::Snooze, 15000));
  assert(t.label == "休憩" && t.left(15000) == 300000 && t.segments(15000) == 6);
  assert(t.change(Action::Cancel, 16000) && t.label.empty() && !t.segments(16000));
  assert(t.change(Action::Start, start, kMaxSeconds));
  assert(t.segments(start) == 6 && t.left(start + 86400000) == 0);
  t.update(start + 86400000);
  assert(t.state == State::Done);
}
