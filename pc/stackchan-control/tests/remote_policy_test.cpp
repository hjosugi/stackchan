#include "../../../stackchan/voice/StackchanVoice/scv_mic_policy.h"
#include "../../../stackchan/voice/StackchanVoice/scv_remote_policy.h"
#include "../../../stackchan/voice/StackchanVoice/scv_screen_policy.h"
#include <cassert>
#include <initializer_list>
#include <limits>
int main() {
  using namespace scv_remote;
  int yaw = 100, pitch = 200, reads = 0;
  const int recover[] = {-1, 500, 490, 580};
  assert(readPositionPair([&](int) { return recover[reads++]; }, yaw, pitch));
  assert(reads == 4 && yaw == 490 && pitch == 580);
  reads = 0;
  const int fail[] = {1001, 500, 490, -1};
  assert(!readPositionPair([&](int) { return fail[reads++]; }, yaw, pitch));
  assert(reads == 4 && yaw == 490 &&
         pitch == 580); // No partial update or endless retry.
  reads = 0;
  assert(readPositionPair(
      [&](int id) {
        ++reads;
        return id == 1 ? 480 : 570;
      },
      yaw, pitch));
  assert(reads == 2 && yaw == 480 && pitch == 570);
  assert(validPose(-60, 0, 5));
  assert(kPitchHome == 0 && validPose(0, kPitchHome, 25));
  assert(validPose(60, 75, 45));
  assert(!validPose(60.1f, 45, 25));
  assert(!validPose(0, -0.1f, 25));
  assert(!validPose(0, 75.1f, 25));
  assert(!validPose(0, 45, 46));
  assert(!validPose(std::numeric_limits<float>::quiet_NaN(), 45, 25));
  assert(!validPose(0, std::numeric_limits<float>::infinity(), 25));
  assert(!expired(1000, 100));
  assert(expired(1001, 100));
  assert(!expired(300, UINT32_MAX - 100));
  assert(expired(900, UINT32_MAX - 100));
  float position = 0;
  for (int i = 0; i < 50; ++i)
    position = approach(position, 60, 0.5f);
  assert(position == 25); // 25 degrees/sec at 50 Hz, never a full jump.
  assert(approach(59.8f, 60, 0.5f) == 60);
  assert(approach(-59.8f, -60, 0.5f) == -60);
  assert(
      !arrived(-1.2f, 0, 0, 0, -.9f,
               0)); // Feedback can lead the ramp; still send the exact target.
  assert(arrived(0, 0, 0, 0, -.9f, .3f));
  assert(arrived(0, 0, 0, 0, -2.5f, 1.25f));
  assert(!arrived(0, 0, 0, 0, -3.1f, 0));
  assert(jsonPrefix("abc", 3, 2) == 2);
  assert(jsonPrefix("\"\\x", 3, 3) == 1);
  assert(jsonPrefix("\x01x", 2, 5) == 0);
  assert(jsonPrefix("\x01x", 2, 6) == 1);
  assert(jsonPrefix("あいう", 9, 4) == 3);
  assert(jsonPrefix("あいう", 9, 6) == 6);
  assert(jsonPrefix("あいう", 9, 9) == 9);
  assert(scv_mic::valid(100, 3, 1000));
  assert(scv_mic::valid(300, 5, 2000));
  assert(!scv_mic::valid(49, 3, 1000));
  assert(!scv_mic::valid(101, 3, 1000));
  assert(!scv_mic::valid(325, 3, 1000));
  assert(!scv_mic::valid(100, 0, 1000));
  assert(!scv_mic::valid(100, 6, 1000));
  assert(!scv_mic::valid(100, 3, 501));
  assert(!scv_mic::valid(100, 3, 5250));
  assert(scv_mic::valid(100, 3, 5000, 10000, 20000));
  assert(!scv_mic::valid(100, 3, 1000, 0, 8000));
  assert(!scv_mic::valid(100, 3, 1000, 4000, 21000));
  assert(scv_screen::valid(24, 280, 60));
  assert(!scv_screen::valid(13, 280, 60));
  assert(!scv_screen::valid(24, 300, 60));
  assert(!scv_screen::valid(24, 280, 0));
  assert(scv_mic::amplify(1000, 100) == 1000);
  assert(scv_mic::amplify(-1000, 50) == -500);
  assert(scv_mic::amplify(20000, 300) == 32767);
  assert(scv_mic::amplify(-32768, 300) == -32768);
  assert(scv_mic::threshold(3) == 550);
  assert(scv_mic::threshold(5) < scv_mic::threshold(1));
  // Higher sensitivity must lower the start level even in a quiet room.
  assert(scv_mic::speechStart(3, 50.0f) == 250);
  assert(scv_mic::speechStart(3, 20.0f) == 183);
  assert(scv_mic::speechStart(3, 300.0f) == 550);
  assert(scv_mic::speechStart(4, 50.0f) == 150);
  assert(scv_mic::speechStart(5, 50.0f) == 125);
  assert(scv_mic::speechStart(5, 300.0f) == 450);
  assert(scv_mic::speechContinue(250, 50.0f) == 125);
  assert(scv_mic::speechContinue(550, 50.0f) == 275);
  assert(scv_mic::speechContinue(550, 200.0f) == 350);
  assert(scv_mic::speechContinue(350, 218.0f) == 350);
  // 話し終わりの無音（既定1秒）は、最後の声から0.3秒だけ残して送る。
  assert(scv_mic::spokenSamples(48000, 30000, 16000) == 34800);
  assert(scv_mic::spokenSamples(32000, 30000, 16000) == 32000);  // 録った長さは超えない
  assert(scv_mic::spokenSamples(0, 0, 16000) == 0);
  // The floor follows quiet quickly and loud sounds slowly.
  float floor = 100.0f;
  for (int i = 0; i < 40; ++i) floor = scv_mic::nextNoiseFloor(floor, 40);
  assert(floor < 42.0f);
  floor = scv_mic::nextNoiseFloor(floor, 3000);
  assert(floor < 55.0f);
  assert(scv_mic::menuRow(20, 31) == 0);
  assert(scv_mic::menuRow(20, 191) == 4);
  for (int y : {0, 27, 29, 64, 69, 230, 239})
    assert(scv_mic::menuRow(200, y) == -1);
  assert(scv_mic::menuRow(0, 31) == -1);
}
