// Exercise the device's actual reserve/settle paths and ArduinoJson conversions.
// Replace the board's NVS with a byte store, including interrupted writes.
#include <ArduinoJson.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <vector>

using std::max;
using std::min;
struct String : std::string {
  using std::string::string;
  int indexOf(const char* p) const { return find(p) == npos ? -1 : int(find(p)); }
  void toLowerCase() {}
};
std::string message;
void say(const char* text) { message = text; }
bool getLocalTime(std::tm* t, int) {
  const time_t now = time(nullptr) + 9 * 3600;
  *t = *gmtime(&now);
  return true;
}
uint32_t millis() { return 1234; }
struct {
  std::map<std::string, std::vector<uint8_t>> data;
  bool writable = true;
  bool isKey(const char* key) const { return data.count(key); }
  size_t getBytesLength(const char* key) const { return isKey(key) ? data.at(key).size() : 0; }
  size_t getBytes(const char* key, void* dst, size_t n) const {
    if (!n || getBytesLength(key) != n) return 0;
    memcpy(dst, data.at(key).data(), n);
    return n;
  }
  size_t putBytes(const char* key, const void* src, size_t n) {
    if (!writable) return 0;
    const auto* p = static_cast<const uint8_t*>(src);
    data[key].assign(p, p + n);
    return n;
  }
  unsigned getUInt(const char* key, unsigned fallback) const {
    unsigned v;
    return getBytes(key, &v, sizeof(v)) ? v : fallback;
  }
  unsigned getULong(const char* key, unsigned fallback) const { return getUInt(key, fallback); }
  double getDouble(const char* key) const {
    double v = 0;
    getBytes(key, &v, sizeof(v));
    return v;
  }
  void putUInt(const char* key, unsigned v) { putBytes(key, &v, sizeof(v)); }
} prefs;

struct Endpoint { bool tls; const char* model; };
const Endpoint kCloudLlm{true, "deepseek-ai/DeepSeek-V4.1-Flash-1214"};
const Endpoint kCloudStt{true, "gemini-3.5-flash-lite"};
constexpr double kPriceSttPerMin = 0.006;
bool isAbacus(const Endpoint& ep) { return ep.tls; }
bool isOpenCodeGo(const Endpoint&) { return false; }
bool isOpenAiChat(const Endpoint&) { return false; }
bool isDeepgramStt(const Endpoint&) { return false; }
constexpr uint32_t SCV_ABACUS_MONTHLY_CREDITS = 20000;
constexpr unsigned SCV_ABACUS_RENEWAL_DAY = 1, SCV_ABACUS_RENEWAL_MINUTE = 828;
constexpr double SCV_MONTHLY_BUDGET_USD = 10;
#include "../../../stackchan/voice/StackchanVoice/scv_usage.h"

static void restart() {
  budget = {};
  budgetError = false;
  loadBudget();
}
static void assertBudgetFitsBle() {
  JsonDocument doc;
  doc["id"] = 2147483647;
  doc["firmware"] = "stackchan-voice-remote-1";
  doc["ok"] = true;
  budgetJson(doc.as<JsonObject>());
  assert(measureJson(doc) <= 512 && doc["rust_ok"] == true);
  assert(doc["week_limit"] == 4000 && doc["month_limit"] == 16000);
  assert(doc["chat_model"] == kCloudLlm.model && doc["stt_model"] == kCloudStt.model);
}

int main() {
  prefs.putUInt("month", monthKey());
  const double old = 1.25;
  prefs.putBytes("llm_usd", &old, sizeof(old));
  loadUsageLedger();
  restart();
  assert(budget.usd == old && !budgetError);
  assertBudgetFitsBle();
  scv_budget::Request req;
  rustCoreReady = false;
  assert(!reserveBudget(req, kCloudLlm, 100, 0));
  restart();
  assert(reserveBudget(req, kCloudStt, 0, 1000));
  restart();
  assert(!budgetError && budget.weekly == 4000 && budget.held == 4000);
  assert(budget.usd > old);
  // Reproduce the observed response shapes without transmitting anything.
  JsonDocument doc;
  assert(!deserializeJson(doc, R"({"usage":{"prompt_tokens":52,"completion_tokens":5,"credits_used":0.08}})"));
  assert(reserveBudget(req, kCloudStt, 0, 1000));
  addUsage(req, kCloudStt, 52, 5, 1000, 0, doc["usage"]);
  assert(budget.held == 4000 && budget.weekly == 4008);
  assert(!deserializeJson(doc, R"({"usage":{"prompt_tokens":8,"completion_tokens":2,"credits_used":0.01}})"));
  assert(reserveBudget(req, kCloudLlm, 100, 0));
  addUsage(req, kCloudLlm, 8, 2, 0, 0, doc["usage"]);
  restart();
  assert(budget.weekly == 4009 && budget.monthly == 4009 && budget.held == 4000);
  assert(prefs.getDouble("llm_usd") == old);
  assert(!deserializeJson(doc, R"({"usage":{"credits_used":1}})"));
  assert(reserveBudget(req, kCloudLlm, 100, 0));
  addUsage(req, kCloudLlm, 0, 0, 0, 0, doc["usage"]);
  assert(budget.weekly == 4109);
  assert(reserveBudget(req, kCloudStt, 0, 1000));
  addUsage(req, kCloudStt, 0, 0, 1000);
  assert(budget.weekly == 8109 && budget.held == 8000);
  assertBudgetFitsBle();
  recordListening(ListeningOutcome::Empty);
  assert(usageJson(doc.to<JsonObject>(), 0, 0, false));
  assert(doc["budget_supported"] == true && doc["input_tokens"] == 60);
  assert(isUsageQuery("usage"));
  showUsage("usage");
  showBudget();
  assert(message.find("81.09") != std::string::npos);
  // Failed settlement leaves the full hold saved. A blocked request cannot overwrite it.
  assert(reserveBudget(req, kCloudLlm, 123, 0));
  prefs.writable = false;
  addUsage(req, kCloudLlm, 0, 0, 0);
  assert(budgetError && !reserveBudget(req, kCloudLlm, 100, 0));
  assertBudgetFitsBle();
  restart();
  assert(!budgetError && budget.held == 12000 && budget.weekly == 12109);
  assert(!reserveBudget(req, kCloudStt, 0, 1000));
  prefs.writable = true;
  restart();
  budget.weekly = budget.monthly = budgetLimits.weekly() - 3999;
  assert(!reserveBudget(req, kCloudLlm, 100, 0));
  assert(!reserveBudget(req, kCloudStt, 0, 1000));
  assertBudgetFitsBle();
  prefs.data[budgetKey].pop_back();
  restart();
  assert(budgetError && !reserveBudget(req, kCloudStt, 0, 1000));
  assert(reserveBudget(req, {false, "local"}, 100, 0));
}
