#pragma once
#include <cstdint>
#ifndef SCV_PLUGIN_MASK
#define SCV_PLUGIN_MASK 510
#endif
namespace scv_features {
constexpr uint32_t Microphone = 1u << 0;
constexpr uint32_t Camera = 1u << 1;
constexpr uint32_t Bluetooth = 1u << 2;
constexpr uint32_t Motion = 1u << 3;
constexpr uint32_t AiChat = 1u << 4;
constexpr uint32_t Memory = 1u << 5;
constexpr uint32_t AnswerCache = 1u << 6;
constexpr uint32_t History = 1u << 7;
constexpr uint32_t PromptCache = 1u << 8;
constexpr uint32_t Autonomy = 1u << 9;
constexpr uint32_t LiveVoice = 1u << 10;
constexpr uint32_t Mask = SCV_PLUGIN_MASK;
constexpr bool has(uint32_t feature) { return (Mask & feature) == feature; }
static_assert((Mask & ~2047u) == 0, "Unknown plugin");
static_assert(has(AiChat) || !(Mask & (Microphone | Memory | AnswerCache | History | PromptCache)), "AI chat dependency missing");
static_assert(!has(LiveVoice) || has(Microphone), "Live voice requires microphone");
}
