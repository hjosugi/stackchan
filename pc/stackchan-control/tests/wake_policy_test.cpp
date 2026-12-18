#include <array>
#include <cassert>
#include "../../../stackchan/voice/StackchanVoice/scv_wake_policy.h"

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
}
