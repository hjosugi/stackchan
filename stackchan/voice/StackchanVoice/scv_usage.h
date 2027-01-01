#pragma once
#include <mutex>
#include "scv_usage_policy.h"
#include "scv_rust.h"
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
    if (index >= scv_usage::RetainedDays) return false;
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
  out["budget_supported"] = true;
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

constexpr scv_budget::Limits budgetLimits{SCV_ABACUS_MONTHLY_CREDITS, SCV_MONTHLY_BUDGET_USD};
constexpr const char* budgetKey = "budget_v1";
scv_budget::State budget;
bool budgetError = false, rustCoreReady = false;

void loadBudget() {
  rustCoreReady = rustCoreCheck();
  if (prefs.isKey(budgetKey)) {
    scv_budget::State saved;
    budgetError = prefs.getBytesLength(budgetKey) != sizeof(saved) ||
                  prefs.getBytes(budgetKey, &saved, sizeof(saved)) != sizeof(saved) ||
                  !scv_budget::valid(saved);
    if (!budgetError) budget = saved;
  } else {
    // バージョン更新で従来の月額をリセットしない。旧キーと日別の記録は残す。
    budget.month = prefs.getUInt("month", 0);
    budget.usd = monthlyLlmCostUsd() + monthlySttCostUsd();
    budgetError = !scv_budget::valid(budget);
    if (budgetError) budget = {};
  }
}

// usageMutex の中で呼ぶ。書けなかったら再起動後に再読込するまでクラウド送信を止める。
bool saveBudget(const scv_budget::State& next) {
  if (!scv_budget::valid(next) || prefs.putBytes(budgetKey, &next, sizeof(next)) != sizeof(next)) {
    budgetError = true;
    return false;
  }
  budget = next;
  return true;
}

scv_budget::Period budgetPeriod() {
  return scv_budget::period(time(nullptr), SCV_ABACUS_RENEWAL_DAY, SCV_ABACUS_RENEWAL_MINUTE);
}

const char* budgetMessage(scv_budget::Stop stop) {
  using scv_budget::Stop;
  switch (stop) {
    case Stop::Core: return "音声と予算の起動テストに失敗しました";
    case Stop::Clock: return "時計を合わせるまでクラウドを休むね";
    case Stop::Storage: return "予算を保存できないのでクラウドを休むね";
    case Stop::Dollars: return "今月の予算が足りないのでクラウドを休むね";
    case Stop::Week: return "今週の残りが少ないので Abacus を休むね";
    case Stop::Month: return "今月の残りが少ないので Abacus を休むね";
    default: return "";
  }
}

scv_budget::Stop budgetSnapshot(scv_budget::State& view, const scv_budget::Period& period, bool abacus) {
  std::lock_guard<std::mutex> guard(usageMutex);
  view = budget;
  if (!rustCoreReady) return scv_budget::Stop::Core;
  auto stop = budgetError ? scv_budget::Stop::Storage : scv_budget::advance(view, period);
  return stop == scv_budget::Stop::None ? scv_budget::check(view, budgetLimits, abacus, 0) : stop;
}

void budgetJson(JsonObject out) {
  scv_budget::State view;
  const auto period = budgetPeriod();
  const bool abacus = isAbacus(kCloudLlm) || isAbacus(kCloudStt);
  const auto stop = budgetSnapshot(view, period, abacus);
  out["rust_ok"] = rustCoreReady;
  out["reason"] = budgetMessage(stop);
  out["monthly_usd"] = view.usd;
  out["limit_usd"] = budgetLimits.monthlyUsd;
  if (abacus) {
    if (isAbacus(kCloudLlm)) out["chat_model"] = kCloudLlm.model;
    if (isAbacus(kCloudStt)) out["stt_model"] = kCloudStt.model;
    out["reserve"] = scv_budget::scv_budget_hold() / 100.0;
    out["week"] = view.week;
    out["week_used"] = view.weekly / 100.0;
    out["week_limit"] = budgetLimits.weekly() / 100.0;
    out["month_used"] = view.monthly / 100.0;
    out["month_limit"] = budgetLimits.monthly() / 100.0;
    out["week_held"] = view.held / 100.0;
    out["next_reset"] = period.nextReset;
  }
}

