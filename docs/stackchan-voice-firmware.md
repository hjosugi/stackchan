# AKFW firmware

[日本語](ja/stackchan-voice-firmware.md)

AKFW 0.7.17 runs on the M5Stack StackChan K151 (CoreS3). It shows a face, answers in a speech bubble, and takes commands from the [admin page](stackchan-control.md) over Wi-Fi or Bluetooth. Replies come from a cloud or LAN LLM. The device speaker is not used.

## Plugins

Choose plugins on the admin page under ランチャー → 本体に入れる機能 (Launcher → features), then write them to the device over USB. The face, speech bubble, display settings, sleep, sensor actions and device info are always included.

| Plugin (admin label) | Default | Adds |
| --- | --- | --- |
| カメラ (camera) | on | Camera view on the admin page; PC-less face matching |
| Bluetooth接続 | on | BLE control from the PC. Video still needs Wi-Fi |
| 首の操作 (neck) | on | Servos, joystick, home, stop on connection loss |
| AI会話 (AI chat) | on | Sends text to the LLM |
| 記憶 (memory) | on | Up to 8192 memories that strengthen when recalled and fade when unused |
| 回答キャッシュ (answer cache) | on | Reuses an identical request's answer from SD (64 slots, 1 hour) |
| 会話履歴 (history) | on | Keeps the last 4 turns |
| プロンプトキャッシュ最適化 | on | Puts the fixed instructions first so API-side caching can hit |
| タップして音声入力 (voice input) | off | Device microphone and speech recognition |
| 自律動作 (autonomy) | off | Idle face reactions and small neck moves |
| ライブ音声会話 (live voice) | off | Wake word and calling by name. Needs voice input |

Memory, answer cache, history, prompt cache and voice input need AI chat.

## Set up, build and flash

Connect only one StackChan by USB and keep the space around the head clear.

```sh
nix develop
task arduino:setup                 # pinned Arduino core and libraries in .local/
task setup:stackchan               # Wi-Fi, LLM, speech recognition, keys, budget, face matching
task device:init
task device:select MODEL=stackchan
task device:grant
task device:backup:run             # full 16 MB flash backup with SHA-256
task stackchan:build
task stackchan:flash:run
task stackchan:status              # compare version and build ID with the install record
```

Settings go to `stackchan/voice/.env` (not tracked). The root `.env` may hold `OPENGO=` and `RAPIDAPI=`. `build.sh` generates `stackchan_voice_secrets.h` from them. `task stackchan:build:ci` compiles with the public example header only. Flashing stops unless the target device, the verified backup and both permission flags match. See [Safe device workflow](safe-workflow.md).

## Talk to it

| Input | Works when |
| --- | --- |
| Text on the admin page | AI chat is installed |
| Tap the screen | 本体の音声入力 (voice input) is 画面のタップで聞く or 画面のタップと呼びかけで聞く |
| Touch the head | The head-touch action is 起きて聞く (default) and voice input is not OFF |
| Say the name, e.g. 「スタックチャン、今日は何曜日？」 | Live voice is installed and voice input includes 呼びかけ |
| Say 「ハイ、スタックチャン」, then speak | Same as above |

「ハイ、スタックチャン」 is detected on the device by esp-sr WakeNet9 (`wn9_histackchan_tts3`). The build fetches the model, checks its SHA-256, and the flash writes it to the `model` partition. By default, to answer the name alone, the device sends every utterance to speech recognition and replies only when the text starts with the name. Brief noises under about 0.2 s are discarded.

Normal hands-free listening keeps the start of the call and checks for about 0.2 seconds of speech within half a second. This keeps widely spaced knocks from adding up to an utterance. When a nearly constant sound such as a fan lasts about 1.3 seconds, the device updates its estimate of the room level and returns to listening even if the sound briefly dips.

