#pragma once
#include <cmath>
#include <cstring>
#include "scv_mic_policy.h"

namespace scv_wake {
// WakeNet9 の有無にかかわらず、16 kHz の音を同じ 32 ms 単位で切り出す。
constexpr int kRate = 16000, kSamples = 512, kChunkMs = kSamples * 1000 / kRate;
constexpr int kPreroll = 12;  // 約0.4秒。言い始めの「ス」を残す
constexpr int kStartChunks = 3, kStartWindow = 6, kMinChunks = 6;
// 先頭は短い音でも先読みから残す。離れた物音を無音待ちの間ずっと足し続けない。
constexpr int kVoiceWindow = 16;  // 512 ms の中に有声 192 ms
constexpr size_t kMicBytes = 8 * 1024;  // 実測 8,376 バイト。確保済みの分は切り下げて見積もる
constexpr size_t kWakeBytes = 26 * 1024;  // モデル・マイクと Wi-Fi のための余裕

// 録音中のマイクの分を二重に見積もらない。音声を切り出している間は読み込みで録音を遅らせない。
inline bool canLoad(size_t available, bool listening, bool speech) {
  return !speech && available >= (listening ? kWakeBytes - kMicBytes : kWakeBytes);
}

enum class Event { Waiting, Started, Discarded, Noise, Ready };

// 周囲が急に大きくなると、録音前の雑音の推定値が低いままになり、毎回上限まで録音してしまう。
// 雑音より大きな音が1.28秒続き、隣り合う塊の変化が平均音量の2割以下なら、新しい環境音とみなす。
// 声の閾値を少し下回る塊も含める（実機では周囲392、閾値588に対して519〜811の音が続いた）。
struct SteadySound {
  static constexpr int kWindow = 40;
  int count = 0, priorVoiced = 0;
  int dips = 0;
  bool dipped = false;
  uint32_t sum = 0, change = 0, last = 0, peak = 0;
  size_t priorEnd = 0;

  bool note(uint32_t level, int voiced, size_t voicedEnd, float& noise) {
    // 1塊だけ周囲の音量を下回っても、直後に元の音量に戻れば同じ一定音。
    // 連続した無音や、別の音の始まりをまたいで前の言葉まで消さない。
    if (level <= noise) {
      if (count && !dipped && dips < 2) {
        dipped = true;
        ++dips;
      } else {
        *this = {};
      }
      return false;
    }
    if (dipped) {
      dipped = false;
      if (level * 5 < last * 4 || level * 5 > last * 6) *this = {};
    }
    if (!count) {
      priorEnd = voicedEnd;
      priorVoiced = voiced;
    } else {
      change += std::max(level, last) - std::min(level, last);
    }
    last = level;
    peak = std::max(peak, level);
    sum += level;
    if (++count < kWindow) return false;
    // 一瞬の谷をまたぐときは、音節の山まで一定音に含めない。谷がない場合は従来の判定を保つ。
    if (sum >= noise * 1.25f * kWindow && (!dips || peak * 2 * kWindow <= 3 * sum) &&
        change * 5 * kWindow <= sum * (kWindow - 1)) {
      noise = float(sum) / kWindow;
      return true;
    }
    *this = {};
    return false;
  }
};

struct Speech {
  SteadySound steady;
  int head = 0, filled = 0, voiced = 0;
  unsigned onset = 0;  // 開始前は直近6塊、開始後は直近16塊の有声位置。
  size_t captured = 0, voicedEnd = 0, confirmedAt = 0;
  uint32_t silentMs = 0, loudest = 0, quietest = 0, level = 0, start = 0;

  bool capturing() const { return voiced != 0; }
  // 末尾の一定音を切り戻したときは、その音で初めて成立した判定も取り消す。
  bool confirmed() const { return confirmedAt && confirmedAt <= voicedEnd; }
  // ファンのような一定音を調べている間は画面やランプを起こさない。
  bool varied() const { return loudest * 2 >= quietest * 3; }
  bool preview() const { return confirmed() && varied(); }

  // preroll と録音先は PSRAM。録音待ちに期限を設けず、話し始めてから録音時間を数える。
  Event note(const int16_t* chunk, int16_t* preroll, int16_t* recording, size_t capacity,
             const scv_mic::Settings& settings, float& noise, bool forced = false) {
    const size_t limit = std::min(capacity, size_t(settings.maxRecordMs) * kRate / 1000);
    if (limit < kPreroll * kSamples) return Event::Discarded;
    uint64_t squares = 0;
    for (int i = 0; i < kSamples; ++i) squares += uint64_t(int32_t(chunk[i]) * chunk[i]);
    level = uint32_t(std::sqrt(double(squares) / kSamples));
    start = scv_mic::speechStart(settings.sensitivity, noise, settings.source);
    const bool speech = forced || level > (capturing() ? scv_mic::speechContinue(start, noise) : start);
    constexpr size_t bytes = kSamples * sizeof(int16_t);
    if (!capturing()) {
      // 感度を比べるときは音をコピーせず、検出範囲だけを求める。
      if (preroll) memcpy(preroll + head * kSamples, chunk, bytes);
      head = (head + 1) % kPreroll;
      if (filled < kPreroll) ++filled;
      onset = ((onset << 1) | unsigned(speech)) & ((1u << kStartWindow) - 1);
      if (!speech) noise = scv_mic::nextNoiseFloor(noise, level);
      if (__builtin_popcount(onset) < kStartChunks) return Event::Waiting;
      for (int i = 0; recording && i < filled; ++i) {
        const int index = (head - filled + i + kPreroll) % kPreroll;
        memcpy(recording + i * kSamples, preroll + index * kSamples, bytes);
      }
      voiced = kStartChunks;  // 間の無音は有声時間に足さない
      voicedEnd = captured = filled * kSamples;
      loudest = quietest = level;
      return Event::Started;
    }
    if (captured + kSamples <= limit) {
      if (recording) memcpy(recording + captured, chunk, bytes);
      captured += kSamples;
      if (!forced && steady.note(level, voiced, voicedEnd, noise)) {
        // 先に話した部分があれば残す。一定音だけなら送信せず、すぐ次の呼びかけを待つ。
        voiced = steady.priorVoiced;
        voicedEnd = steady.priorEnd;
        return confirmed() ? Event::Ready : Event::Noise;
      }
      onset = ((onset << 1) | unsigned(speech)) & ((1u << kVoiceWindow) - 1);
      if (speech) {
        ++voiced;
        voicedEnd = captured;
        silentMs = 0;
        loudest = std::max(loudest, level);
        quietest = std::min(quietest, level);
        // PDM の下限を下げて初めて拾う弱い音は、短時間の一定音も送らない。
        const bool soft = !forced && settings.source == scv_mic::Source::PdmB && settings.sensitivity == 5 &&
                          loudest <= uint32_t(scv_mic::threshold(settings.sensitivity)) / 3;
        if (!confirmedAt && __builtin_popcount(onset) >= kMinChunks && (!soft || varied())) confirmedAt = captured;
      } else {
        silentMs += kChunkMs;
      }
      if (silentMs < settings.silenceMs && captured + kSamples <= limit) return Event::Waiting;
    }
    return confirmed() ? Event::Ready : Event::Discarded;
  }

  size_t spoken() const { return scv_mic::spokenSamples(captured, voicedEnd, kRate); }
};
}  // namespace scv_wake
