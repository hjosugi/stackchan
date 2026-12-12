#pragma once
#include <esp_heap_caps.h>
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "model_path.h"

namespace {

// ---- 呼びかけ（「ハイ、スタックチャン」） -----------------------------------
// esp-sr の WakeNet9 が本体の中で聞き取る。呼びかけまでの声はどこにも送らない。
// model 領域にモデルが無いときは、0.5 までと同じく文字起こしで呼び名を探す。
//
// 内部RAMは Wi-Fi・BLE・画面などで残り30 KB ほどしかない。聞き続ける間はモデルが約7 KB、マイクが約9 KB 使い、
// そのままでは HTTPS の送受信に内部RAMが足りない（0.7.0 では録音待ちで loop が止まり、Wi-Fi も落ちた）。
// そこで HTTPS の前にマイクを止めてモデルを手放し、次に聞くときに読み直す。
constexpr size_t kWakeWordInternalBytes = 26 * 1024;  // 読み込む前に要る内部RAM（モデル・マイク・余裕）
// 1回の録音に WakeNet の塊（32 ms）をいくつ入れるか。detect が時々80 ms ほどかかるので、2段のキューで
// 128 ms 分を先に積み、待たされても音を落とさない（32 ms ずつでは5秒に2〜6回途切れた）。
constexpr int kWakeRecordChunks = 2;

struct WakeWord {
  srmodel_list_t* models = nullptr;
  char* name = nullptr;
  const esp_wn_iface_t* iface = nullptr;
  model_iface_data_t* model = nullptr;    // 手放している間は nullptr
  int16_t* ring[2] = {nullptr, nullptr};  // M5Unified の2段の録音キューに交互に渡す（左右2ch、kWakeRecordChunks 塊）
  int16_t* work = nullptr;   // WakeNet に渡す音（mono、増幅後、kWakeRecordChunks 塊）
  int16_t* voice = nullptr;  // 話し声の切り出しに渡す音（mono、マイク設定の増幅だけ、kWakeRecordChunks 塊）
  int samples = 0, next = 0;
  int settle = 0;     // 聞き直した直後に結果を使わない残りの塊数
  int speechSettle = 0;  // マイクの立ち上がりを話し声の切り出しに使わない残りの塊数
  uint32_t hits = 0;  // 起動してから呼ばれた回数（誤反応の確認用）
  bool tried = false, usable = false, queued = false;
  bool fed = false;   // 最初の detect（esp-sr はここで内部の列を作る）を済ませたか
  uint8_t channel = 0;  // WakeNet に渡す音: 0=左右の平均, 1=左, 2=右（調べ用にシリアルから変えられる）
  uint16_t boost = 1;   // WakeNet に渡す前の増幅（倍）
} wakeWord;

constexpr int kPrerollChunks = 12;     // 声の前に残す塊（約0.4秒）。言い始めの「ス」を落とさない
constexpr int kSpeechStartChunks = 3;  // 続けて大きい塊がこれだけあれば話し始め（約0.1秒）
constexpr int kSpeechMinChunks = 6;    // 声の塊がこれより少なければ物音として送らない（約0.2秒。物を置く音は0.1秒以下）

float micNoiseFloor = 100.0f;  // 部屋の雑音（塊の RMS）。話していない間の音で更新する

struct WakeSpeech {
  int16_t* preroll = nullptr;  // 直前の音（mono、マイク設定の増幅後）の輪
  int head = 0, filled = 0, loud = 0, voiced = 0;
  bool capturing = false;
  size_t captured = 0;   // recBuffer に貯めたサンプル数
  size_t voicedEnd = 0;  // 最後に声と数えた塊の終わり（送るときはここから少しだけ残す）
  uint32_t silentMs = 0, loudest = 0;
  int forced = 0;  // 調べ用: この塊数は声として扱う（シリアルの「wake send」）
  String speaker;
} wakeSpeech;

// WakeNet に渡した音の様子。反応しないときに、音の大きさ・途切れ・処理時間を状態と記録から確かめる。
struct WakeAudio {
  uint32_t ms = 0;            // 集計した長さ
  uint32_t chunks = 0;        // WakeNet に渡した塊
  uint32_t gaps = 0;          // 2つの録音枠が両方とも終わっていた回数（音が途切れた）
  uint32_t clipped = 0;       // 振り切れたサンプル
  uint32_t detectUsMax = 0;   // detect の最長時間
  uint32_t rmsMax = 0, rmsMin = UINT32_MAX, peak = 0;
  uint32_t leftMax = 0, rightMax = 0, diffMax = 0;  // 左右それぞれと差の RMS の最大
  int32_t dc = 0;             // 最後の塊の平均（直流のずれ）
};
constexpr uint32_t kWakeAudioWindowMs = 5000;
WakeAudio wakeAudioNow, wakeAudioLast;
uint32_t wakeAudioSince = 0;

uint32_t rmsOf(uint64_t squares, int samples) { return uint32_t(sqrt(double(squares) / samples)); }

// 左右2chの塊から、左・右・差の大きさを記録する。
void wakeAudioNoteStereo(const int16_t* stereo, int samples) {
  uint64_t l = 0, r = 0, d = 0;
  for (int i = 0; i < samples; ++i) {
    const int32_t a = stereo[2 * i], b = stereo[2 * i + 1], diff = (a - b) / 2;
    l += uint64_t(a * a);
    r += uint64_t(b * b);
    d += uint64_t(diff * diff);
  }
  auto& w = wakeAudioNow;
  w.leftMax = std::max(w.leftMax, rmsOf(l, samples));
  w.rightMax = std::max(w.rightMax, rmsOf(r, samples));
  w.diffMax = std::max(w.diffMax, rmsOf(d, samples));
}

void wakeAudioNote(const int16_t* pcm, int samples, uint32_t detectUs) {
  int64_t sum = 0;
  uint64_t squares = 0;
  uint32_t peak = 0;
  for (int i = 0; i < samples; ++i) {
    const int32_t v = pcm[i];
    sum += v;
    squares += static_cast<uint64_t>(v * v);
    const uint32_t a = v < 0 ? -v : v;
    if (a > peak) peak = a;
    if (a >= 32767) ++wakeAudioNow.clipped;
  }
  const double mean = double(sum) / samples;
  const double var = double(squares) / samples - mean * mean;
  const uint32_t rms = var > 0 ? uint32_t(sqrt(var)) : 0;
  auto& a = wakeAudioNow;
  ++a.chunks;
  a.dc = int32_t(mean);
  if (rms > a.rmsMax) a.rmsMax = rms;
  if (rms < a.rmsMin) a.rmsMin = rms;
  if (peak > a.peak) a.peak = peak;
  if (detectUs > a.detectUsMax) a.detectUsMax = detectUs;
  const uint32_t now = millis();
  if (!wakeAudioSince) wakeAudioSince = now;
  if (now - wakeAudioSince < kWakeAudioWindowMs) return;
  a.ms = now - wakeAudioSince;
  wakeAudioLast = a;
  Serial.printf("SCV_WAKE audio ms=%lu chunks=%lu rms=%lu..%lu peak=%lu dc=%ld clip=%lu gaps=%lu detect_us=%lu "
                "left=%lu right=%lu diff=%lu ch=%u boost=%u\n",
                (unsigned long)a.ms, (unsigned long)a.chunks, (unsigned long)a.rmsMin, (unsigned long)a.rmsMax,
                (unsigned long)a.peak, (long)a.dc, (unsigned long)a.clipped, (unsigned long)a.gaps,
                (unsigned long)a.detectUsMax, (unsigned long)a.leftMax, (unsigned long)a.rightMax,
                (unsigned long)a.diffMax, unsigned(wakeWord.channel), unsigned(wakeWord.boost));
  wakeAudioNow = WakeAudio{};
  wakeAudioSince = now;
}

// esp-sr の小さな確保（既定では4 KB 以下は内部RAM）を、モデルの作成と最初の detect の間だけ外部RAMへ回す。
struct PreferPsram {
  PreferPsram() { heap_caps_malloc_extmem_enable(16); }
  ~PreferPsram() { heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL); }
};

