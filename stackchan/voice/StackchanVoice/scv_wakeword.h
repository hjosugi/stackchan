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

struct WakeWord {
  srmodel_list_t* models = nullptr;
  char* name = nullptr;
  const esp_wn_iface_t* iface = nullptr;
  model_iface_data_t* model = nullptr;    // 手放している間は nullptr
  int16_t* ring[2] = {nullptr, nullptr};  // M5Unified の2段の録音キューに交互に渡す
  int16_t* work = nullptr;
  int samples = 0, next = 0;
  int settle = 0;     // 聞き直した直後に結果を使わない残りの塊数
  uint32_t hits = 0;  // 起動してから呼ばれた回数（誤反応の確認用）
  bool tried = false, usable = false, queued = false;
  bool fed = false;   // 最初の detect（esp-sr はここで内部の列を作る）を済ませたか
} wakeWord;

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
bool wakeWordReady() {
  if (wakeWord.usable) return true;
  if (wakeWord.tried) return false;
  wakeWord.tried = true;  // 失敗したら再起動まで試さない（毎回の初期化で会話を止めない）
  wakeWordHeapLog("before");
  wakeWord.models = esp_srmodel_init("model");
  wakeWord.name = wakeWord.models ? esp_srmodel_filter(wakeWord.models, ESP_WN_PREFIX, "histackchan") : nullptr;
  wakeWord.iface = wakeWord.name ? esp_wn_handle_from_name(wakeWord.name) : nullptr;
  if (!wakeWord.iface || !wakeWordLoad()) return false;
  const int samples = wakeWord.iface->get_samp_chunksize(wakeWord.model);
  if (wakeWord.iface->get_samp_rate(wakeWord.model) != int(kSampleRate) ||
      wakeWord.iface->get_channel_num(wakeWord.model) != 1 || samples <= 0)
    return false;  // esp-sr の destroy は確かめていないので、使えないモデルはそのまま置いておく
  for (auto& buffer : wakeWord.ring)
    buffer = static_cast<int16_t*>(heap_caps_malloc(samples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  wakeWord.work = static_cast<int16_t*>(heap_caps_malloc(samples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!wakeWord.ring[0] || !wakeWord.ring[1] || !wakeWord.work) return false;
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

// マイクを止め、モデルを手放して内部RAMを空ける。HTTPS の前に呼ぶ。次の wakeWordHeard で読み直す。
// 送受信の間は loop がここに戻らないので、手放しても聞き逃す時間は変わらない。
void wakeWordRelease() {
  if (wakeWord.queued) {
    wakeWordPause();
    M5.Mic.end();
  }
  if (wakeWord.model) {
    wakeWord.iface->destroy(wakeWord.model);
    wakeWord.model = nullptr;
    wakeWordHeapLog("released");
  }
}

// 録り終えた分を WakeNet に渡す。呼ばれたら true。待たずに戻るので loop を止めない。
bool wakeWordHeard() {
  if (!wakeWordReady()) return false;
  if (!wakeWord.model) {
    loopStage = "wake:load";
    if (!wakeWordLoad()) return false;  // 内部RAMが戻るまで聞かない（文字起こしには切り替えない）
  }
  loopStage = "wake:listen";
  if (wakeWord.queued && !M5.Mic.isRunning()) wakeWord.queued = false;  // 音声OFFなどでマイクが止まった
  if (!wakeWord.queued) {
    loopStage = "wake:start";
    M5.Speaker.end();
    if (!M5.Mic.isRunning() && !M5.Mic.begin()) return false;
    wakeWordHeapLog("mic");
    // esp-sr 2.4.0 の WakeNet9 は clean() が未初期化の列を触って落ちる。代わりに、聞き直してから2秒は
    // 新しい音で前の聞き取りを押し出すだけにして、結果を使わない（会話前の呼びかけの残りで再び反応しない）。
    wakeWord.settle = int(kSampleRate) * 2 / wakeWord.samples;
    M5.Mic.record(wakeWord.ring[0], wakeWord.samples, kSampleRate);
    M5.Mic.record(wakeWord.ring[1], wakeWord.samples, kSampleRate);
    wakeWord.next = 0;
    wakeWord.queued = true;
  }
  const uint16_t gain = micSnapshot().gain;
  // 2つ積んだうちの先頭が終わると isRecording() は1以下になる。1回の呼び出しで最大2つ処理する。
  for (int step = 0; step < 2 && M5.Mic.isRecording() < 2; ++step) {
    loopStage = "wake:queue";
    int16_t* done = wakeWord.ring[wakeWord.next];
    for (int i = 0; i < wakeWord.samples; ++i) wakeWord.work[i] = scv_mic::amplify(done[i], gain);
    if (!M5.Mic.record(done, wakeWord.samples, kSampleRate)) {  // すぐ積み直して途切れさせない
      wakeWord.queued = false;
      return false;
    }
    wakeWord.next ^= 1;
    loopStage = "wake:detect";
    wakenet_state_t heard;
    if (!wakeWord.fed) {
      PreferPsram psram;  // esp-sr は最初の detect で内部の列を作る
      heard = wakeWord.iface->detect(wakeWord.model, wakeWord.work);
      wakeWord.fed = true;
      wakeWordHeapLog("first detect");
    } else {
      heard = wakeWord.iface->detect(wakeWord.model, wakeWord.work);
    }
    if (wakeWord.settle > 0) {
      --wakeWord.settle;
      continue;
    }
    if (heard == WAKENET_DETECTED) {
      ++wakeWord.hits;
      Serial.printf("SCV_WAKE heard=%u\n", unsigned(wakeWord.hits));
      loopStage = "wake:pause";
      wakeWordPause();
      return true;
    }
  }
  return false;
}

}  // namespace
