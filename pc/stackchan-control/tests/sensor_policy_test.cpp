#include <cassert>
#include <climits>
#include <cstring>
#include <initializer_list>
#include "../../../stackchan/voice/StackchanVoice/scv_sensor_policy.h"

using namespace scv_sensor;

// 20msごとに頭のタッチを読んだことにして、起きたことを数える。
struct Head {
  HeadGesture g;
  uint32_t now = 1000;
  int counts[kEventCount + 1] = {};
  void hold(uint8_t front, uint8_t middle, uint8_t back, uint32_t ms) {
    const uint8_t zones[3] = {front, middle, back};
    for (uint32_t t = 0; t < ms; t += 20, now += 20) ++counts[headUpdate(g, zones, now)];
  }
  int events() const {
    int total = 0;
    for (int i = 0; i < kEventCount; ++i) total += counts[i];
    return total;
  }
};

int main() {
  // 頭を軽くタッチ: 離して少したってから1回。
  {
    Head h;
    h.hold(0, 2, 0, 100);
    assert(h.events() == 0);
    h.hold(0, 0, 0, 200);
    assert(h.counts[HeadTap] == 1 && h.events() == 1);
  }
  // 1回読んだだけの反応はタッチにしない（雑音）。
  {
    Head h;
    h.hold(1, 0, 0, 20);
    h.hold(0, 0, 0, 200);
    assert(h.events() == 0);
  }
  // 離したように見えても kReleaseMs 以内に戻れば、同じタッチ。
  {
    Head h;
    h.hold(0, 1, 0, 100);
    h.hold(0, 0, 0, 40);
    h.hold(0, 1, 0, 100);
    h.hold(0, 0, 0, 200);
    assert(h.counts[HeadTap] == 1 && h.events() == 1);
  }
  // 長くさわる: 押さえて1.5秒で1回。離してもタッチにはしない。
  {
    Head h;
    h.hold(2, 2, 2, 3000);
    assert(h.counts[HeadHold] == 1);
    h.hold(0, 0, 0, 200);
    assert(h.counts[HeadHold] == 1 && h.events() == 1);
  }
  // なでる: 前→中→後ろ、後ろ→中→前のどちらでも。離してもタッチにはしない。
  for (bool forward : {true, false}) {
    Head h;
    if (forward) {
      h.hold(2, 0, 0, 100);
      h.hold(2, 2, 0, 100);
      h.hold(0, 2, 2, 100);
    } else {
      h.hold(0, 0, 2, 100);
      h.hold(0, 2, 2, 100);
      h.hold(2, 2, 0, 100);
    }
    assert(h.counts[HeadStroke] == 1);
    h.hold(0, 0, 0, 200);
    assert(h.counts[HeadStroke] == 1 && h.events() == 1);
  }
  // 手のひらで一度に押さえたのは、なでたことにしない。
  {
    Head h;
    h.hold(3, 3, 3, 200);
    h.hold(0, 0, 0, 200);
    assert(h.counts[HeadStroke] == 0 && h.counts[HeadTap] == 1);
  }
  // 真ん中を通らない、速すぎる、遅すぎるものも、なでたことにしない。
  {
    Head h;
    h.hold(2, 0, 0, 100);
    h.hold(2, 0, 2, 100);
    h.hold(0, 0, 0, 200);
    assert(h.counts[HeadStroke] == 0);
    Head fast;
    fast.hold(2, 0, 0, 40);
    fast.hold(2, 2, 0, 20);
    fast.hold(2, 2, 2, 100);
    assert(fast.counts[HeadStroke] == 0);
    Head slow;
    slow.hold(2, 0, 0, 600);
    slow.hold(2, 2, 0, 600);
    slow.hold(2, 2, 2, 400);  // 前から後ろまで1.6秒。その間に長くさわったことになる
    assert(slow.counts[HeadStroke] == 0 && slow.counts[HeadHold] == 1);
  }
  // 手を離して続けてなでると、そのたびに数える。
  {
    Head h;
    for (int i = 0; i < 3; ++i) {
      h.hold(2, 0, 0, 100);
      h.hold(0, 2, 0, 100);
      h.hold(0, 0, 2, 100);
      h.hold(0, 0, 0, 400);
    }
    assert(h.counts[HeadStroke] == 3 && h.events() == 3);
  }
  // millis() が一周しても数える。
  {
    Head h;
    h.now = UINT32_MAX - 50;
    h.hold(0, 1, 0, 100);
    h.hold(0, 0, 0, 200);
    assert(h.counts[HeadTap] == 1);
  }

  // ゆらす: 1.5秒以内に大きな山が3回。首の動き（0.1G）や1回の衝撃では数えない。
  {
    ShakeDetector s;
    uint32_t now = 1000;
    for (int i = 0; i < 200; ++i, now += 20) assert(!shakeUpdate(s, 1.0f + (i % 2 ? 0.1f : -0.1f), now));
    assert(shakeUpdate(s, 2.0f, now) == false);
    now += 100;
    for (int i = 0; i < 100; ++i, now += 20) assert(!shakeUpdate(s, 1.0f, now));  // 1回の衝撃
    int fired = 0;
    for (int i = 0; i < 6; ++i) {
      fired += shakeUpdate(s, i % 2 ? 0.1f : 2.0f, now += 100);
      fired += shakeUpdate(s, 1.0f, now += 100);
    }
    assert(fired == 1);  // 続けてゆらしても3秒は1回
    now += kShakeCooldownMs;
    for (int i = 0; i < 3; ++i) {
      fired += shakeUpdate(s, 2.0f, now += 100);
      fired += shakeUpdate(s, 1.0f, now += 100);
    }
    assert(fired == 2);
    ShakeDetector slow;  // 山の間が空きすぎると数え直す
    now = 0;
    int slowFired = 0;
    for (int i = 0; i < 6; ++i) {
      slowFired += shakeUpdate(slow, 2.0f, now += 800);
      slowFired += shakeUpdate(slow, 1.0f, now += 10);
    }
    assert(slowFired == 0);
  }

  // 顔に手をかざす: 何もないときの値から上がったら1回。離すまで数えない。
  {
    // 動き始めは測り終わっていない（0 のこともある）。基準にするだけで数えない。
    Proximity start;
    uint32_t at = 0;
    assert(!proximityUpdate(start, 0, at += 100));
    for (int i = 0; i < 10; ++i) assert(!proximityUpdate(start, 300, at += 100));
    assert(!proximityUpdate(start, 450, at += 100) && proximityUpdate(start, 450, at += 100));
    Proximity p;
    uint32_t now = 0;
    for (int i = 0; i < 50; ++i) assert(!proximityUpdate(p, 30 + i % 5, now += 100));
    // 1回だけ跳ねた読み違いは数えない。
    for (int i = 0; i < 20; ++i) {
      assert(!proximityUpdate(p, 1795, now += 100));
      assert(!proximityUpdate(p, 3, now += 100));
    }
    for (int i = 0; i < 30; ++i) assert(!proximityUpdate(p, 32, now += 100));
    assert(!proximityUpdate(p, 400, now += 100) && proximityUpdate(p, 400, now += 100));
    for (int i = 0; i < 10; ++i) assert(!proximityUpdate(p, 400, now += 100));
    for (int i = 0; i < 30; ++i) assert(!proximityUpdate(p, 32, now += 100));
    assert(!proximityUpdate(p, 400, now += 100) && proximityUpdate(p, 400, now += 100));
    // 置き物で近いままなら、それを基準にして数えなくなる。
    for (int i = 0; i < 120; ++i) assert(!proximityUpdate(p, 400, now += 100));
    assert(!p.nearNow);
    for (int i = 0; i < 10; ++i) assert(!proximityUpdate(p, 405, now += 100));
    // 離れてすぐかざしても、2秒は数えない。
    Proximity q;
    now = 0;
    for (int i = 0; i < kWarmupReads; ++i) proximityUpdate(q, 30, now += 100);
    assert(!proximityUpdate(q, 400, now += 100) && proximityUpdate(q, 400, now += 100));
    assert(!proximityUpdate(q, 30, now += 100));
    assert(!proximityUpdate(q, 400, now += 100) && !proximityUpdate(q, 400, now += 100));
  }

  // 照度: データシートの式。暗いと0、赤外ばかりも0。
  assert(luxFrom(0, 0) == 0);
  assert(luxFrom(800, 0) > 170 && luxFrom(800, 0) < 180);  // 利得8倍
  assert(luxFrom(4, 0) < kDarkLux + 0.5f && luxFrom(16, 0) > kBrightLux);
  assert(luxFrom(0, 100) == 0);
  // 部屋の明るさ: 起動時の明るさでは動かない。暗いが10秒、明るいが3秒続いたら変わった。
  {
    Light l;
    uint32_t now = 0;
    assert(lightUpdate(l, 0, now) == kEventCount);  // 測り終わる前の 0 では暗いと決めない
    for (int i = 0; i < kWarmupReads; ++i) assert(lightUpdate(l, 200, now += 100) == kEventCount);
    assert(l.state == 1);
    for (int i = 0; i < 99; ++i) assert(lightUpdate(l, 0.5f, now += 100) == kEventCount);  // 9.9秒
    assert(lightUpdate(l, 200, now += 100) == kEventCount);                               // 手で隠しただけ
    Event seen = kEventCount;
    for (int i = 0; i <= 100 && seen == kEventCount; ++i) seen = lightUpdate(l, 0.5f, now += 100);
    assert(seen == RoomDark);
    for (int i = 0; i < 50; ++i) assert(lightUpdate(l, 2, now += 100) == kEventCount);  // あいだの明るさ
    seen = kEventCount;
    for (int i = 0; i <= 30 && seen == kEventCount; ++i) seen = lightUpdate(l, 100, now += 100);
    assert(seen == RoomBright);
    Light dark;
    for (int i = 0; i <= kWarmupReads; ++i) assert(lightUpdate(dark, 0.5f, i * 100) == kEventCount);
    assert(dark.state == 0);
  }

  // 動作の間: 同じ起きたことは1.5秒、ことばで返すは15秒空ける。初めてはすぐ動く。
  assert(actionAllowed(0, 0, false, Speak));
  assert(!actionAllowed(1499, 0, true, Happy) && actionAllowed(1500, 0, true, Happy));
  assert(!actionAllowed(14999, 0, true, Speak) && actionAllowed(15000, 0, true, Speak));
  assert(actionAllowed(1000, UINT32_MAX - 500, true, Happy));

  // 言う言葉: 前回と同じ行は続けない。初めて（last = -1）はそのまま。範囲外の乱数も行の中に収める。
  assert(nextLine(5, -1, 3) == 3 && nextLine(5, 2, 4) == 4);
  assert(nextLine(5, 3, 3) == 4 && nextLine(5, 4, 4) == 0);
  assert(nextLine(1, 0, 0) == 0 && nextLine(5, -1, 7) == 2 && nextLine(0, -1, 0) == 0);
  for (int last = 0; last < 5; ++last)
    for (int roll = 0; roll < 5; ++roll) assert(nextLine(5, last, roll) != last);
  for (int i = 0; i < kEventCount; ++i) assert(strlen(kEventKeys[i]) && strlen(kEventLabels[i]) && strlen(kEventPrompts[i]));
  for (int i = 0; i < kActionCount; ++i) assert(strlen(kActionLabels[i]));
}