size_t internalFree() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }

void wakeWordHeapLog(const char* when) {
  Serial.printf("SCV_WAKE %s internal=%u largest=%u psram=%u\n", when, unsigned(internalFree()),
                unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
}

// モデルを読み込む。内部RAMが足りなければ読まずに false。
bool wakeWordLoad() {
  if (wakeWord.model) return true;
  if (internalFree() < kWakeWordInternalBytes) return false;
  const uint32_t started = millis();
  {
    PreferPsram psram;
    wakeWord.model = wakeWord.iface->create(wakeWord.name, DET_MODE_90);
  }
  wakeWord.fed = false;
  Serial.printf("SCV_WAKE load ms=%lu\n", static_cast<unsigned long>(millis() - started));
  wakeWordHeapLog("loaded");
  return wakeWord.model != nullptr;
}

// 本体で呼びかけを聞けるか。初回だけモデルを探して確かめる。聞けなければ文字起こしで呼び名を探す。
// モデルが無い・使えないときは再起動まで試さない（毎回の初期化で会話を止めない）。
// 内部RAMが一時的に足りずに読めないだけなら、次の loop でまた試す（一度の不足で文字起こしに切り替えたままにしない）。
bool wakeWordReady() {
  if (wakeWord.usable) return true;
  if (wakeWord.tried) return false;
  if (!wakeWord.iface) {
    wakeWordHeapLog("before");
    wakeWord.models = esp_srmodel_init("model");
    wakeWord.name = wakeWord.models ? esp_srmodel_filter(wakeWord.models, ESP_WN_PREFIX, "histackchan") : nullptr;
    wakeWord.iface = wakeWord.name ? esp_wn_handle_from_name(wakeWord.name) : nullptr;
    if (!wakeWord.iface) {
      wakeWord.tried = true;
      return false;
    }
  }
  if (!wakeWordLoad()) return false;
  wakeWord.tried = true;
  const int samples = wakeWord.iface->get_samp_chunksize(wakeWord.model);
  if (wakeWord.iface->get_samp_rate(wakeWord.model) != int(kSampleRate) ||
      wakeWord.iface->get_channel_num(wakeWord.model) != 1 || samples <= 0)
    return false;  // esp-sr の destroy は確かめていないので、使えないモデルはそのまま置いておく
  const size_t frames = size_t(kWakeRecordChunks) * samples;
  for (auto& buffer : wakeWord.ring)
    buffer = static_cast<int16_t*>(heap_caps_malloc(2 * frames * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  wakeWord.work = static_cast<int16_t*>(heap_caps_malloc(frames * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  wakeWord.voice = static_cast<int16_t*>(heap_caps_malloc(frames * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  wakeSpeech.preroll = static_cast<int16_t*>(
      heap_caps_malloc(kPrerollChunks * samples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!wakeWord.ring[0] || !wakeWord.ring[1] || !wakeWord.work || !wakeWord.voice || !wakeSpeech.preroll) return false;
  wakeWord.samples = samples;
  wakeWord.usable = true;
  return true;
}

const char* wakeWordState() {
  if (!scv_features::has(scv_features::LiveVoice)) return "none";
  if (wakeWord.usable) return "device";  // 本体で聞き取る
  return wakeWord.tried ? "transcription" : "idle";
}

// 録音キューを空にする。ほかの録音（質問の録音）に切り替える前に呼ぶ。
void wakeWordPause() {
  if (!wakeWord.queued) return;
  while (M5.Mic.isRecording()) delay(1);
  wakeWord.queued = false;
}

// マイクを止め、モデルを手放して内部RAMを空ける。HTTPS の前に呼ぶ。次の wakeWordListen で読み直す。
// 送受信の間は loop がここに戻らないので、手放しても聞き逃す時間は変わらない。
// 話し声を切り出した後は録音キューだけ止めてマイクは動いたままなので、キューの有無にかかわらず止める
// （止めないとマイクが約9 KB を持ったまま送り、内部RAMが13 KB しか残らず HTTPS が失敗した）。
// HTTPS はすべて loop から呼ぶので、ほかの録音の途中で止めることはない。
void wakeWordRelease() {
  wakeWordPause();
  if (M5.Mic.isRunning()) M5.Mic.end();
  if (wakeWord.model) {
    wakeWord.iface->destroy(wakeWord.model);
    wakeWord.model = nullptr;
    wakeWordHeapLog("released");
  }
}

// 調べ用: シリアルから「wake ch=1 boost=4」で WakeNet に渡す音を変える（再起動で元に戻る）。
// 「wake send」「wake send=4」は1秒・4秒話したことにする。
void wakeWordSerialTick() {
  static char line[48];
  static size_t len = 0;
  while (Serial.available() > 0) {
    const int c = Serial.read();
    if (c != '\n' && c != '\r') {
      if (len + 1 < sizeof(line)) line[len++] = char(c);
      continue;
    }
    line[len] = 0;
    unsigned ch = wakeWord.channel, boost = wakeWord.boost;
    unsigned seconds = 1;
    if (len && wakeWord.samples > 0 &&
        (strcmp(line, "wake send") == 0 || (sscanf(line, "wake send=%u", &seconds) == 1 && seconds >= 1 && seconds <= 8))) {
      // N秒話したことにして、切り出しから送信・聞き直しまでを通す
      wakeSpeech.forced = int(seconds * kSampleRate) / wakeWord.samples;
      Serial.printf("SCV_WAKE set send=%u\n", seconds);
    } else if (len && strcmp(line, "wake dump") == 0 && recBuffer && lastSentSamples && !wakeSpeech.capturing) {
      // 最後に送った録音（16kHz mono）を base64 で USB シリアルへ出す。聞き取れない原因が音か認識かを分ける
      Serial.printf("SCV_DUMP begin samples=%u rate=%u\n", unsigned(lastSentSamples), unsigned(kSampleRate));
      const uint8_t* bytes = reinterpret_cast<const uint8_t*>(recBuffer);
      const size_t total = lastSentSamples * sizeof(int16_t);
      char text[1025];
      for (size_t at = 0; at < total; at += 768) {
        size_t written = 0;
        mbedtls_base64_encode(reinterpret_cast<unsigned char*>(text), sizeof(text), &written, bytes + at,
                              std::min<size_t>(768, total - at));
        Serial.write(text, written);
        Serial.write('\n');
      }
      Serial.println("SCV_DUMP end");
    } else if (len && sscanf(line, "wake ch=%u boost=%u", &ch, &boost) == 2 && ch <= 2 && boost >= 1 && boost <= 16) {
      wakeWord.channel = ch;
      wakeWord.boost = boost;
      Serial.printf("SCV_WAKE set ch=%u boost=%u\n", ch, boost);
    }
    len = 0;
  }
}

// ---- 話し声の切り出し（「スタックチャン」を文字起こしで探す） -------------------------
// WakeNet に渡すのと同じ音の流れで声の始まりを見つけ、その少し前から話し終わりまでを recBuffer に貯める。
// 話し終わったら文字起こしし、先頭が呼び名（前に「ハイ」などがあってもよい）なら答える。

void wakeSpeechReset() {
  wakeSpeech.head = wakeSpeech.filled = wakeSpeech.loud = wakeSpeech.voiced = 0;
  wakeSpeech.capturing = false;
  wakeSpeech.captured = wakeSpeech.voicedEnd = 0;
}

uint32_t chunkLevel(const int16_t* pcm, int samples) {
  uint64_t squares = 0;
  for (int i = 0; i < samples; ++i) squares += uint64_t(int32_t(pcm[i]) * pcm[i]);
  return rmsOf(squares, samples);
}

// 1塊ぶんの声を見る。話し終わったら true（recBuffer に wakeSpeech.captured サンプル）。
bool wakeSpeechNote(const int16_t* chunk, const scv_mic::Settings& settings) {
  auto& sp = wakeSpeech;
  if (!recBuffer || !sp.preroll) return false;
  const int samples = wakeWord.samples;
  memcpy(sp.preroll + sp.head * samples, chunk, samples * sizeof(int16_t));
  sp.head = (sp.head + 1) % kPrerollChunks;
  if (sp.filled < kPrerollChunks) ++sp.filled;
  const uint32_t level = chunkLevel(chunk, samples);
  // 話し始めは閾値を3塊続けて超えたとき。話している間は低い方の閾値で声と数える（離れた声は音の間で下がる）。
  // 閾値は部屋の雑音に合わせて下げる（scv_mic::speechStart）。
  const uint32_t threshold = scv_mic::speechStart(settings.sensitivity, micNoiseFloor);
  bool loud = level > (sp.capturing ? scv_mic::speechContinue(threshold, micNoiseFloor) : threshold);
  if (!sp.capturing) micNoiseFloor = scv_mic::nextNoiseFloor(micNoiseFloor, level);
  if (sp.forced > 0) {
    --sp.forced;
    loud = true;
  }
  const size_t limit = std::min<size_t>(kMaxSamples, size_t(settings.maxRecordMs) * kSampleRate / 1000);
  if (!sp.capturing) {
    sp.loud = loud ? sp.loud + 1 : 0;
    if (sp.loud < kSpeechStartChunks) return false;
    sp.capturing = true;
    sp.captured = 0;
    for (int i = 0; i < sp.filled; ++i) {  // 古い順に写す（今の塊を含む）
      const int index = (sp.head - sp.filled + i + kPrerollChunks) % kPrerollChunks;
      memcpy(recBuffer + sp.captured, sp.preroll + index * samples, samples * sizeof(int16_t));
      sp.captured += samples;
    }
    sp.voiced = sp.loud;
    sp.voicedEnd = sp.captured;
    sp.silentMs = 0;
    sp.loudest = level;
    sp.speaker = speakerNow();
    Serial.printf("SCV_VAD start level=%u threshold=%u noise=%u\n", unsigned(level), unsigned(threshold),
                  unsigned(micNoiseFloor));
    return false;
  }
  if (sp.captured + samples <= limit) {
    memcpy(recBuffer + sp.captured, chunk, samples * sizeof(int16_t));
    sp.captured += samples;
  }
  if (loud) {
    ++sp.voiced;
    sp.voicedEnd = sp.captured;
    sp.silentMs = 0;
    sp.loudest = std::max(sp.loudest, level);
  } else {
    sp.silentMs += uint32_t(samples) * 1000 / kSampleRate;
  }
  if (sp.silentMs < settings.silenceMs && sp.captured + samples <= limit) return false;
  const bool enough = sp.voiced >= kSpeechMinChunks;
  const size_t spoken = scv_mic::spokenSamples(sp.captured, sp.voicedEnd, kSampleRate);
  Serial.printf("SCV_VAD end ms=%u sent_ms=%u voiced_ms=%u loudest=%u send=%d\n",
                unsigned(sp.captured * 1000 / kSampleRate), unsigned(spoken * 1000 / kSampleRate),
                unsigned(sp.voiced * samples * 1000 / kSampleRate), unsigned(sp.loudest), enough ? 1 : 0);
  wakeSpeechReset();
  sp.captured = enough ? spoken : 0;
  return enough;
}

enum class WakeEvent { None, Call, Speech };

// 録り終えた分を WakeNet と話し声の切り出しに渡す。待たずに戻るので loop を止めない。
// Call: 本体が「ハイ、スタックチャン」を聞いた。Speech: 話し終わった（recBuffer を文字起こしして呼び名を探す）。
WakeEvent wakeWordListen() {
  wakeWordSerialTick();
  if (!wakeWordReady()) return WakeEvent::None;
  if (!wakeWord.model) {
    loopStage = "wake:load";
    if (!wakeWord.queued && M5.Mic.isRunning()) M5.Mic.end();  // 止め忘れたマイクの内部RAMを返してから読む
    if (!wakeWordLoad()) return WakeEvent::None;  // 内部RAMが戻るまで聞かない（文字起こしには切り替えない）
  }
  loopStage = "wake:listen";
  if (wakeWord.queued && !M5.Mic.isRunning()) wakeWord.queued = false;  // 音声OFFなどでマイクが止まった
  if (!wakeWord.queued) {
    loopStage = "wake:start";
    M5.Speaker.end();
    if (!M5.Mic.isRunning() && !M5.Mic.begin()) return WakeEvent::None;
    wakeWordHeapLog("mic");
    // esp-sr 2.4.0 の WakeNet9 は clean() が未初期化の列を触って落ちる。代わりに、聞き直してから2秒は
    // 新しい音で前の聞き取りを押し出すだけにして、結果を使わない（会話前の呼びかけの残りで再び反応しない）。
    wakeWord.settle = int(kSampleRate) * 2 / wakeWord.samples;
    // マイクを始めると約0.1秒は無音で、続く塊に RMS 約500 の音が出る（実測）。話し声と数えず、雑音の推定にも使わない
    wakeWord.speechSettle = int(kSampleRate) / 2 / wakeWord.samples;
    wakeSpeechReset();
    M5.Mic.record(wakeWord.ring[0], 2 * kWakeRecordChunks * wakeWord.samples, kSampleRate, true);
    M5.Mic.record(wakeWord.ring[1], 2 * kWakeRecordChunks * wakeWord.samples, kSampleRate, true);
    wakeWord.next = 0;
    wakeWord.queued = true;
  }
  const auto settings = micSnapshot();
  // 2つ積んだうちの先頭が終わると isRecording() は1以下になる。1回の呼び出しで最大2つ処理する。
  if (M5.Mic.isRecording() == 0) ++wakeAudioNow.gaps;
  const int samples = wakeWord.samples;
  for (int step = 0; step < 2 && M5.Mic.isRecording() < 2; ++step) {
    loopStage = "wake:queue";
    int16_t* done = wakeWord.ring[wakeWord.next];
    for (int c = 0; c < kWakeRecordChunks; ++c) wakeAudioNoteStereo(done + 2 * c * samples, samples);
    for (int i = 0; i < kWakeRecordChunks * samples; ++i) {
      const int32_t l = done[2 * i], r = done[2 * i + 1];
      const int32_t mix = wakeWord.channel == 1 ? l : wakeWord.channel == 2 ? r : (l + r) / 2;
      wakeWord.voice[i] = scv_mic::amplify(int16_t(mix), settings.gain);
      wakeWord.work[i] = scv_mic::amplify(wakeWord.voice[i], 100 * wakeWord.boost);
    }
    // 写し終えたらすぐ積み直して途切れさせない
    if (!M5.Mic.record(done, 2 * kWakeRecordChunks * samples, kSampleRate, true)) {
      wakeWord.queued = false;
      return WakeEvent::None;
    }
    wakeWord.next ^= 1;
    for (int c = 0; c < kWakeRecordChunks; ++c) {
      int16_t* work = wakeWord.work + c * samples;
      const int16_t* voice = wakeWord.voice + c * samples;
      loopStage = "wake:detect";
      wakenet_state_t heard;
      const uint32_t detectStarted = micros();
      if (!wakeWord.fed) {
        PreferPsram psram;  // esp-sr は最初の detect で内部の列を作る
        heard = wakeWord.iface->detect(wakeWord.model, work);
        wakeWord.fed = true;
        wakeWordHeapLog("first detect");
      } else {
        heard = wakeWord.iface->detect(wakeWord.model, work);
      }
      wakeAudioNote(work, samples, micros() - detectStarted);
      if (wakeWord.settle > 0) {
        --wakeWord.settle;
      } else if (heard == WAKENET_DETECTED) {
        ++wakeWord.hits;
        Serial.printf("SCV_WAKE heard=%u\n", unsigned(wakeWord.hits));
        loopStage = "wake:pause";
        wakeSpeechReset();
        wakeWordPause();
        return WakeEvent::Call;
      }
      if (wakeWord.speechSettle > 0) {
        --wakeWord.speechSettle;
      } else if (wakeSpeechNote(voice, settings)) {
        loopStage = "wake:pause";
        wakeWordPause();
        return WakeEvent::Speech;
      }
    }
  }
  return WakeEvent::None;
}

}  // namespace
