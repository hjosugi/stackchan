#pragma once

namespace {

// 録音設定。16kHz mono int16。最長約8秒。
constexpr uint32_t kSampleRate = 16000;
constexpr size_t kMaxSamples = kSampleRate * 8;
constexpr size_t kChunkSamples = 1600;  // 100ms

constexpr float kPriceSttPerMin = 0.006f;  // whisper-1
constexpr bool kTerra = std::string_view(SCV_OPENAI_MODEL) == "gpt-6.1-terra";
constexpr int kResponseTokenLimit = 192;

Preferences prefs;
bool sdReady = false;

}  // namespace
