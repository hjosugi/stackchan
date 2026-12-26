#pragma once
#include <esp_heap_caps.h>
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "model_path.h"
#include "scv_wake_policy.h"

namespace {

// ---- 呼びかけ（「ハイ、スタックチャン」） -----------------------------------
// 声の切り出しは WakeNet と独立して動かす。本体のモデルが無くても、内部 RAM が足りなくても、
// マイクを再起動せずに話し声を拾い、文字起こしの先頭から呼び名を探す。
static_assert(kSampleRate == scv_wake::kRate);
constexpr int kWakeRecordChunks = 2;  // 2段の録音キューで128 ms分。detect の遅れを吸収する
constexpr int kWakeFrames = kWakeRecordChunks * scv_wake::kSamples;
// マイクを始められないとき、I2S の導入と撤去を毎ループ繰り返さない（内部 RAM の断片化を悪くする）。
constexpr uint32_t kWakeStartRetryMs = 1000;
// 録音の終了を待つ上限。I2S の読み出しは最長100 ms で戻るので、これを超えたら止まっているとみなす。
constexpr uint32_t kMicStopWaitMs = 500;
struct WakeBuffers {
  int16_t ring[2][2 * kWakeFrames];  // ステレオ
  int16_t work[kWakeFrames], voice[kWakeFrames];  // WakeNet と文字起こし用のモノラル
  int16_t preroll[scv_wake::kPreroll * scv_wake::kSamples];
};

struct WakeWord {
  srmodel_list_t* models = nullptr;
  char* name = nullptr;
  const esp_wn_iface_t* iface = nullptr;
  model_iface_data_t* model = nullptr;
  WakeBuffers* buffers = nullptr;
  int next = 0, settle = 0, speechSettle = 0;
  std::atomic<uint32_t> hits{0};
  std::atomic<const char*> state{"idle"};  // 遠隔操作は録音中の方式だけを読む
  bool probed = false, queued = false, fed = false;
  uint32_t lastTry = 0;
  bool retryLater = false;
  bool startFailed = false;  // マイクを始められなかった。kWakeStartRetryMs の間は試し直さない
  uint32_t startFailedAt = 0;
  uint8_t channel = 0;  // 0=左右の平均、1=左、2=右
  uint16_t boost = 1;   // WakeNet だけの増幅（倍）
} wakeWord;

float micNoiseFloor = 100.0f;
struct WakeSpeech {
  scv_wake::Speech speech;
  size_t captured = 0;
  int forced = 0;  // シリアルの「wake send」
  String speaker;
  uint32_t notice = 0;
  void clearNotice() {
    if (notice && notice == speechExpires && speechBacking == "聞いてるよ…") say("");
    notice = 0;
  }
} wakeSpeech;

// 通常の呼びかけを管理画面で切り分ける。音声や認識した文は含めない。
struct ListeningReport {
  std::mutex mutex;
  uint32_t since = 0, peak = 0, previous = 0, threshold = 0, voicedMs = 0, finished = 0, sttMs = 0;
  const char* result = nullptr;

  void reset() {
    std::lock_guard<std::mutex> lock(mutex);
    since = peak = previous = threshold = voicedMs = finished = sttMs = 0;
    result = nullptr;
  }

