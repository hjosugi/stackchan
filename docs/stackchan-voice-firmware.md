# AKFW firmware

[日本語](ja/stackchan-voice-firmware.md)

AKFW 0.8.0 is Rust firmware for the M5Stack StackChan K151 (CoreS3). It shows a face and answers in a speech bubble. The [admin page](stackchan-control.md) works over Wi-Fi or Bluetooth. The [Rust MCP server](stackchan-mcp.md) uses Wi-Fi. See [K151 wiring and official references](hardware-inventory.md).

## Plugins

Choose plugins on the admin page under ランチャー → 本体に入れる機能 (Launcher → features), then write them to the device over USB. The face, speech bubble, display settings, sleep, sensor actions and device info are always included.

| Plugin (admin label) | Default | Adds |
| --- | --- | --- |
| カメラ (camera) | on | Camera view on the admin page; PC-less face matching |
| Bluetooth接続 | on | BLE control from the PC. Video still needs Wi-Fi |
| 首の操作 (neck) | on | Servos, joystick, home, stop on connection loss |
| AI会話 (AI chat) | on | Sends text to the LLM |
| 記憶 (memory) | on | Up to 8192 memories that strengthen when recalled and fade when unused |
| 回答キャッシュ (answer cache) | on | With history enabled, reuses an identical request from RAM (8 entries, 1 minute) or SD (64 slots, 1 hour) |
| 会話履歴 (history) | on | Keeps the last 4 turns |
| プロンプトキャッシュ最適化 | on | Puts the fixed instructions first so API-side caching can hit |
| タップして音声入力 (voice input) | off | Device microphone and speech recognition |
| 自律動作 (autonomy) | off | Idle face reactions and small neck moves |
| ライブ音声会話 (live voice) | off | Wake word and calling by name. Needs voice input |

Memory, answer cache, history, prompt cache and voice input need AI chat.

## Set up, build and flash

Connect only one StackChan by USB and keep the space around the head clear.

The first build downloads the pinned ESP32-S3 Rust compiler and library sources, verifies SHA-256 and extracts them to `.local/esp-rust/`. Your system Rust settings stay unchanged.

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

Save settings in the Git-ignored `stackchan/voice/.env`. The root `.env` can also hold `ABACUS_API_KEY=`, `OPENGO=` and `RAPIDAPI=`. The build generates a header and Rust settings under `.local/`. Keep personalized images, generated files and backups private. `task stackchan:build:ci` uses the public example. The [guarded workflow](safe-workflow.md) checks board identity, backup and explicit flash flags.

## Talk to it

| Input | Works when |
| --- | --- |
| Text on the admin page | AI chat is installed |
| Tap the screen | 本体の音声入力 (voice input) is 画面のタップで聞く or 画面のタップと呼びかけで聞く |
| Touch the head | The head-touch action is 起きて聞く (default) and voice input is not OFF |
| Say the name, e.g. 「スタックチャン、今日は何曜日？」 | Live voice is installed, voice includes 呼びかけ, normal transcription mode |
| Say 「ハイ、スタックチャン」, then speak | Live voice is installed and voice includes 呼びかけ |

「ハイ、スタックチャン」 is detected on the device by esp-sr WakeNet9 (`wn9_histackchan_tts3`). The build fetches the model, checks its SHA-256, and the flash writes it to the `model` partition. By default, to answer the name alone, the device sends every utterance to speech recognition and replies only when the text starts with the name. Brief noises under about 0.2 s are discarded.

Normal hands-free listening keeps the start of the call and checks for about 0.2 seconds of speech within half a second. This keeps widely spaced knocks from adding up to an utterance. When a nearly constant sound such as a fan lasts about 1.3 seconds, the device updates its estimate of the room level and returns to listening even if the sound briefly dips.

