#pragma once
#include <esp_heap_caps.h>
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "model_path.h"

namespace {

// ---- 呼びかけ（「ハイ、スタックチャン」） -----------------------------------
// esp-sr の WakeNet9 が本体の中で聞き取る。呼びかけまでの声はどこにも送らない。
// model 領域にモデルが無いときは、0.5 までと同じく文字起こしで呼び名を探す。
struct WakeWord {
  const esp_wn_iface_t* iface = nullptr;
  model_iface_data_t* model = nullptr;
  int16_t* ring[2] = {nullptr, nullptr};  // M5Unified の2段の録音キューに交互に渡す
  int16_t* work = nullptr;
  int samples = 0, next = 0;
  bool tried = false, queued = false;
} wakeWord;

bool wakeWordReady() {
  if (wakeWord.model) return true;
  if (wakeWord.tried) return false;
  wakeWord.tried = true;  // 失敗したら再起動まで試さない（毎回の初期化で会話を止めない）
  srmodel_list_t* models = esp_srmodel_init("model");
  char* name = models ? esp_srmodel_filter(models, ESP_WN_PREFIX, "histackchan") : nullptr;
  const esp_wn_iface_t* iface = name ? esp_wn_handle_from_name(name) : nullptr;
  model_iface_data_t* model = iface ? iface->create(name, DET_MODE_90) : nullptr;
  if (!model) return false;
  const int samples = iface->get_samp_chunksize(model);
  if (iface->get_samp_rate(model) != int(kSampleRate) || iface->get_channel_num(model) != 1 || samples <= 0) {
    iface->destroy(model);
    return false;
  }
  for (auto& buffer : wakeWord.ring)
    buffer = static_cast<int16_t*>(heap_caps_malloc(samples * sizeof(int16_t), MALLOC_CAP_8BIT));
  wakeWord.work = static_cast<int16_t*>(heap_caps_malloc(samples * sizeof(int16_t), MALLOC_CAP_8BIT));
  if (!wakeWord.ring[0] || !wakeWord.ring[1] || !wakeWord.work) {
    iface->destroy(model);
    return false;
  }
  wakeWord.iface = iface;
  wakeWord.model = model;
  wakeWord.samples = samples;
  return true;
}

const char* wakeWordState() {
  if (!scv_features::has(scv_features::LiveVoice)) return "none";
  if (wakeWord.model) return "device";  // 本体で聞き取り中
  return wakeWord.tried ? "transcription" : "idle";
}

// 録音キューを空にする。ほかの録音（質問の録音）に切り替える前に呼ぶ。
void wakeWordPause() {
  if (!wakeWord.queued) return;
  while (M5.Mic.isRecording()) delay(1);
  wakeWord.queued = false;
}

// 録り終えた分を WakeNet に渡す。呼ばれたら true。待たずに戻るので loop を止めない。
bool wakeWordHeard() {
  if (!wakeWordReady()) return false;
  if (wakeWord.queued && !M5.Mic.isRunning()) wakeWord.queued = false;  // 音声OFFなどでマイクが止まった
  if (!wakeWord.queued) {
    M5.Speaker.end();
    if (!M5.Mic.isRunning() && !M5.Mic.begin()) return false;
    wakeWord.iface->clean(wakeWord.model);
    M5.Mic.record(wakeWord.ring[0], wakeWord.samples, kSampleRate);
    M5.Mic.record(wakeWord.ring[1], wakeWord.samples, kSampleRate);
    wakeWord.next = 0;
    wakeWord.queued = true;
  }
  const uint16_t gain = micSnapshot().gain;
  // 2つ積んだうちの先頭が終わると isRecording() は1以下になる。1回の呼び出しで最大2つ処理する。
  for (int step = 0; step < 2 && M5.Mic.isRecording() < 2; ++step) {
    int16_t* done = wakeWord.ring[wakeWord.next];
    for (int i = 0; i < wakeWord.samples; ++i) wakeWord.work[i] = scv_mic::amplify(done[i], gain);
    if (!M5.Mic.record(done, wakeWord.samples, kSampleRate)) {  // すぐ積み直して途切れさせない
      wakeWord.queued = false;
      return false;
    }
    wakeWord.next ^= 1;
    if (wakeWord.iface->detect(wakeWord.model, wakeWord.work) == WAKENET_DETECTED) {
      wakeWordPause();
      wakeWord.iface->clean(wakeWord.model);
      return true;
    }
  }
  return false;
}

}  // namespace
