#pragma once
#include <mutex>

namespace scv_render {
// Pause only between complete frames, after the drawing task releases LCD and
// settings locks. Suspending a FreeRTOS task mid-frame can strand those locks.
class FrameGate {
 public:
  bool beginFrame() {
    mutex.lock();
    if (!enabled) {
      mutex.unlock();
      return false;
    }
    return true;
  }
  void endFrame() { mutex.unlock(); }
  void pause() {
    std::lock_guard<std::mutex> guard(mutex);
    enabled = false;
  }
  void resume() {
    std::lock_guard<std::mutex> guard(mutex);
    enabled = true;
  }
  template <class Update>
  void betweenFrames(Update update) {
    std::lock_guard<std::mutex> guard(mutex);
    update();
  }

 private:
  std::mutex mutex;
  bool enabled = true;
};
}  // namespace scv_render