  void note(const scv_wake::Speech& speech, scv_wake::Event event) {
    std::lock_guard<std::mutex> lock(mutex);
    const uint32_t now = millis();
    if (now - since >= 1000) {
      previous = now - since < 2000 ? peak : 0;
      since = now;
      peak = 0;
    }
    peak = std::max(peak, speech.level);
    threshold = speech.start;
    if (event == scv_wake::Event::Started) result = nullptr;
    if (event == scv_wake::Event::Noise || event == scv_wake::Event::Discarded || event == scv_wake::Event::Ready) {
      voicedMs = speech.voiced * scv_wake::kChunkMs;
      if (event != scv_wake::Event::Ready) {
        result = event == scv_wake::Event::Noise ? "noise" : "short";
        sttMs = 0;
        finished = now;
      }
    }
  }
  void finish(const char* outcome, uint32_t elapsed) {
    std::lock_guard<std::mutex> lock(mutex);
    result = outcome;
    finished = millis();
    sttMs = elapsed;
  }
  void json(JsonObject out) {
    std::lock_guard<std::mutex> lock(mutex);
    const uint32_t now = millis();
    JsonObject info = out["listening"].to<JsonObject>();
    if (threshold && now - since < 2000) {
      info["peak"] = std::max(previous, peak);
      info["threshold"] = threshold;
    }
    if (result && now - finished < 300000) {
      info["result"] = result;
      info["age_s"] = (now - finished) / 1000;
      info["voiced_ms"] = voicedMs;
      info["stt_ms"] = sttMs;
    }
  }
} listeningReport;

// 呼び名を探すときの録音は loop をまたぐ。管理画面と左右のランプには同じ段階を伝える。
std::atomic<bool> ambientRecording{false};
const char* voiceStage() {
  return ambientRecording.load() ? "record" : loopStage.load();
}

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

// 常駐サービスの初期化と esp-sr の確保中だけ、通常の malloc を外部 RAM 優先にする。
struct PreferPsram {
  PreferPsram() { if (psramFound()) heap_caps_malloc_extmem_enable(16); }
  ~PreferPsram() { if (psramFound()) heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL); }
};

size_t internalFree() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }

