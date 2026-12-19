#include <array>
// feed() など状態を進める呼び出しも assert の中にある。NDEBUG の指定で検査が消えないようにする。
#undef NDEBUG
#include <cassert>
#include "../../../stackchan/voice/StackchanVoice/scv_calibration_policy.h"

using namespace scv_wake;

int main() {
  // The affected K151 had 23,696 bytes free at boot. Keep listening without
  // WakeNet there. Retry without charging for a running microphone twice.
  assert(!canLoad(23696, false, false));
  assert(!canLoad(23696 - kMicBytes, true, false));
  assert(canLoad(kWakeBytes, false, false));
  assert(canLoad(kWakeBytes - kMicBytes, true, false));
  assert(!canLoad(kWakeBytes - kMicBytes - 1, true, false));
  assert(!canLoad(kWakeBytes, true, true));

  std::array<int16_t, kSamples> chunk{};
  std::array<int16_t, kSamples * kPreroll> preroll{};
  std::array<int16_t, 8 * kRate> recording{};
  float noise = 100;
  scv_mic::Settings settings;
  Speech s;
  auto feed = [&](int16_t level) {
    chunk.fill(level);
    return s.note(chunk.data(), preroll.data(), recording.data(), recording.size(), settings, noise);
  };
  // A quiet onset just before the old 4 s restart must survive in the
  // pre-roll. Crossing the wait timeout must not discard the rest of the name.
  for (int i = 0; i < 124; ++i) assert(feed(20) == Event::Waiting);
  assert(feed(90) == Event::Waiting);
  assert(feed(600) == Event::Waiting);
  assert(feed(600) == Event::Waiting);
  assert(feed(600) == Event::Started);
  assert(recording[(kPreroll - 4) * kSamples] == 90);
  for (int i = 0; i < 12; ++i) assert(feed(400) == Event::Waiting);
  const auto end = s.captured;
  for (int i = 0; i < 31; ++i) assert(feed(10) == Event::Waiting);
  assert(feed(10) == Event::Ready);
  assert(s.spoken() == end + kRate * scv_mic::kSpeechTailMs / 1000);

  // No waiting deadline, and a short knock still must not be sent.
  s = {};
  for (int i = 0; i < 1000; ++i) assert(feed(20) == Event::Waiting);
  for (int i = 0; i < 3; ++i) assert(feed(800) == (i == 2 ? Event::Started : Event::Waiting));
  for (int i = 0; i < 31; ++i) assert(feed(20) == Event::Waiting);
  assert(feed(20) == Event::Discarded);

  // A continuous utterance ends exactly at the configured limit.
  s = {};
  settings.maxRecordMs = 4000;
  const int chunks = 4 * kRate / kSamples;
  for (int i = 0; i < chunks - 1; ++i)
    assert(feed(900) == (i == 2 ? Event::Started : Event::Waiting));
  assert(feed(900) == Event::Ready);
  assert(s.spoken() == 4 * kRate);

  // Replay identical PCM at all five levels without touching the original.
  using scv_calibration::matches;
  assert(matches("すたっく ちゃん、おはよう", "すたっくちゃん"));
  assert(matches("stack chan, おはよう", "すたっくちゃん"));
  assert(matches("みどりおはよう", "みどり"));
  assert(!matches("すたっくちゃん", "すたっくちゃん"));
  assert(!matches("すたっくちゃん、おはよう", "みどり"));
  assert(!matches("みどり、おはようございます", "みどり"));
  assert(!matches("おはよう", "みどり"));
  assert(!matches("ねえ、みどり、おはよう", "みどり"));
  using scv_calibration::compare;
  settings = {};
  recording.fill(20);
  auto compareRoom = [&] { return compare(recording.data(), recording.size(), 20, settings); };
  assert(compareRoom().sensitivity == 0);
  auto start = recording.begin() + kRate;
  std::fill_n(start, 3 * kSamples, 3000);
  assert(compareRoom().sensitivity == 0);  // a knock
  std::fill_n(start, kRate, 150);
  const auto quiet = compareRoom();
  assert(quiet.sensitivity == 4 && quiet.detected == 24);
  assert(quiet.chosen.offset < kRate && quiet.chosen.offset + quiet.chosen.length >= 2 * kRate);
  assert(recording[kRate] == 150);
  std::fill_n(start, kRate, 1200);
  assert(compareRoom().sensitivity == 1 && compareRoom().detected == 31);
  assert(!compare(recording.data(), recording.size(), 900, settings).sensitivity);
  // A loud last syllable alone must not win over the whole phrase.
  std::fill_n(start, kRate * 3 / 4, 150);
  assert(compareRoom().sensitivity == 4);
  recording.fill(20);
  std::fill_n(recording.end() - kRate, kRate, 150);
  const auto late = compareRoom();
  assert(late.sensitivity == 4 && late.chosen.offset + late.chosen.length <= recording.size());
}
