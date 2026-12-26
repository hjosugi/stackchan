#include <array>
// feed() など状態を進める呼び出しも assert の中にある。NDEBUG の指定で検査が消えないようにする。
#undef NDEBUG
#include <cassert>
#include "../../../stackchan/voice/StackchanVoice/scv_calibration_policy.h"

using namespace scv_wake;

int main() {
  using scv_mic::Source;
  Source source = Source::Internal;
  assert(scv_mic::parseSource("pdm_b", source) && source == Source::PdmB);
  assert(!scv_mic::parseSource("gpio8", source) && source == Source::PdmB);
  assert(!scv_mic::parseSource(nullptr, source));
  assert(scv_mic::parseSource("internal", source) && source == Source::Internal);
  const uint16_t previous[] = {225, 4, 1500, 6000, 11000, 1};
  const auto v1 = scv_mic::restore(previous, 3);
  assert(v1.source == Source::Internal && v1.gain == 225 && v1.waitStartMs == 4000);
  const auto v2 = scv_mic::restore(previous, 5);
  assert(v2.source == Source::Internal && v2.sensitivity == 4 && v2.silenceMs == 1500 &&
         v2.waitStartMs == 6000 && v2.maxRecordMs == 11000);
  const auto pdm = scv_mic::restore(previous, 6);
  assert(pdm.source == Source::PdmB && !strcmp(scv_mic::sourceName(pdm.source), "pdm_b"));
  assert(!memcmp(&pdm, previous, sizeof(pdm)));
  uint16_t corrupt[] = {225, 4, 1500, 4000, 8000, 9};
  assert(scv_mic::restore(corrupt, 6).source == Source::Internal);
  assert(scv_mic::restore(corrupt, 4).source == Source::Internal);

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
  assert(!s.preview());
  assert(recording[(kPreroll - 4) * kSamples] == 90);
  for (int i = 0; i < 12; ++i) assert(feed(400) == Event::Waiting);
  assert(s.preview());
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

  // At 1.5 s silence, a 160 ms clatter and a later tap used to light up
  // the face and add up to a transcription. Neither should happen.
  s = {};
  settings = {225, 4, 1500, 4000, 8000};
  noise = 30;
  for (int i = 0; i < 5; ++i) {
    assert(feed(i % 2 ? 140 : 330) == (i == 2 ? Event::Started : Event::Waiting));
    assert(!s.preview());
  }
  for (int i = 0; i < 18; ++i) assert(feed(30) == Event::Waiting);
  assert(feed(200) == Event::Waiting);
  assert(!s.confirmed() && !s.preview());
  for (int i = 0; i < 46; ++i) assert(feed(30) == Event::Waiting);
  assert(feed(30) == Event::Discarded);

  // A real call can still start in the same recording after the tap.
  s = {};
  for (int i = 0; i < 3; ++i) feed(200);
  for (int i = 0; i < 20; ++i) feed(30);
  for (int i = 0; i < 6; ++i) {
    assert(feed(i % 2 ? 230 : 120) == Event::Waiting);
    assert(s.preview() == (i == 5));
  }
  for (int i = 0; i < 46; ++i) assert(feed(30) == Event::Waiting);
  assert(feed(30) == Event::Ready);
  settings = {};

  // The first three syllables need not form one unbroken 96 ms sound.
  // Do not count intervening pauses as voice or inflate the room estimate.
  s = {};
  noise = 218;
  for (int i : {650, 218, 580, 218, 218}) assert(feed(i) == Event::Waiting);
  assert(feed(613) == Event::Started);
  assert(s.voiced == 3 && noise == 218);
  for (int i : {405, 220, 430, 218, 410}) assert(feed(i) == Event::Waiting);
  assert(s.voiced == 6 && s.preview());
  for (int i = 0; i < 31; ++i) assert(feed(218) == Event::Waiting);
  assert(feed(218) == Event::Ready);

  s = {};
  for (int n = 0; n < 20; ++n) {
    assert(feed(720) == Event::Waiting);
    for (int i = 0; i < 3; ++i) assert(feed(218) == Event::Waiting);
  }
  settings.sensitivity = 5;
  for (int i = 0; i < 100; ++i) assert(feed(218) == Event::Waiting);

  // Only PORT.B at maximum sensitivity has a lower minimum in a quiet room.
  for (int sensitivity = 1; sensitivity < 5; ++sensitivity)
    assert(scv_mic::speechStart(sensitivity, 8, Source::PdmB) == scv_mic::speechStart(sensitivity, 8));
  assert(scv_mic::speechStart(5, 8, Source::Internal) == 66);
  assert(scv_mic::speechStart(5, 8, Source::PdmB) == 24);
  assert(scv_mic::speechStart(5, 16, Source::PdmB) == 40);
  for (int room = 27; room <= 500; ++room)
    assert(scv_mic::speechStart(5, room, Source::PdmB) == scv_mic::speechStart(5, room));
  settings = {225, 5, 1500, 4000, 8000, Source::PdmB};
  // Only one frame of this call crosses the old floor of 66.
  s = {};
  noise = 8;
  for (int i = 0; i < 30; ++i) assert(feed(8) == Event::Waiting);
  for (int level : {30, 10, 42, 10, 11}) assert(feed(level) == Event::Waiting);
  assert(feed(37) == Event::Started);
  for (int level : {19, 61, 22, 73, 33, 48}) assert(feed(level) == Event::Waiting);
  assert(s.confirmed() && s.preview());
  for (int i = 0; i < 46; ++i) assert(feed(8) == Event::Waiting);
  assert(feed(8) == Event::Ready);
  // Neither a short isolated knock nor a soft constant hum should be sent.
  for (int length : {5, 24}) {
    s = {};
    noise = 8;
    for (int i = 0; i < length; ++i) {
      assert(feed(length == 5 && i % 2 ? 55 : 31) == (i == 2 ? Event::Started : Event::Waiting));
      assert(!s.preview() && !s.confirmed());
    }
    for (int i = 0; i < 46; ++i) assert(feed(8) == Event::Waiting);
    assert(feed(8) == Event::Discarded);
  }
  s = {};
  noise = 8;
  for (int i = 0; i < 3; ++i) feed(36);
  for (int i = 0; i < SteadySound::kWindow - 1; ++i) assert(feed(36) == Event::Waiting);
  assert(feed(36) == Event::Noise && noise == 36);
  s = {};
  for (int i = 0; i < 100; ++i) assert(feed(36) == Event::Waiting);

  // The same quiet phrase is found at level 5 in the on-device microphone test.
  recording.fill(8);
  for (int i = 0; i < 16; ++i)
    std::fill_n(recording.begin() + kRate + i * kSamples, kSamples, i % 2 ? 52 : 30);
  const auto pdmTrial = scv_calibration::compare(recording.data(), recording.size(), 8, settings);
  assert(pdmTrial.sensitivity == 5 && pdmTrial.detected == 16);
  settings.source = Source::Internal;
  assert(!scv_calibration::compare(recording.data(), recording.size(), 8, settings).detected);
  settings = {};
  noise = 20;

  // A fan switched on after a quiet stretch must not trigger repeated uploads.
  s = {};
  settings.sensitivity = 4;
  noise = 31;
  for (int i = 0; i < 3; ++i) assert(feed(330) == (i == 2 ? Event::Started : Event::Waiting));
  for (int i = 0; i < SteadySound::kWindow - 1; ++i) {
    assert(feed(i % 2 ? 320 : 340) == Event::Waiting);
    assert(!s.preview());
  }
  assert(feed(320) == Event::Noise);
  assert(noise == 330 && !s.confirmed());
  s = {};
  for (int i = 0; i < 500; ++i) assert(feed(340) == Event::Waiting);
  for (int i = 0; i < 10; ++i) assert(feed(900) == (i == 2 ? Event::Started : Event::Waiting));
  const auto lastWord = s.captured;
  assert(feed(330) == Event::Waiting);
  for (int i = 0; i < SteadySound::kWindow - 1; ++i) assert(feed(620) == Event::Waiting);
  assert(feed(620) == Event::Ready);
  assert(s.voiced == 10 && s.voicedEnd == lastWord);
  assert(s.spoken() == lastWord + kRate * scv_mic::kSpeechTailMs / 1000);

  // A fan with occasional single-frame dips below the old room level
  // should settle once, without sending a full recording on every pass.
  s = {};
  noise = 30;
  int rejected = 0;
  for (int i = 0; i < 600; ++i) {
    const auto event = feed(i % 20 == 15 ? 28 : (i % 2 ? 135 : 145));
    assert(!s.preview() && event != Event::Ready);
    if (event == Event::Noise) {
      ++rejected;
      s = {};
    }
  }
  assert(rejected == 1 && !s.capturing());

  // A strong syllable followed by much quieter audio can have a small
  // average change over 40 frames. Don't erase it across an isolated dip.
  s = {};
  noise = 30;
  for (int i = 0; i < 3; ++i) feed(160);
  for (int i = 0; i < SteadySound::kWindow + 1; ++i) {
    const int level = i == 12 ? 28 : (i < 4 ? 300 : 90);
    assert(feed(level) == Event::Waiting);
  }
  assert(s.confirmed() && s.preview());
  for (int i = 0; i < 31; ++i) assert(feed(30) == Event::Waiting);
  assert(feed(30) == Event::Ready);

  // Separate knocks do not qualify, even if the following fan briefly
  // supplies enough voiced frames before the steady tail is trimmed.
  s = {};
  noise = 30;
  for (int i = 0; i < 3; ++i) feed(160);
  for (int i = 0; i < 2; ++i) {
    for (int j = 0; j < 18; ++j) feed(30);
    for (int j = 0; j < 3; ++j) feed(160);
  }
  assert(s.voiced == 9 && !s.confirmed());
  for (int i = 0; i < 3; ++i) feed(30);
  for (int i = 0; i < SteadySound::kWindow - 1; ++i) assert(feed(160) == Event::Waiting);
  assert(s.confirmed());
  assert(feed(160) == Event::Noise);
  assert(!s.confirmed() && s.voiced == 9);

  // Background crossing the continuation threshold used to restart the
  // steady-sound window indefinitely, resulting in a full eight-second upload.
  s = {};
  noise = 392;
  assert(scv_mic::speechStart(4, noise) == 588);
  for (int i = 0; i < 3; ++i) assert(feed(599) == (i == 2 ? Event::Started : Event::Waiting));
  const int16_t risingFan[] = {600, 519, 555, 610, 678, 811, 730, 645};
  for (int i = 0; i < SteadySound::kWindow; ++i)
    assert(feed(risingFan[i % 8]) == (i + 1 == SteadySound::kWindow ? Event::Noise : Event::Waiting));
  assert(noise > 600 && s.voiced == 3);
  s = {};
  for (int i = 0; i < 250; ++i) assert(feed(risingFan[i % 8]) == Event::Waiting);

  // A continuous utterance with changing volume still runs to the configured limit.
  s = {};
  noise = 20;
  settings = {};
  settings.maxRecordMs = 4000;
  const int chunks = 4 * kRate / kSamples;
  for (int i = 0; i < chunks - 1; ++i)
    assert(feed(i % 2 ? 450 : 900) == (i == 2 ? Event::Started : Event::Waiting));
  assert(feed(900) == Event::Ready);
  assert(s.spoken() == 4 * kRate);

  // Replay identical PCM at all five levels without touching the original.
  using scv_calibration::matches;
  assert(matches("すたっく ちゃん、おはよう", "すたっくちゃん"));
  assert(matches("stack chan, おはよう", "すたっくちゃん"));
  assert(matches("stack ちゃん、おはよう", "すたっくちゃん"));
  assert(matches("すたっくchan おはよう", "すたっくちゃん"));
  assert(!matches("すたっくchan おはよう", "みどり"));
  assert(!matches("ちゃん、おはよう", "すたっくちゃん"));
  assert(scv_voice::callPrefixBytes("はい、stackちゃん、おはよう", "すたっくちゃん") == strlen("はい、stackちゃん"));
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
  // Calibration must not accept sparse sounds at the end of its buffer.
  std::fill_n(recording.end() - 26 * kSamples, 3 * kSamples, 1200);
  std::fill_n(recording.end() - 3 * kSamples, 3 * kSamples, 1200);
  assert(compareRoom().sensitivity == 0);
  recording.fill(20);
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
