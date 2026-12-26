# AKFW source

[日本語](README.ja.md)

Source of AKFW 0.7.15 for the M5Stack StackChan K151 (CoreS3). How to use it: [AKFW firmware](../../docs/stackchan-voice-firmware.md).

```sh
task setup:stackchan       # writes .env (Wi-Fi, LLM, speech recognition, keys)
task stackchan:build       # build only
task stackchan:build:ci    # build with the public example header
task stackchan:flash:run   # write; needs the pinned device and a verified backup
```

## Files

| File | Role |
| --- | --- |
| `VERSION` | Firmware version |
| `plugins.json` | Plugin bits, names and dependencies |
| `build.sh` | Generates `stackchan_voice_secrets.h` from `.env` and builds into `.local/build/voice/` |
| `flash.sh` | Checks the device and backup, then writes the app and wake-word model |
| `wake-model.py` | Fetches the pinned WakeNet9 model, checks SHA-256, packs the `model` partition |
| `package-info.py` | Version, plugin mask, build and install records |
| `patch-avatar.py`, `StackchanVoice/vendor/Balloon.h` | Patches applied to the pinned M5Stack_Avatar |
| `lock.sh` | Serializes builds and writes |

`StackchanVoice/StackchanVoice.ino` is a single translation unit. It includes the `scv_*.h` modules in dependency order. Each `*_policy.h` is plain C++ with no Arduino dependency, tested on the PC by `pc/stackchan-control/tests/*_test.cpp`.

| Module | Role |
| --- | --- |
| `scv_behavior*.h` | Sleep, voice input, follow-up, autonomy, sensor-action settings (NVS) |
| `scv_sensor*.h` | Head touch, accelerometer, proximity and light; event detection and actions |
| `scv_conversation.h` | Answers to text, taps, calls and follow-up speech |
| `scv_audio.h`, `scv_mic*.h`, `scv_wakeword.h`, `scv_wake_policy.h` | Recording, speech detection, WakeNet9 and its RAM budget |
| `scv_chat*.h`, `scv_http.h`, `scv_cache.h` | LLM requests, HTTPS, answer cache |
| `scv_memory*.h`, `scv_personality.h` | Memories and mood |
| `scv_menu.h` | Device menu |
| `scv_display.h`, `scv_screen*.h`, `scv_render_policy.h` | Face, expressions, speech bubble |
| `scv_assistant.h`, `scv_voice_agent.h` | Device name, speaker name, requests to Codex on the PC |
| `scv_plugin.h`, `scv_features.h` | Plugin selection on the device, compiled-in plugins |
| `scv_remote*.h` | Wi-Fi and BLE remote API, servos, autonomy |
| `scv_video.h`, `scv_cloudface.h` | Face and camera images, RapidAPI face matching |
| `scv_usage*.h`, `scv_listening_policy.h`, `scv_device_info.h` | Usage and microphone outcome ledgers, battery and SD |