The [mic settings](stackchan-control.md#microphone) show normal mode levels and the most recent decision. When voice lights are enabled, the LEDs indicate recording. Sending a recording for recognition requires a separate voice check.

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
| 「今日の使用量」「usage」 | Token usage for the selected period |
| 「予算」「今週の予算」 | Current device budget. A typed request stays on the device |
| 電池・SD・本体情報・プラグインを尋ねる | Measured battery, SD space, version, installed plugins |
| 「今何時」「今日は何日」 | Device clock |
| 「パソコン、…」 | Sends the request to Codex on the PC ([admin page](stackchan-control.md)) |
| Speak 「顔を覚えて、なまえ」 | Prepares an enrollment name. Confirm on the device before sending an image |

## Sensor actions

Choose an action for each event in the admin page under 設定 → センサーの動作 or on the device under 会話 → 呼ばれた後の会話・センサーへ → 自律動作・センサーへ → センサーの動作へ.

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
| ことばで返す | Displays a short local phrase for the event with no LLM request |

- The same event acts at most once every 1.5 s; ことばで返す at most once every 15 s. The same action from a different event waits as long too, so a hand that passes the face on its way to the head gets one answer.
- Events are ignored while the device menu is open.
- Taps, shakes, hand gestures and test events expire after five seconds. Pending recording requests are dropped during other work. Only the latest change in lighting is kept.
- A failed read discards that sensor’s pending gestures and events. For a sensor already in use, AKFW checks its configuration and reads it again on the next sample (20 ms for touch on the head or acceleration, 100 ms for proximity and light). If that fails, it retries initialization every five seconds for that sensor alone. The admin page distinguishes failed reads since boot from current availability.
- Events are suppressed for the first second after detection or recovery. Release the head or screen before touching again after reconnection.
- The front window attenuates light. The first reading establishes a baseline and cannot trigger a brightness event by itself.
- Unavailable sensors show 未接続 on the device. The admin page disables their 試す buttons and preserves their action settings.
- The screen tap is set by 本体の音声入力, not here.

## Device menu

Hold the screen for 700 ms to open the menu. Tap a row to advance and save its setting. Tap とじる to return to the face.

| Tab | Rows |
| --- | --- |
| 会話 | LLM (cloud / local), voice input, history, follow-up → autonomy → sensor actions |
| マイク | Gain, sensitivity, recording times, input (built-in or PORT.B PDM), reset gain, sensitivity and times |
| 表示 | Font size, bubble width, scroll speed → sleep settings, sleep now |
| 情報 | Battery, SD, timer, usage, budget and plugin installation via PC |
| 記憶 | Browse, delete a selected memory, organize and manage registered faces |

## LLM and speech recognition

`task setup:stackchan` chooses the cloud LLM and where device recordings go. The 会話先 row in the device menu switches between cloud and local (a LAN server).

| LLM | Setup choice |
| --- | --- |
| DeepSeek | 1 |
| OpenAI (GPT) | 2 |
| OpenCode Go | 3 |
| Abacus RouteLLM (DeepSeek V4.1 Flash) | 4 |
| local | OpenAI-compatible server on the LAN (`LOCAL_HOST`, `LOCAL_LLM_PORT`) |

| Speech recognition | Setup choice | Settings |
| --- | --- | --- |
| Automatic | 0 | Same service as chat for OpenCode Go and Abacus, otherwise `STT_HOST` |
| OpenCode Go | 1 | `OPENCODE_API_KEY` or root `OPENGO`, `OPENCODE_STT_MODEL` |
| OpenAI | 2 | `OPENAI_API_KEY` (shared with GPT chat) |
| Deepgram (Nova-3, Japanese) | 3 | `DEEPGRAM_API_KEY` |
| Whisper on the LAN | 4 | `LOCAL_HOST`, `LOCAL_STT_PORT`, `LOCAL_STT_MODEL` |
| Compatible API | 5 | `STT_HOST`, `STT_MODEL`, `STT_API_KEY` |
| Abacus RouteLLM (Gemini 3.5 Flash Lite) | 6 | `ABACUS_API_KEY` |

The LAN server must accept a multipart WAV at `/v1/audio/transcriptions`. In local mode both chat and speech recognition use the LAN.

For Abacus, set `CLOUD_LLM_PROVIDER=abacus` and `STT_PROVIDER=abacus` in `stackchan/voice/.env`. Store `ABACUS_API_KEY` there or in the root `.env`. Keep any existing Go settings and flash the firmware after changing providers.

The firmware selects [DeepSeek V4.1 Flash](https://routellm-apis.abacus.ai/opensource) (`deepseek-ai/DeepSeek-V4.1-Flash-1214`) for chat and `gemini-3.5-flash-lite` for [transcription](https://abacus.ai/help/developer-platform/route-llm/chat-completions/audio). This works without a custom router. A failed request does not automatically switch to OpenCode Go.

Ordinary chat uses up to two recent exchanges and two relevant memory excerpts. It skips excerpts already present in those turns and limits output to 192 tokens each for chat and transcription. `chat_once` sends only the question.

OpenCode Go uses one key for chat and transcription. Models are set in `stackchan/voice/.env`:

| Use | `.env` key | Default | Other models |
| --- | --- | --- | --- |
| Chat | `OPENCODE_MODEL` | `deepseek-v4.1-flash` | `glm-5.3-flash`, `hy4-flash` |
| Transcription | `OPENCODE_STT_MODEL` | `gemini-4-argon` | `mimo-v2.6-flash` (enable it in the Go console first) |

Cloud HTTPS checks certificates against the CA bundle, so the clock must sync over NTP after boot.

### Limit cloud requests from this device

`MONTHLY_BUDGET_USD` in `stackchan/voice/.env` sets an estimated calendar-month limit in Japan time. Before sending a chat or transcription, the device checks the estimated cost. It stops sending if the remaining budget is insufficient, the clock is unsynchronized or the budget cannot be saved. A value of zero disables cloud chat and transcription. Cached answers and LAN services remain available.

For Abacus, set `ABACUS_MONTHLY_CREDITS` to the plan allowance and `ABACUS_RENEWAL_JST` to the renewal day and time. For example, `01T12:00` means noon on the first of each month in Japan. A plan with 20,000 credits gives this device 80%, or 16,000 credits, split into four windows of 4,000. The first three last seven days each. The fourth runs until renewal. Unused credits do not carry forward.

- The device reserves 40 credits before sending and settles against `usage.credits_used` in the response. If fewer than 40 remain, it stops sending. Interrupted requests and missing amounts retain their reservation across reboots.
- See 情報・利用枠 or run `task stackchan:status`. Asking by voice still consumes transcription credits.
- The guard covers Abacus chat, transcription and explicit speech requests from this board. Other devices and web activity are outside its ledger. The final cost is available only after the reply. A request costing more than its reservation could cross the local limit. Dollar totals are estimates.
- The [Abacus billing FAQ](https://abacus.ai/help/chatllm-ai-super-assistant/faqs/billing) excludes the RouteLLM API from unlimited use of individual ChatLLM models. The firmware cannot disable purchases or overage billing on the account. Check your plan terms and usage log.

## PC-less face matching

The camera plugin, `FACE_ID=1` and [AI All-in-One on RapidAPI](https://ai-engine.net/apis/all-in-one) are required. Enrollment and matching send an image to a separate service with its own fees and quota.

1. Say 「顔を覚えて、なまえ」 to stage an enrollment name.
2. Hold the screen and open 記憶 → 顔の登録・確認へ. Choose the staged name to enroll, 顔写真を照合する to match once, or select a person and 選んだ登録の削除を確認 to remove the registration.
3. Review the destination or selected person and tap 実行する. Remote records use opaque IDs. Names stay on the board. Up to eight registrations are supported.

Starting a conversation does not take a picture. 「わたしはだれ」 uses the last recognized person held locally. Do not use face matching for authentication.

## Neck

- Yaw ±60°, pitch 0–75° (minimum target 3°), speed 5–45°/s.
- The neck does not move at boot. It moves only after a command.
- It stops 900 ms after the last command from the admin page.
- The firmware reads the factory servo calibration and never rewrites it.

## Remote API

The PC admin page is the client. Wi-Fi uses `POST /api/remote` on port 80 (mDNS `stackchan-voice.local`). Bluetooth uses the `Stackchan Remote` GATT service, one PC at a time. Requests and replies are JSON of 512 bytes or less and carry the 64-character token from `.local/stackchan-remote-token`. Face and camera images are served on port 8081 with the same token.

| Group | Operations |
| --- | --- |
| Neck | `status`, `move`, `home`, `stop`, `heartbeat` |
| Chat | `chat`, `chat_once`, `chat_status`, `chat_reset`, `history`, `listen`, `speak` |
| Display and diagnostics | `notify`, `set_face`, `set_led`, `sound`, `diagnostics`, `stacks` |
| Settings | `behavior_settings`, `behavior_config` (optional `sensor_actions`, 7 values), `mic_settings`, `mic_config` (optional `source` of `internal` or `pdm_b`), `screen_settings`, `screen_config`, `assistant_settings`, `assistant_config` |
| State | `sleep`, `wake`, `autonomy_pause`, `autonomy_resume`, `hardware`, `usage`, `budget`, `listening_stats` |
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
| Conversation log and answer cache | Mounted FAT32 card under `/akfw/` with history enabled. Two rotating logs of up to 40 rows each. The firmware never formats the card |

Settings saved by earlier AKFW versions are carried over on first boot.

## Known limitations

- Chat replies appear on screen. Use browser speech or explicitly request [MCP `speak`](stackchan-mcp.md) for synthesis. The device speaker also plays tones and the timer alert.
- Calling by name sends each detected utterance for recognition by default. 合図の後だけ keeps standby audio on the device.
- Listening pauses during HTTPS calls. After recording and playback, WakeNet needs 63 fresh frames (about two seconds) before it can trigger.
- There is no two-way voice streaming.
- Memory requests may wait while an archive is being organized. Sleep requests are rejected during recording or chat.
- Use FAT32. The device distinguishes an empty slot from a card that cannot be mounted and never formats a card. Keep the card inserted while writing. If access stops, power down before inspecting it. When the device detects removal during a conversation, it will not save that reply to a replacement card.
- Sensor thresholds live in `firmware/src/sense.rs`.