A brief noise alone will not show the listening bubble, turn on the recording lights or brighten the sleeping display. These cues wait for sustained speech with changes in volume. Speech with little variation may still go to transcription without the recording cue. See the [microphone settings](stackchan-control.md#microphone) for the level and latest result.

In the default mode, if the model is missing or internal RAM is low, the microphone keeps listening for speech and the device checks the transcript for its name. Local detection resumes when enough RAM is available. With the admin app running, use `task stackchan:status` to see the current listening mode and the number of local detections since boot. This count excludes calls recognized from transcripts.

AKFW 0.7.16 adds experimental [Unit Mini PDM input](stackchan-control.md#microphone) on PORT.B. Without Wi-Fi, connect the registered device over USB, close the menu and run these commands while the device is listening for calls.

```bash
./scripts/stackchan-mic.sh status
./scripts/stackchan-mic.sh pdm_b
```

`status` reports settings, recent levels and today's outcome counts. `pdm_b` saves the input selection and runs a local level test. Speak when 話してね appears and compare `peak` with `room`. Use `level` to measure again or `internal` to switch back. Test audio stays on the device. Normal listening resumes after the test.

For on-device wake detection only, open 呼ばれた後の会話 and set 音声送信 to 合図の後だけ. Say 「ハイ、スタックチャン」 and wait for 「どうぞ…」 before each request. Standby speech stays on the device even if the wake model is unavailable. See the [admin page](stackchan-control.md) for trigger and light settings.

In the default mode after a call or a spoken conversation, 呼ばれた後の会話 (follow-up) decides whether the name is needed:

| Follow-up | Answers without the name |
| --- | --- |
| 毎回名前で呼ぶ | Never |
| 応答継続 (default) | Within 1, 3 (default), 5 or 10 minutes after each reply, up to 60 minutes after the call |
| 絶対応答継続 | Until calls are turned off or the device restarts |

While answering without the name, it replies to every voice it hears, including TV and nearby talk.

The device answers these locally, without the LLM:

| Say or type | Result |
| --- | --- |
| 「…って覚えて」 | Saves a pinned memory |
| 「今日の使用量」「usage」 | Token and speech-recognition usage, estimated cost |
| 電池・SD・本体情報・プラグインを尋ねる | Measured battery, SD space, version, installed plugins |
| 「今何時」「今日は何日」 | Device clock |
| 「パソコン、…」 | Sends the request to Codex on the PC ([admin page](stackchan-control.md)) |
| 「顔を覚えて、なまえ」 | PC-less face registration (below) |

## Sensor actions

Each sensor event runs one action. Set them on the device (長押し → 会話 → 呼ばれた後の会話・自律動作へ → 自律動作の設定へ → センサーの動作へ) or on the admin page (設定 → センサーの動作).

| Event (admin label) | Sensor | Detected when | Default |
| --- | --- | --- | --- |
| 頭をタッチ | Head touch (Si12T) | A short touch is released | 起きて聞く |
| 頭をなでる | Head touch | Front, middle and back are touched in order, either way, within 0.1–1 s | よろこぶ |
| 頭を長くさわる（1.5秒） | Head touch | The head is held for 1.5 s | よろこぶ |
| 本体をゆらす | Accelerometer (BMI270) | Three swings of 0.7 G or more within 1.5 s. A drop also counts | おどろく |
| 顔の前に手をかざす | Proximity (LTR-553ALS) | Two readings in a row are 80 above the resting level | 起きる |
| 部屋が暗くなる（10秒） | Light (LTR-553ALS) | 1 lux or less for 10 s | なにもしない |
| 部屋が明るくなる（3秒） | Light | 3 lux or more for 3 s | なにもしない |

| Action | Does |
| --- | --- |
| なにもしない | Nothing |
| 起きて聞く | Wakes and records speech, like a screen tap. Needs voice input |
| 起きる | Wakes with 「おはよう！」 or a similar line. If awake, looks up with 「なに？」 or a similar line. Five lines each, never the same one twice in a row |
| よろこぶ | Happy face and a nod |
| おどろく | Surprised face, 「わっ！」 |
| 眠る | Goes to sleep |
| ことばで返す | The LLM replies to the event in one line. Needs AI chat |

- The same event acts at most once every 1.5 s; ことばで返す at most once every 15 s. The same action from a different event waits as long too, so a hand that passes the face on its way to the head gets one answer.
- Events are ignored while the device menu is open.
- A head tap set to 起きる can run at the front of the queue while waiting for HTTP, including speech recognition. Touch, shake and hand events that waited more than 5 s behind other work are dropped. Light events and 試す are kept.
- Lux is measured through the front window, so room light reads only a few lux.
- Nothing triggers during the first second after boot, and the brightness at startup never triggers an event.
- A sensor that is not found shows センサーなし on the device and センサーが見つかりません on the admin page.
- The screen tap is set by 本体の音声入力, not here.

## Device menu

Hold the screen for 700 ms. Tap a row to change its value; the next value after the last returns to the first. とじる saves and returns to the face.

| Tab | Rows |
| --- | --- |
| 会話 | LLM (cloud / local), voice input, history, follow-up → autonomy → sensor actions |
| マイク | Gain, sensitivity, recording times, input (built-in or PORT.B PDM), reset gain, sensitivity and times |
| 表示 | Font size, bubble width, scroll speed → sleep settings, sleep now |
| 情報 | Battery, SD, usage by period, plugin selection and install over the PC |
| 記憶 | Memory on/off, browse and delete memories, organize now, what to do above 75% |

## LLM and speech recognition

`task setup:stackchan` chooses the cloud LLM and where device recordings go. The 会話先 row in the device menu switches between cloud and local (a LAN server).

| LLM | Setup choice |
| --- | --- |
| DeepSeek | 1 |
| OpenAI (GPT) | 2 |
| OpenCode Go | 3 |
| local | OpenAI-compatible server on the LAN (`LOCAL_HOST`, `LOCAL_LLM_PORT`) |

| Speech recognition | Setup choice | Settings |
| --- | --- | --- |
| Automatic | 0 | OpenCode Go when chatting through Go, otherwise `STT_HOST` |
| OpenCode Go | 1 | `OPENCODE_API_KEY` or root `OPENGO`, `OPENCODE_STT_MODEL` |
| OpenAI | 2 | `OPENAI_API_KEY` (shared with GPT chat) |
| Deepgram (Nova-3, Japanese) | 3 | `DEEPGRAM_API_KEY` |
| Whisper on the LAN | 4 | `LOCAL_HOST`, `LOCAL_STT_PORT`, `LOCAL_STT_MODEL` |
| Compatible API | 5 | `STT_HOST`, `STT_MODEL`, `STT_API_KEY` |

The LAN server must accept a multipart WAV at `/v1/audio/transcriptions`. In local mode both chat and speech recognition use the LAN.

OpenCode Go uses one key for chat and transcription. Models are set in `stackchan/voice/.env`:

| Use | `.env` key | Default | Other models |
| --- | --- | --- | --- |
| Chat | `OPENCODE_MODEL` | `deepseek-v4.1-flash` | `glm-5.3-flash`, `hy4-flash` |
| Transcription | `OPENCODE_STT_MODEL` | `gemini-4-argon` | `mimo-v2.6-flash` (enable it in the Go console first) |

Cloud HTTPS checks certificates against the CA bundle, so the clock must sync over NTP after boot. The usage ledger adds only the cost Go actually charged. Answers get ［予算超過］ once the estimated monthly cost passes the budget set in setup.

## PC-less face matching

Uses the RapidAPI [AI All-in-One](https://ai-engine.net/apis/all-in-one) service and needs the camera plugin. Put the key in the root `.env` as `RAPIDAPI=` or enter it in setup, answer `y` to 顔照合を使う?, and flash.

| Say | Result |
| --- | --- |
| 「顔を覚えて、なまえ」「なまえの顔を覚えて」 | Registers the person in front of the camera 1.5 s later (up to 8) |
| 「わたしはだれ？」 | Matches now and answers |
| 「なまえの顔を忘れて」 | Deletes that person on RapidAPI and the device |
| 「顔をぜんぶ忘れて」 | Deletes the whole RapidAPI gallery |

- When a spoken conversation starts, one camera image is matched. Only a similarity of 90 or more adds a name, and the result is reused for 10 minutes. A result from the PC admin page takes priority.
- Each call costs 2 credits, failures included. The device stops matching when 6 credits remain for registration and deletion (free plan: 50 credits a month).
- Only camera images are sent. Names stay on the device; RapidAPI sees a random ID.
- There is no liveness check. Do not use it for authentication.

## Neck

- Yaw ±60°, pitch 0–75°, speed 5–45 °/s.
- The neck does not move at boot. It moves only after a command.
- It stops 900 ms after the last command from the admin page.
- The firmware reads the factory servo calibration and never rewrites it.

## Remote API

The PC admin page is the client. Wi-Fi uses `POST /api/remote` on port 80 (mDNS `stackchan-voice.local`). Bluetooth uses the `Stackchan Remote` GATT service, one PC at a time. Requests and replies are JSON of 512 bytes or less and carry the 64-character token from `.local/stackchan-remote-token`. Face and camera images are served on port 8081 with the same token.

| Group | Operations |
| --- | --- |
| Neck | `status`, `move`, `home`, `stop`, `heartbeat` |
| Chat | `chat`, `chat_status`, `chat_reset`, `history` |
| Settings | `behavior_settings`, `behavior_config` (optional `sensor_actions`, 7 values), `mic_settings`, `mic_config` (optional `source` of `internal` or `pdm_b`), `screen_settings`, `screen_config`, `assistant_settings`, `assistant_config` |
| State | `sleep`, `wake`, `autonomy_pause`, `autonomy_resume`, `hardware`, `usage`, `listening_stats` |
| Timer | `timer` accepts `action` values `status`, `start`, `pause`, `resume`, `cancel` or `snooze`. Changes require the current `revision`. Starting also takes `seconds` and `label` (72 bytes max). See [device timer](stackchan-control.md#device-timer-and-reminders). |
| Selected microphone test | `mic_calibrate` (set `level_only` to true for levels or false for a phrase), read `calibration` in `mic_settings`, cancel before sending with `mic_cancel` and `trial_id` |
| Sensors | `sensors` (readings and last event), `sensor_test` (runs the saved action for one event) |
| Memory | `memory`, `memory_delete`, `memory_organize`, `memory_summary`, `memory_config`, `brain` |
| PC | `speaker`, `agent_take`, `agent_reply`, `device_update`, `device_update_ack` |

## Storage

| Data | Place |
| --- | --- |
| Settings, history, usage ledger | NVS |
| Memories | `memory` partition (9 MB, LittleFS) |
| Wake-word model | `model` partition |
| Conversation log, answer cache | SD card (FAT32), when mounted |

Settings saved by earlier AKFW versions are carried over on first boot.

## Known limitations

- The device speaker is not used. The admin page can read replies aloud in the browser.
- Calling by name sends each detected utterance for recognition by default. 合図の後だけ keeps standby audio on the device.
- While the device fetches a reply over HTTPS, it does not listen for calls. Listening resumes about 2 s later.
- There is no two-way voice streaming.
- Organizing a nearly full memory blocks remote control while it runs.
- A sleep request from the admin page is ignored while the device menu is open.
- SD cards must be FAT32. exFAT is not supported.
- Sensor thresholds are fixed in the firmware (`scv_sensor_policy.h`).
