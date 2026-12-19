#pragma once
#include <cmath>
#include <cstring>
#include "scv_mic_policy.h"

namespace scv_wake {
// WakeNet9 の有無にかかわらず、16 kHz の音を同じ 32 ms 単位で切り出す。
constexpr int kRate = 16000, kSamples = 512, kChunkMs = kSamples * 1000 / kRate;
constexpr int kPreroll = 12;  // 約0.4秒。言い始めの「ス」を残す
constexpr int kStartChunks = 3, kMinChunks = 6;  // 約0.1秒で開始、約0.2秒未満の物音は送らない
constexpr size_t kMicBytes = 8 * 1024;  // 実測 8,376 バイト。確保済みの分は切り下げて見積もる
constexpr size_t kWakeBytes = 26 * 1024;  // モデル・マイクと Wi-Fi のための余裕

// 録音中のマイクの分を二重に見積もらない。音声を切り出している間は読み込みで録音を遅らせない。
inline bool canLoad(size_t available, bool listening, bool speech) {
  return !speech && available >= (listening ? kWakeBytes - kMicBytes : kWakeBytes);
}

enum class Event { Waiting, Started, Discarded, Ready };

struct Speech {
  int head = 0, filled = 0, loud = 0, voiced = 0;
  size_t captured = 0, voicedEnd = 0;
  uint32_t silentMs = 0, loudest = 0;

  bool capturing() const { return voiced != 0; }

  // preroll と録音先は PSRAM。録音待ちに期限を設けず、話し始めてから録音時間を数える。
  Event note(const int16_t* chunk, int16_t* preroll, int16_t* recording, size_t capacity,
             const scv_mic::Settings& settings, float& noise, bool forced = false) {
    const size_t limit = std::min(capacity, size_t(settings.maxRecordMs) * kRate / 1000);
    if (limit < kPreroll * kSamples) return Event::Discarded;
    uint64_t squares = 0;
    for (int i = 0; i < kSamples; ++i) squares += uint64_t(int32_t(chunk[i]) * chunk[i]);
    const uint32_t level = uint32_t(std::sqrt(double(squares) / kSamples));
    const uint32_t start = scv_mic::speechStart(settings.sensitivity, noise);
    const bool speech = forced || level > (capturing() ? scv_mic::speechContinue(start, noise) : start);
    constexpr size_t bytes = kSamples * sizeof(int16_t);
    if (!capturing()) {
      // 感度を比べるときは音をコピーせず、検出範囲だけを求める。
      if (preroll) memcpy(preroll + head * kSamples, chunk, bytes);
      head = (head + 1) % kPreroll;
      if (filled < kPreroll) ++filled;
      noise = scv_mic::nextNoiseFloor(noise, level);
      loud = speech ? loud + 1 : 0;
      if (loud < kStartChunks) return Event::Waiting;
      for (int i = 0; recording && i < filled; ++i) {
        const int index = (head - filled + i + kPreroll) % kPreroll;
        memcpy(recording + i * kSamples, preroll + index * kSamples, bytes);
      }
      voiced = loud;
      voicedEnd = captured = filled * kSamples;
      loudest = level;
      return Event::Started;
    }
    if (captured + kSamples <= limit) {
      if (recording) memcpy(recording + captured, chunk, bytes);
      captured += kSamples;
      if (speech) {
        ++voiced;
        voicedEnd = captured;
        silentMs = 0;
        loudest = std::max(loudest, level);
      } else {
        silentMs += kChunkMs;
      }
      if (silentMs < settings.silenceMs && captured + kSamples <= limit) return Event::Waiting;
    }
    return voiced >= kMinChunks ? Event::Ready : Event::Discarded;
  }

  size_t spoken() const { return scv_mic::spokenSamples(captured, voicedEnd, kRate); }
};
}  // namespace scv_wake
