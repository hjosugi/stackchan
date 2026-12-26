#pragma once
#include <mutex>
#include "scv_usage_policy.h"
#include "scv_listening_policy.h"

namespace {
std::mutex usageMutex;
scv_usage::Ledger usageLedger;
scv_listening::Ledger listeningLedger;
using ListeningOutcome = scv_listening::Outcome;
uint32_t usageToday = 0, usageStarted = 0;
bool usageSaveFailed = false;
uint32_t currentUsageDay() {
  time_t now = time(nullptr);
  return now >= 1704067200 ? static_cast<uint32_t>((now + 9 * 3600) / 86400) : 0;
}
void loadUsageLedger() {
  for (uint32_t i = 0; i < scv_usage::RetainedDays; ++i) {
    char key[12];
    snprintf(key, sizeof(key), "usage%02lu", static_cast<unsigned long>(i));
    auto& day = usageLedger.days[i];
    if (prefs.getBytesLength(key) == sizeof(day)) prefs.getBytes(key, &day, sizeof(day));
    if (day.day % scv_usage::RetainedDays != i) day = {};
    snprintf(key, sizeof(key), "listen%02lu", static_cast<unsigned long>(i));
    scv_listening::Day saved;
    if (prefs.getBytesLength(key) == sizeof(saved) && prefs.getBytes(key, &saved, sizeof(saved)) == sizeof(saved))
      listeningLedger.restore(i, saved);
  }
  usageStarted = prefs.getUInt("usage_start", 0);
}
void recordListening(ListeningOutcome outcome) {
  std::lock_guard<std::mutex> guard(usageMutex);
  listeningLedger.record(currentUsageDay(), outcome);
}
void usageClockTick() {
  const uint32_t day = currentUsageDay();
  std::lock_guard<std::mutex> guard(usageMutex);
  usageToday = day;
  if (day && !usageStarted) {
    usageStarted = day;
    prefs.putUInt("usage_start", day);
  }
  listeningLedger.tick(day, millis(), [](uint32_t index, const scv_listening::Day& entry) {
    char key[12];
    snprintf(key, sizeof(key), "listen%02lu", static_cast<unsigned long>(index));
    return prefs.putBytes(key, &entry, sizeof(entry)) == sizeof(entry);
  });
}
scv_usage::Totals usageFor(uint32_t first, uint32_t last) {
  std::lock_guard<std::mutex> guard(usageMutex);
  return usageLedger.between(first, last);
}
bool usageJson(JsonObject out, uint32_t from, uint32_t to, bool listening) {
  std::lock_guard<std::mutex> guard(usageMutex);
  uint32_t today = usageToday, first = from ? scv_usage::toDay(from) : 0,
           last = to ? scv_usage::toDay(to) : today;
  if (!from && today) first = scv_usage::toDay(scv_usage::fromDay(today) / 100 * 100 + 1);
  if ((from && !first) || (to && !last) || (today && (first > last || last > today))) return false;
  out["from"] = scv_usage::fromDay(first);
  out["to"] = scv_usage::fromDay(last);
  out["today"] = scv_usage::fromDay(today);
  out["retained_from"] = today ? scv_usage::fromDay(today - scv_usage::RetainedDays + 1) : 0;
  out["time_ready"] = today != 0;
  // 全項目を1回で返すと BLE の512バイトに収まらないため、期間指定だけ共通にする。
  if (listening) {
    const auto stats = listeningLedger.between(first, last, today);
    out["recorded_from"] = scv_usage::fromDay(stats.first);
    out["recorded_days"] = stats.days;
    out["partial"] = today && stats.days < last - first + 1;
    out["save_error"] = listeningLedger.saveError();
    for (unsigned i = 0; i < stats.counts.size(); ++i) out[scv_listening::Keys[i]] = stats.counts[i];
    return true;
  }
  const auto total = usageLedger.between(first, last);
  out["listening_supported"] = true;
  out["recorded_from"] = scv_usage::fromDay(usageStarted);
  out["partial"] = today && first < max(usageStarted, today - scv_usage::RetainedDays + 1);
  out["input_tokens"] = total.input;
  out["cached_input_tokens"] = total.cached;
  out["output_tokens"] = total.output;
  out["stt_ms"] = total.sttMs;
  out["calls"] = total.calls;
  out["save_error"] = usageSaveFailed;
  return true;
}

// ---- usage / 予算 -----------------------------------------------------------

// 現在の年月キー（NVSにRTCが無い場合は0000固定でも良いが、可能ならNTPで更新）。
uint32_t monthKey() {
  struct tm t;
  if (getLocalTime(&t, 0)) {
    return (t.tm_year + 1900) * 100 + (t.tm_mon + 1);
  }
  return 0;
}

void rolloverIfNeeded() {
  uint32_t cur = monthKey();
  uint32_t saved = prefs.getUInt("month", 0);
  if (cur != 0 && cur != saved) {
    prefs.putUInt("month", cur);
    prefs.putULong("in_tok", 0);
    prefs.putULong("out_tok", 0);
    prefs.putULong("cached_tok", 0);
    prefs.putDouble("llm_usd", 0);
    prefs.putUInt("stt_ms", 0);
    prefs.putDouble("stt_usd", 0);
  }
}

double monthlyLlmCostUsd() {
  if (prefs.isKey("llm_usd")) return prefs.getDouble("llm_usd");
  // Migrate the current month's DeepSeek usage on the first chat after an upgrade.
  return scv_usage::DeepSeekRates.cost(prefs.getULong("in_tok", 0), 0, prefs.getULong("out_tok", 0));
}

double monthlySttCostUsd() {
  if (prefs.isKey("stt_usd")) return prefs.getDouble("stt_usd");
  // Previous builds priced the entire month's non-Go audio at the Whisper rate.
  return prefs.getUInt("stt_ms", 0) / 60000.0 * kPriceSttPerMin;
}

float estimatedCostUsd() {
  return monthlyLlmCostUsd() + monthlySttCostUsd();
}

void addUsage(uint32_t in_tok, uint32_t out_tok, uint32_t stt_ms, uint32_t cached_tok = 0,
              double reportedCostUsd = -1) {
  usageClockTick();
  {
    std::lock_guard<std::mutex> guard(usageMutex);
    if (usageToday) {
      auto& day = usageLedger.record(usageToday,
                                     {in_tok, min(cached_tok, in_tok), out_tok, stt_ms, stt_ms ? 0u : 1u});
      char key[12];
      snprintf(key, sizeof(key), "usage%02lu",
               static_cast<unsigned long>(usageToday % scv_usage::RetainedDays));
      usageSaveFailed = prefs.putBytes(key, &day, sizeof(day)) != sizeof(day);
    }
  }
  rolloverIfNeeded();
  if (stt_ms) {
    double rate = kPriceSttPerMin;
    if (isDeepgramStt(kCloudStt)) rate = 0.0043;
    else if (isOpenAiChat(kCloudStt) && strcmp(kCloudStt.model, "gpt-transcribe") == 0) rate = 0.0045;
    const double cost = reportedCostUsd >= 0 ? reportedCostUsd : stt_ms / 60000.0 * rate;
    prefs.putDouble("stt_usd", monthlySttCostUsd() + cost);
  } else if (reportedCostUsd >= 0) {
    prefs.putDouble("llm_usd", monthlyLlmCostUsd() + reportedCostUsd);
  } else if (in_tok || out_tok) {
    auto rates = scv_usage::DeepSeekRates;
    if (isOpenAiChat(kCloudLlm)) {
      rates = strcmp(kCloudLlm.model, "gpt-6.1-terra") == 0 ? scv_usage::TerraRates : scv_usage::Gpt4oMiniRates;
    }
    prefs.putDouble("llm_usd", monthlyLlmCostUsd() + rates.cost(in_tok, cached_tok, out_tok));
  }
  prefs.putULong("in_tok", prefs.getULong("in_tok", 0) + in_tok);
  prefs.putULong("out_tok", prefs.getULong("out_tok", 0) + out_tok);
  prefs.putULong("cached_tok", prefs.getULong("cached_tok", 0) + cached_tok);
  prefs.putUInt("stt_ms", prefs.getUInt("stt_ms", 0) + stt_ms);
}

void showUsage(const String& question) {
  const uint32_t today = currentUsageDay();
  if (!today) {
    say("時刻を同期してから使用量を確認してね。");
    return;
  }
  uint32_t first = scv_usage::toDay(scv_usage::fromDay(today) / 100 * 100 + 1);
  const char* period = "今月";
  if (question.indexOf("今日") >= 0 || question.indexOf("きょう") >= 0) {
    first = today;
    period = "今日";
  } else if (question.indexOf("7日") >= 0 || question.indexOf("一週間") >= 0 ||
             question.indexOf("1週間") >= 0) {
    first = today - 6;
    period = "7日間";
  } else if (question.indexOf("30日") >= 0) {
    first = today - 29;
    period = "30日間";
  }
  const auto total = usageFor(first, today);
  char text[240];
  snprintf(text, sizeof(text), "%sの使用量。入力%llu、うちキャッシュ%llu、出力%lluトークン。%s", period,
           static_cast<unsigned long long>(total.input), static_cast<unsigned long long>(total.cached),
           static_cast<unsigned long long>(total.output),
           first < usageStarted ? "日別記録を始めた後の分です。" : "");
  say(text);
}

bool isUsageQuery(const String& q) {
  String s = q;
  s.toLowerCase();
  return scv_usage::usageQuestion(s.c_str());
}

}  // namespace
