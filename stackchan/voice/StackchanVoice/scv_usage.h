#pragma once

namespace {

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
    prefs.putUInt("stt_ms", 0);
    prefs.putDouble("llm_usd", 0);
    prefs.putUInt("hits", 0);
    prefs.putUInt("web_calls", 0);
  }
}

double llmCostUsd() {
  // 旧ファームの当月分は、当時の単価で引き継ぐ。
  return prefs.getDouble("llm_usd", (prefs.getULong("in_tok", 0) * 0.27 +
                                    prefs.getULong("out_tok", 0) * 1.10) / 1e6);
}

double estimatedCostUsd() {
  return llmCostUsd() + prefs.getUInt("web_calls", 0) * 0.01 + prefs.getUInt("stt_ms", 0) / 60000.0 * kPriceSttPerMin;
}

void addUsage(uint32_t in_tok, uint32_t out_tok, uint32_t stt_ms) {
  rolloverIfNeeded();
  if (in_tok || out_tok) {
    double cost = (in_tok * (kTerra ? 1.0 : 0.15) + out_tok * (kTerra ? 5.0 : 0.60)) / 1e6;
    prefs.putDouble("llm_usd", llmCostUsd() + cost);
  }
  prefs.putULong("in_tok", prefs.getULong("in_tok", 0) + in_tok);
  prefs.putULong("out_tok", prefs.getULong("out_tok", 0) + out_tok);
  prefs.putUInt("stt_ms", prefs.getUInt("stt_ms", 0) + stt_ms);
}

void showUsage() {
  rolloverIfNeeded();
  float cost = estimatedCostUsd();
  float budget = SCV_MONTHLY_BUDGET_USD;
  char buf[256];
  snprintf(buf, sizeof(buf),
           "今月の使用量\n入力: %lu tok\n出力: %lu tok\nSTT: %.1f 分  キャッシュ: %lu 回\nWeb検索: %lu 回\n概算: $%.4f / $%.2f",
           prefs.getULong("in_tok", 0), prefs.getULong("out_tok", 0),
           prefs.getUInt("stt_ms", 0) / 60000.0f, prefs.getUInt("hits", 0), prefs.getUInt("web_calls", 0), cost, budget);
  showStatus(buf, cost > budget ? TFT_RED : TFT_GREEN);
}

bool isUsageQuery(const String& q) {
  String s = q;
  s.toLowerCase();
  return s.indexOf("usage") >= 0 || q.indexOf("使用量") >= 0 || q.indexOf("いくら") >= 0 ||
         q.indexOf("残高") >= 0;
}

}  // namespace
