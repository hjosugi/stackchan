#include "../../../stackchan/voice/StackchanVoice/scv_render_policy.h"
#include <cassert>
#include <chrono>
#include <future>

int main() {
  using namespace std::chrono_literals;
  scv_render::FrameGate gate;
  assert(gate.beginFrame());
  std::promise<void> waiting;
  auto started = waiting.get_future();
  auto paused = std::async(std::launch::async, [&] {
    waiting.set_value();
    gate.pause();
  });
  started.wait();
  // A menu must not acquire the display while a frame still owns it.
  assert(paused.wait_for(25ms) == std::future_status::timeout);
  gate.endFrame();
  assert(paused.wait_for(1s) == std::future_status::ready);
  paused.get();
  assert(!gate.beginFrame());
  bool updated = false;
  gate.betweenFrames([&] { updated = true; });
  assert(updated);
  assert(!gate.beginFrame());
  gate.resume();
  assert(gate.beginFrame());
  gate.endFrame();
}
