#pragma once
#include <cmath>
#include <cstdint>

// 本体のセンサーで起きたことと、そのときの動作。読み取りとは切り離し、PCでテストする。
namespace scv_sensor {
// 起きたこと。並びは保存形式と管理アプリの配列の順番なので、後ろにだけ足す。
enum Event : uint8_t { HeadTap, HeadStroke, HeadHold, Shake, HandOver, RoomDark, RoomBright, kEventCount };
// 動作。並びは保存形式と管理アプリの値なので、後ろにだけ足す。
enum Action : uint8_t { None, Listen, Wake, Happy, Surprise, Sleep, Speak, kActionCount };
constexpr const char* kEventKeys[kEventCount] = {"head_tap", "head_stroke", "head_hold", "shake",
                                                 "hand_over", "room_dark", "room_bright"};
constexpr const char* kEventLabels[kEventCount] = {"頭をタッチ", "頭をなでる", "頭を長くさわる", "ゆらす",
                                                   "顔に手をかざす", "部屋が暗くなる", "部屋が明るくなる"};
constexpr const char* kActionLabels[kActionCount] = {"なにもしない", "起きて聞く", "起きる", "よろこぶ",
                                                     "おどろく", "眠る", "ことばで返す"};
// 「ことばで返す」で LLM に渡す、起きたことの説明。
constexpr const char* kEventPrompts[kEventCount] = {
    "（あなたは頭を軽くタッチされた。ひとことで反応して）", "（あなたは頭をなでられた。ひとことで反応して）",
    "（あなたは頭にしばらく手をのせられた。ひとことで反応して）", "（あなたは本体をゆらされた。ひとことで反応して）",
    "（あなたの顔の前に手がかざされた。ひとことで反応して）", "（部屋が暗くなった。ひとことで反応して）",
    "（部屋が明るくなった。ひとことで反応して）"};

// 同じ起きたことで続けて動かない間。ことばで返すは LLM を呼ぶので長めに空ける。
constexpr uint32_t kActionGapMs = 1500, kSpeakGapMs = 15000;
inline bool actionAllowed(uint32_t now, uint32_t last, bool everRan, uint16_t action) {
  return !everRan || now - last >= (action == Speak ? kSpeakGapMs : kActionGapMs);
}
// 動作で言う言葉を count 通りから選ぶ。roll は 0〜count-1 の乱数。前回（last）と同じなら次の行にする。
inline int nextLine(int count, int last, int roll) {
  if (count <= 0) return 0;
  roll = ((roll % count) + count) % count;
  return count > 1 && roll == last ? (roll + 1) % count : roll;
}

// ---- 頭のタッチ（前・中・後ろの3か所） ------------------------------------------
// タッチ: 離したとき。長くさわる: 押さえて kHoldMs たったとき。なでる: 前と後ろの端を、真ん中を
// はさんで順に（どちら向きでも）触ったとき。なでた・長くさわった後に離しても、タッチにはしない。
constexpr uint32_t kHoldMs = 1500, kReleaseMs = 80, kMinTapMs = 10;  // 読むのは20msごと。1回だけの反応は数えない
constexpr uint32_t kStrokeMinMs = 100, kStrokeMaxMs = 1000, kStrokeRepeatMs = 600;
struct HeadGesture {
  bool down = false, stroked = false, held = false, strokedOnce = false;
  uint32_t downAt = 0, lastTouch = 0, strokeAt = 0;
  bool zoneOn[3] = {false, false, false}, zoneSeen[3] = {false, false, false};
  uint32_t zoneAt[3] = {0, 0, 0};
};
// zones: 前・中・後ろの強さ（0 は触れていない）。起きたことがなければ kEventCount。
inline Event headUpdate(HeadGesture& g, const uint8_t zones[3], uint32_t now) {
  const bool any = zones[0] || zones[1] || zones[2];
  if (any && !g.down) {
    g.down = true;
    g.downAt = now;
    g.stroked = g.held = false;
    for (int i = 0; i < 3; ++i) g.zoneSeen[i] = g.zoneOn[i] = false;
  }
  Event out = kEventCount;
  for (int i = 0; i < 3; ++i) {
    const bool on = zones[i] > 0;
    if (on && !g.zoneOn[i]) {
      // 端に触れた。反対の端から真ん中を通って来たなら、なでた。
      const int other = 2 - i;
      if (i != 1 && g.zoneSeen[other] && g.zoneSeen[1]) {
        const uint32_t span = now - g.zoneAt[other];
        const bool middleBetween = int32_t(g.zoneAt[1] - g.zoneAt[other]) >= 0 && int32_t(now - g.zoneAt[1]) > 0;
        if (middleBetween && span >= kStrokeMinMs && span <= kStrokeMaxMs &&
            (!g.strokedOnce || now - g.strokeAt >= kStrokeRepeatMs)) {
          out = HeadStroke;
          g.stroked = g.strokedOnce = true;
          g.strokeAt = now;
        }
      }
      g.zoneAt[i] = now;
      g.zoneSeen[i] = true;
    }
    g.zoneOn[i] = on;
  }
  if (any) {
    g.lastTouch = now;
    if (out == kEventCount && !g.stroked && !g.held && now - g.downAt >= kHoldMs) {
      g.held = true;
      out = HeadHold;
    }
    return out;
  }
  if (g.down && now - g.lastTouch >= kReleaseMs) {
    g.down = false;
    if (!g.stroked && !g.held && g.lastTouch - g.downAt >= kMinTapMs) return HeadTap;
  }
  return out;
}

// ---- ゆらす（加速度） -------------------------------------------------------------
// 重力 1G からのずれが大きい山を kShakeWindowMs 内に kShakePeaks 回数えたら、ゆらされた。
// 首のサーボの動きは 0.1G に届かないので数えない。落としたときの無重力と着地も、ゆらしたことになる。
constexpr float kShakeHighG = 0.7f, kShakeLowG = 0.35f;
constexpr uint32_t kShakeWindowMs = 1500, kShakeCooldownMs = 3000;
constexpr uint8_t kShakePeaks = 3;
struct ShakeDetector {
  bool high = false, firedOnce = false;
  uint8_t peaks = 0;
  uint32_t firstPeak = 0, firedAt = 0;
};
inline bool shakeUpdate(ShakeDetector& s, float magnitudeG, uint32_t now) {
  const float deviation = std::fabs(magnitudeG - 1.0f);
  if (s.high) {
    if (deviation <= kShakeLowG) s.high = false;
    return false;
  }
  if (deviation < kShakeHighG) return false;
  s.high = true;
  if (!s.peaks || now - s.firstPeak > kShakeWindowMs) {
    s.peaks = 0;
    s.firstPeak = now;
  }
  if (++s.peaks < kShakePeaks) return false;
  s.peaks = 0;
  if (s.firedOnce && now - s.firedAt < kShakeCooldownMs) return false;
  s.firedOnce = true;
  s.firedAt = now;
  return true;
}

// ---- 顔に手をかざす（近接センサー、0〜2047） ---------------------------------------
// 何もないときの値を少しずつ追い、そこから kNearDelta 上がった値が kNearReads 回続いたら手がかざされた。
// 上位ビットがすべて立った値（1793〜1799 など）が1回だけ読めることがあるので、1回では数えない。
// kFarDelta まで下がったら離れた。置き物などで kNearStayMs 近いままなら、それを新しい基準にする。
// 動き始めの kWarmupReads 回は測り終わっていないことがあるので、基準にするだけで数えない。
constexpr uint16_t kNearDelta = 80, kFarDelta = 40;  // 何もないときは 0〜10 くらい
constexpr uint32_t kNearStayMs = 10000, kHandCooldownMs = 2000;
constexpr uint8_t kWarmupReads = 5, kNearReads = 2;
struct Proximity {
  uint8_t warmup = kWarmupReads, nearReads = 0;
  bool nearNow = false, firedOnce = false;
  float baseline = 0;
  uint32_t nearSince = 0, firedAt = 0;
};
inline bool proximityUpdate(Proximity& p, uint16_t raw, uint32_t now) {
  if (p.warmup) {
    --p.warmup;
    p.baseline = raw;
    return false;
  }
  if (p.nearNow) {
    if (raw <= p.baseline + kFarDelta) {
      p.nearNow = false;
    } else if (now - p.nearSince >= kNearStayMs) {
      p.nearNow = false;
      p.baseline = raw;
    }
    return false;
  }
  if (raw >= p.baseline + kNearDelta) {
    if (++p.nearReads < kNearReads) return false;  // 基準はそのままで、次の読みを待つ
    p.nearReads = 0;
    p.nearNow = true;
    p.nearSince = now;
    if (p.firedOnce && now - p.firedAt < kHandCooldownMs) return false;
    p.firedOnce = true;
    p.firedAt = now;
    return true;
  }
  p.nearReads = 0;
  p.baseline += (float(raw) - p.baseline) * 0.05f;
  return false;
}

// ---- 部屋の明るさ（照度センサー） -----------------------------------------------
// LTR-553 の2チャンネル（可視+赤外, 赤外）から lux を出す。データシートの式、利得8倍・積分100ms。
// 本体の窓ごしでは部屋の明かりでも数 lux なので、利得を上げて暗いところを細かく測る（上限は約8000 lux）。
constexpr float kAlsGain = 8;
inline float luxFrom(uint16_t ch0, uint16_t ch1) {
  const float sum = float(ch0) + float(ch1);
  if (sum <= 0) return 0;
  const float ratio = ch1 / sum;
  float lux = 0;
  if (ratio < 0.45f) lux = 1.7743f * ch0 + 1.1059f * ch1;
  else if (ratio < 0.64f) lux = std::fmax(0.0f, 4.2785f * ch0 - 1.9548f * ch1);
  else if (ratio < 0.85f) lux = 0.5926f * ch0 + 0.1185f * ch1;
  return lux / kAlsGain;
}
// 暗い（kDarkLux 以下）が kDarkHoldMs、明るい（kBrightLux 以上）が kBrightHoldMs 続いたら変わった。
// 窓ごしの値は部屋の明かりで数 lux、消すとほぼ 0 になる。
// 手で隠したくらいでは暗くならない。起動したときの明るさでは動かない（測り終わるまで待ってから決める）。
constexpr float kDarkLux = 1, kBrightLux = 3;
constexpr uint32_t kDarkHoldMs = 10000, kBrightHoldMs = 3000;
struct Light {
  uint8_t warmup = kWarmupReads;
  int8_t state = -1, candidate = -1;  // -1: まだ決めていない, 0: 暗い, 1: 明るい
  uint32_t since = 0;
};
inline Event lightUpdate(Light& l, float lux, uint32_t now) {
  if (l.warmup) {
    --l.warmup;
    return kEventCount;
  }
  if (l.state < 0) {
    l.state = lux < (kDarkLux + kBrightLux) / 2 ? 0 : 1;
    return kEventCount;
  }
  const int8_t seen = lux <= kDarkLux ? 0 : lux >= kBrightLux ? 1 : -1;
  if (seen < 0 || seen == l.state) {
    l.candidate = -1;
    return kEventCount;
  }
  if (seen != l.candidate) {
    l.candidate = seen;
    l.since = now;
    return kEventCount;
  }
  if (now - l.since < (seen ? kBrightHoldMs : kDarkHoldMs)) return kEventCount;
  l.state = seen;
  l.candidate = -1;
  return seen ? RoomBright : RoomDark;
}
}  // namespace scv_sensor