void wakeWordHeapLog(const char* when) {
  Serial.printf("SCV_WAKE %s internal=%u largest=%u psram=%u\n", when, unsigned(internalFree()),
                unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
}

// モデルの有無は一度だけ調べる。一時的な RAM 不足は、音を拾いながら再試行する。
void wakeWordLoad() {
  if (wakeWord.model || (wakeWord.probed && !wakeWord.iface)) return;
  const uint32_t now = millis();
  if (wakeWord.retryLater && now - wakeWord.lastTry < 2000) return;
  wakeWord.retryLater = true;
  wakeWord.lastTry = now;
  if (!wakeWord.probed) {
    wakeWord.probed = true;
    wakeWordHeapLog("before");
    PreferPsram psram;
    wakeWord.models = esp_srmodel_init("model");
    wakeWord.name = wakeWord.models ? esp_srmodel_filter(wakeWord.models, ESP_WN_PREFIX, "histackchan") : nullptr;
    wakeWord.iface = wakeWord.name ? esp_wn_handle_from_name(wakeWord.name) : nullptr;
    if (!wakeWord.iface) return;
  }
  // 録音キューを止めていてもマイクが動いていれば、その分の内部 RAM は確保済み。
  const auto& speech = wakeSpeech.speech;
  if (!scv_wake::canLoad(internalFree(), M5.Mic.isRunning(), speech.capturing() || speech.onset != 0)) return;
  loopStage = "wake:load";
  const uint32_t started = millis();
  {
    PreferPsram psram;
    wakeWord.model = wakeWord.iface->create(wakeWord.name, DET_MODE_90);
  }
  // 録音中に読み込むと、この間は音が途切れる（2枠で128 ms）。途切れた回数は SCV_WAKE audio の gaps に出る。
  Serial.printf("SCV_WAKE load ms=%lu queued=%d ok=%d\n", static_cast<unsigned long>(millis() - started),
                wakeWord.queued ? 1 : 0, wakeWord.model ? 1 : 0);
  if (!wakeWord.model) return;
  if (wakeWord.iface->get_samp_rate(wakeWord.model) != int(kSampleRate) ||
      wakeWord.iface->get_channel_num(wakeWord.model) != 1 ||
      wakeWord.iface->get_samp_chunksize(wakeWord.model) != scv_wake::kSamples) {
    wakeWord.iface->destroy(wakeWord.model);
    wakeWord.model = nullptr;
    wakeWord.iface = nullptr;
    return;
  }
  wakeWord.retryLater = false;
  wakeWord.fed = false;
  wakeWord.settle = 2 * scv_wake::kRate / scv_wake::kSamples;
  wakeWordHeapLog("loaded");
}

const char* wakeWordState() {
  return scv_features::has(scv_features::LiveVoice) ? wakeWord.state.load() : "none";
}

// M5Unified 0.2.19 は mic_task の作成に失敗しても begin() が成功する。
// そのまま2枠目を渡すと永久に待つので、最初の record() の前にタスクを確認する。
// xTaskGetHandle は名前で探し、終了待ちの前のタスクも見つける。begin() の前にあったハンドルと
// 同じなら、新しいタスクは作れていない。動いているマイクの begin() は何もしないので、そのまま通す。
bool startMic() {
  if (M5.Mic.isRunning()) return M5.Mic.begin();
  const TaskHandle_t before = xTaskGetHandle("mic_task");
  if (!M5.Mic.begin()) return false;
  const TaskHandle_t task = xTaskGetHandle("mic_task");
  if (task && task != before) return true;
  M5.Mic.end();
  return false;
}

// 録音キューを空にする。ほかの録音（質問の録音）に切り替える前に呼ぶ。
// I2S が止まっていても戻れるよう、待つのは kMicStopWaitMs まで。超えたらマイクごと止めて次へ進む。
void wakeWordPause() {
  wakeWord.state = "idle";
  ambientRecording = false;
  voicePreview = false;
  if (!wakeWord.queued) return;
  const uint32_t waitFrom = millis();
  while (M5.Mic.isRecording()) {
    if (millis() - waitFrom > kMicStopWaitMs) {
      Serial.println("SCV_WAKE mic stop timeout");
      M5.Mic.end();
      break;
    }
    delay(1);
  }
  wakeWord.queued = false;
  wakeSpeech.clearNotice();
  wakeSpeech.speech = {};
  wakeSpeech.forced = 0;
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

// 入力の切り替えは録音・会話が終わった loop だけで行う。前の入力の音や判定を持ち越さない。
bool micSourceTick() {
  if (!scv_features::has(scv_features::Microphone)) return false;
  static const auto internal = M5.Mic.config();
  static auto active = scv_mic::Source::Internal;
  const auto requested = micSnapshot().source;
  if (active == requested) return false;
  wakeWordRelease();
  auto cfg = internal;
  if (requested == scv_mic::Source::PdmB) {
    // StackChan K151 PORT.B + Unit Mini PDM (U089)。M5Unified は BCK なしで PDM を選ぶ。
    cfg.pin_data_in = GPIO_NUM_9;  // 黄、DATA
    cfg.pin_ws = GPIO_NUM_8;       // 白、CLK
    cfg.pin_bck = cfg.pin_mck = -1;
    cfg.i2s_port = I2S_NUM_0;
    cfg.use_adc = false;
    cfg.input_channel = m5::input_only_right;
    cfg.sample_rate = kSampleRate;
    cfg.over_sampling = 1;
    // PDM はモノラル。左右を要求する呼びかけと感度テストでは M5Unified が複製する。
  }
  M5.Mic.config(cfg);
  active = requested;
  micNoiseFloor = 100.0f;
  wakeAudioNow = wakeAudioLast = {};
  wakeAudioSince = 0;
  wakeWord.startFailed = false;
  wakeSpeech = {};
  lastSentSamples = 0;
  listeningReport.reset();
  return true;
}

bool microphoneSerialCommand(const char* command);  // scv_calibration.h

// 調べ用: シリアルから「wake ch=1 boost=4」で WakeNet に渡す音を変える（再起動で元に戻る）。
// 「wake send」「wake send=4」は1秒・4秒話したことにする。
bool wakeWordSerialTick() {
  static char line[48];
  static size_t len = 0;
  while (Serial.available() > 0) {
    const int c = Serial.read();
    if (c != '\n' && c != '\r') {
      if (len + 1 < sizeof(line)) line[len++] = char(c);
      continue;
    }
    line[len] = 0;
    if (strncmp(line, "mic ", 4) == 0) {
      len = 0;
      if (microphoneSerialCommand(line + 4)) return true;
      continue;
    }
    unsigned ch = wakeWord.channel, boost = wakeWord.boost;
    unsigned seconds = 1;
    if (len && wakeWord.queued && scv_behavior::transcribeAmbient(behaviorSnapshot()) &&
        (strcmp(line, "wake send") == 0 || (sscanf(line, "wake send=%u", &seconds) == 1 && seconds >= 1 && seconds <= 8))) {
      // N秒話したことにして、切り出しから送信・聞き直しまでを通す
      wakeSpeech.forced = int(seconds * kSampleRate) / scv_wake::kSamples;
      Serial.printf("SCV_WAKE set send=%u\n", seconds);
    } else if (len && strcmp(line, "wake dump") == 0 && recBuffer && lastSentSamples && !wakeSpeech.speech.capturing()) {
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
  return false;
}

// 話し終わったら true（recBuffer に wakeSpeech.captured サンプル）。
bool wakeSpeechNote(const int16_t* chunk, const scv_mic::Settings& settings) {
  auto& sp = wakeSpeech;
  const bool forced = sp.forced > 0;
  if (forced) --sp.forced;
  const auto event = sp.speech.note(chunk, wakeWord.buffers->preroll, recBuffer, kMaxSamples,
                                    settings, micNoiseFloor, forced);
  listeningReport.note(sp.speech, event);
  if (event == scv_wake::Event::Started) {
    sp.speaker = speakerNow();
    Serial.printf("SCV_VAD start level=%u threshold=%u noise=%u\n", unsigned(sp.speech.level),
                  unsigned(sp.speech.start), unsigned(micNoiseFloor));
    return false;
  }
  if (event == scv_wake::Event::Waiting) {
    // 最初の物音だけでは吹き出し、スリープ解除、録音ランプを出さない。
    if (!voicePreview && sp.speech.preview()) {
      ambientRecording = true;
      voicePreview = true;
      if (!speechExpires) {
        say("聞いてるよ…", settings.maxRecordMs + 500);
        sp.notice = speechExpires;
      }
    }
    return false;
  }
  ambientRecording = false;
  voicePreview = false;
  if (event == scv_wake::Event::Noise) recordListening(ListeningOutcome::Noise);
  if (event == scv_wake::Event::Discarded) recordListening(ListeningOutcome::Short);
  sp.captured = event == scv_wake::Event::Ready ? sp.speech.spoken() : 0;
  Serial.printf("SCV_VAD end ms=%u sent_ms=%u voiced_ms=%u loudest=%u send=%d\n",
                unsigned(sp.speech.captured * 1000 / kSampleRate), unsigned(sp.captured * 1000 / kSampleRate),
                unsigned(sp.speech.voiced * scv_wake::kChunkMs), unsigned(sp.speech.loudest), sp.captured ? 1 : 0);
  sp.clearNotice();
  sp.speech = {};
  return sp.captured != 0;
}

// 再開時の2枠も含め、録音の失敗を見落として古いバッファを読まない。
bool queueWakeAudio(int16_t* buffer) {
  if (M5.Mic.record(buffer, 2 * kWakeFrames, kSampleRate, true)) return true;
  wakeWordRelease();
  return false;
}

bool wakeStart() {
  loopStage = "wake:start";
  if (!wakeWord.buffers) wakeWord.buffers = static_cast<WakeBuffers*>(ps_calloc(1, sizeof(WakeBuffers)));
  if (!wakeWord.buffers || !recBuffer) return false;
  M5.Speaker.end();
  if (!startMic()) {
    // モデルを読み込めても残りの RAM が断片化していることがある。次はマイクを先に試す。
    wakeWord.lastTry = millis();
    wakeWord.retryLater = true;
    return false;
  }
  wakeWordHeapLog(wakeWord.model ? "mic" : "transcription");
  // esp-sr 2.4.0 の clean() は落ちる。再開後は2秒分の音で前の認識結果を押し出す。
  wakeWord.settle = 2 * scv_wake::kRate / scv_wake::kSamples;
  wakeWord.speechSettle = scv_wake::kRate / 2 / scv_wake::kSamples;
  wakeWord.next = 0;
  wakeWord.queued = true;
  return queueWakeAudio(wakeWord.buffers->ring[0]) && queueWakeAudio(wakeWord.buffers->ring[1]);
}

bool detectCall(int16_t* work) {
  wakenet_state_t heard = WAKENET_NO_DETECT;
  const uint32_t started = micros();
  if (wakeWord.model) {
    loopStage = "wake:detect";
    if (!wakeWord.fed) {
      PreferPsram psram;  // esp-sr は最初の detect で内部の列を作る
      heard = wakeWord.iface->detect(wakeWord.model, work);
      wakeWord.fed = true;
      wakeWordHeapLog("first detect");
    } else {
      heard = wakeWord.iface->detect(wakeWord.model, work);
    }
  }
  wakeAudioNote(work, scv_wake::kSamples, micros() - started);
  if (wakeWord.settle > 0) {
    --wakeWord.settle;
    return false;
  }
  return heard == WAKENET_DETECTED;
}

enum class WakeEvent { None, Call, Speech };

// 録り終えた分を WakeNet と話し声の切り出しに渡す。待たずに戻るので loop を止めない。
// Call: 本体が「ハイ、スタックチャン」を聞いた。Speech: 話し終わった（recBuffer を文字起こしして呼び名を探す）。
WakeEvent wakeWordListen(bool wakeOnly) {
  static bool previousWakeOnly = false;
  if (wakeOnly != previousWakeOnly) {
    // 設定変更前の録音途中の声や先読みを次の発話へつなげない。
    wakeWordPause();
    lastSentSamples = 0;
    previousWakeOnly = wakeOnly;
  }
  if (wakeWordSerialTick()) return WakeEvent::None;  // 次の loop で入力を反映してから音量を測る
  if (wakeWord.queued && !M5.Mic.isRunning()) wakeWordPause();
  // 始められなかった直後は、モデルの読み込みもマイクの導入も試し直さない。
  if (!wakeWord.queued && wakeWord.startFailed && millis() - wakeWord.startFailedAt < kWakeStartRetryMs)
    return WakeEvent::None;
  wakeWordLoad();
  if (!wakeWord.queued && !wakeStart()) {
    wakeWordRelease();
    wakeWord.state = "unavailable";
    wakeWord.startFailed = true;
    wakeWord.startFailedAt = millis();
    return WakeEvent::None;
  }
  wakeWord.startFailed = false;
  wakeWord.state = scv_behavior::hearingMode(wakeOnly, wakeWord.model != nullptr);
  loopStage = "wake:listen";
  auto& buffers = *wakeWord.buffers;
  const auto settings = micSnapshot();
  // 2つ積んだうちの先頭が終わると isRecording() は1以下になる。1回の呼び出しで最大2つ処理する。
  if (M5.Mic.isRecording() == 0) ++wakeAudioNow.gaps;
  constexpr int samples = scv_wake::kSamples;
  for (int step = 0; step < 2 && M5.Mic.isRecording() < 2; ++step) {
    loopStage = "wake:queue";
    int16_t* done = buffers.ring[wakeWord.next];
    for (int c = 0; c < kWakeRecordChunks; ++c) wakeAudioNoteStereo(done + 2 * c * samples, samples);
    for (int i = 0; i < kWakeRecordChunks * samples; ++i) {
      const int32_t l = done[2 * i], r = done[2 * i + 1];
      const int32_t mix = wakeWord.channel == 1 ? l : wakeWord.channel == 2 ? r : (l + r) / 2;
      buffers.voice[i] = scv_mic::amplify(int16_t(mix), settings.gain);
      buffers.work[i] = scv_mic::amplify(buffers.voice[i], 100 * wakeWord.boost);
    }
    // 写し終えたらすぐ積み直して途切れさせない
    if (!queueWakeAudio(done)) {
      wakeWord.startFailed = true;
      wakeWord.startFailedAt = millis();
      return WakeEvent::None;
    }
    wakeWord.next ^= 1;
    for (int c = 0; c < kWakeRecordChunks; ++c) {
      const int16_t* voice = buffers.voice + c * samples;
      if (detectCall(buffers.work + c * samples)) {
        Serial.printf("SCV_WAKE heard=%u\n", unsigned(++wakeWord.hits));
        loopStage = "wake:pause";
        wakeWordPause();
        return WakeEvent::Call;
      }
      // 合図待ちではモデルが未導入・メモリ不足でも文字起こしへ切り替えない。
      if (wakeOnly) continue;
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