void showBudget() {
  scv_budget::State view;
  const bool abacus = isAbacus(kCloudLlm) || isAbacus(kCloudStt);
  const auto stop = budgetSnapshot(view, budgetPeriod(), abacus);
  if (stop == scv_budget::Stop::Core || stop == scv_budget::Stop::Clock || stop == scv_budget::Stop::Storage) {
    say(budgetMessage(stop));
    return;
  }
  char text[240];
  if (abacus) {
    snprintf(text, sizeof(text), "この本体は今週 %.2f / %.2f、今期 %.2f / %.2f クレジット。%s",
             view.weekly / 100.0, budgetLimits.weekly() / 100.0,
             view.monthly / 100.0, budgetLimits.monthly() / 100.0, budgetMessage(stop));
  } else {
    snprintf(text, sizeof(text), "この本体は今月 約 %.4f / %.2f ドル。%s",
             view.usd, budgetLimits.monthlyUsd, budgetMessage(stop));
  }
  say(text);
}

scv_usage::TokenRates chatRates(const Endpoint& ep) {
  if (isAbacus(ep)) return scv_usage::AbacusDeepSeekFlashRates;
  if (isOpenAiChat(ep))
    return strcmp(ep.model, "gpt-6.1-terra") == 0 ? scv_usage::TerraRates : scv_usage::Gpt4oMiniRates;
  return scv_usage::DeepSeekRates;
}

double audioCost(const Endpoint& ep, uint32_t ms) {
  double rate = kPriceSttPerMin;
  if (isDeepgramStt(ep)) rate = 0.0043;
  else if (isOpenAiChat(ep) && strcmp(ep.model, "gpt-transcribe") == 0) rate = 0.0045;
  return ms / 60000.0 * rate;
}

// 会話と録音の全経路で HTTP POST より先に呼ぶ。LAN の Whisper は cloud モードでも対象外。
bool reserveBudget(scv_budget::Request& request, const Endpoint& ep, size_t chatBytes, uint32_t sttMs) {
  if (!ep.tls) return true;
  request.abacus = isAbacus(ep);
  if (isOpenCodeGo(ep)) request.usdHold = 0.01;  // 精算には Go が返す実請求額を使う
  else if (sttMs && !request.abacus) request.usdHold = audioCost(ep, sttMs);
  else if (sttMs) request.usdHold = scv_usage::AbacusFlashLiteRates.cost(1024 + sttMs / 10, 0, 512);
  else request.usdHold = chatRates(ep).cost(chatBytes + 512, 0, 512);

  using scv_budget::Stop;
  Stop stop;
  {
    std::lock_guard<std::mutex> guard(usageMutex);
    request.before = budget;
    if (!rustCoreReady) stop = Stop::Core;
    else stop = budgetError ? Stop::Storage : scv_budget::advance(request.before, budgetPeriod());
    if (stop == Stop::None) stop = scv_budget::check(request.before, budgetLimits, request.abacus, request.usdHold);
    if (stop == Stop::None && !saveBudget(request.billed(-1, -1))) stop = Stop::Storage;
  }
  if (stop != Stop::None) say(budgetMessage(stop));
  return stop == Stop::None;
}

void addUsage(const scv_budget::Request& request, const Endpoint& ep, uint32_t in_tok, uint32_t out_tok,
              uint32_t stt_ms, uint32_t cached_tok = 0, JsonObjectConst usage = {}) {
  if (!ep.tls) return;
  double cost = -1;
  if (isOpenCodeGo(ep)) cost = usage["cost"] | -1.0;
  else if (stt_ms && !request.abacus) cost = audioCost(ep, stt_ms);
  else if (usage["prompt_tokens"].is<uint32_t>() && usage["completion_tokens"].is<uint32_t>()) {
    const auto rates = stt_ms ? scv_usage::AbacusFlashLiteRates : chatRates(ep);
    cost = rates.cost(in_tok, cached_tok, out_tok);
  }
  const double credits = usage["credits_used"] | -1.0;
  usageClockTick();
  std::lock_guard<std::mutex> guard(usageMutex);
  saveBudget(request.billed(cost, credits));
  if (usageToday) {
    auto& day = usageLedger.record(usageToday, {in_tok, min(cached_tok, in_tok), out_tok, stt_ms, stt_ms ? 0u : 1u});
    char key[12];
    snprintf(key, sizeof(key), "usage%02lu", static_cast<unsigned long>(usageToday % scv_usage::RetainedDays));
    usageSaveFailed = prefs.putBytes(key, &day, sizeof(day)) != sizeof(day);
  }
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
