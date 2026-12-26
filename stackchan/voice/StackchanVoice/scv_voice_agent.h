#pragma once

namespace {
enum class AgentPhase { Idle, Queued, Running, Answered };
std::mutex agentMutex;
AgentPhase agentPhase = AgentPhase::Idle;
uint32_t agentId = 0, agentStarted = 0;
String agentQuestion, agentAnswer, agentAction;
bool agentFromRemote = false;

bool queueAgent(String text, bool remote, bool* deferred) {
  // 「パソコン、」で始まる依頼だけを PC の Codex へ回す。かなの折りたたみは長さを変えない。
  const size_t prefix = scv_voice::pcRequestPrefixBytes(foldReading(text).c_str());
  if (!prefix) return false;
  text.remove(0, prefix);
  trimSpeech(text);
  if (!text.length()) { say("パソコンに たのみたいことを言ってね。"); return true; }
  if (text.length() > 280) { say("もう少しみじかく言ってね。"); return true; }
  bool busy;
  {
    std::lock_guard<std::mutex> lock(agentMutex);
    busy = agentPhase != AgentPhase::Idle;
    if (!busy) {
      agentQuestion = text;
      agentId = esp_random() | 1U;
      agentStarted = millis();
      agentPhase = AgentPhase::Queued;
      agentFromRemote = remote;
      if (deferred) *deferred = true;
    }
  }
  say(busy ? "まえの依頼を確認中だよ。" : "パソコンに聞いているよ。");
  return true;
}
bool agentCommand(const String& op, JsonObject in, JsonObject out) {
  std::lock_guard<std::mutex> lock(agentMutex);
  if (op == "agent_take") {
    if (agentPhase == AgentPhase::Queued) {
      agentPhase = AgentPhase::Running;
      out["job"] = agentId;
      out["question"] = agentQuestion;
    } else out["job"] = 0;
    return true;
  }
  const String action = in["action"] | "";
  const String answer = in["answer"] | "";
  if (agentPhase != AgentPhase::Running || (in["job"] | 0u) != agentId ||
      answer.isEmpty() || answer.length() > 240 || !(action == "sleep" || action == "wake" || action == "none")) return false;
  agentAnswer = answer;
  agentAction = action;
  agentPhase = AgentPhase::Answered;
  return true;
}
}  // namespace
