# Admin page

[日本語](ja/stackchan-control.md)

StackChanAKFM is the admin page for [AKFW](stackchan-voice-firmware.md). It runs on a PC near the StackChan and talks to the device over Wi-Fi or Bluetooth. Open it in a PC or phone browser. The UI is in Japanese; labels below are quoted as shown.

## Start

Needs Python 3.11 or later and `uv`, in the repository where the firmware was built.

```sh
task stackchan:control             # http://127.0.0.1:8781
```

Dependencies come from `uv.lock`. To add it to the Linux app list and run it as a systemd user service:

```sh
./pc/stackchan-control/launch.sh --install-shortcut
systemctl --user stop stackchan-control     # stop the service
```

## Layout

The video panel shows 顔を見る (the device screen) or カメラを見る (the camera). The tabs are:

| Tab | Use |
| --- | --- |
| 会話 | Text and voice conversation, device timer and reminders |
| 操作 | Neck joystick and angles |
| 設定 | Connection, name, people, voice triggers, microphone, sleep, history, sensors, memory, speech bubble |
| 情報・利用枠 | Battery, SD card, firmware version, device budget, usage and microphone outcomes by period |
| ランチャー | Plugins, firmware build and USB write, PC app and docs |

## Connect

1. Open 設定 → 通信設定.
2. Wi-Fi: enter the device's LAN IPv4 address or `stackchan-voice.local`. Bluetooth: press 近くのStackchanを検索 and pick `Stackchan Remote`.
3. Press 接続・切り替え.

The old connection stops before the new one is tried. Only a working setting is saved to `.local/stackchan-control/config.json`. Video always uses Wi-Fi; with Bluetooth only, the neck and settings work without video. The LLM also needs the device's Wi-Fi.

## Conversation

Type up to 80 characters and press 送信する. The reply appears on the device and here. Usage, battery, SD, version and plugin questions are answered from device data without the LLM. 会話を新しくする clears the recent context; memories and the SD log stay. Sending waits while the device menu is open.

- この端末で音声入力 uses the browser's Web Speech API. The browser may send audio to its own speech service independently of the robot’s microphone settings. It needs `localhost` or HTTPS. Over plain HTTP, use the phone keyboard's dictation.
- 返事をこの端末で読み上げる reads replies aloud in the browser, not on the device.
- A message starting with 「パソコン、」 goes to the official Codex CLI on the PC, signed in with ChatGPT (`codex login status`). Codex sees the request, the battery level and the PC's date. It can ask the device to sleep or wake, nothing else. Other chat uses the configured LLM.

### Device timer and reminders

On AKFW 0.7.11 or later, open 会話 → 本体のタイマー, enter a duration from one second to 24 hours and optionally add a short message. One timer runs on the device. Closing the browser leaves it running. Restarting the device clears it.

| Japanese command | Action |
| --- | --- |
| 「3分タイマー」 or 「二十五分のタイマーをセットして」 | Start a three or 25 minute timer |
| 「10分後に水を飲むって教えて」 | Remind me to drink water in ten minutes |
| 「タイマーあと何分」「タイマーを一時停止」「タイマーを再開」 | Check the time left, pause or resume |
| 「タイマーをもう5分」「タイマーを止めて」 | Snooze a finished reminder for five minutes or stop |
| 「今のまとめ」 or 「朝のまとめ」 | Read the clock, available battery estimate and current timer together |

In trigger mode say 「ハイ、スタックチャン」, wait for 「どうぞ…」, then say 「3分タイマー」. In normal hands-free mode use the usual name prefix. Voice input uses the configured transcription service. Recognized timer commands run locally without calling the conversation model.

The conversation panel shows the current listening, recording, recognition or reply stage. After three seconds of recognition or reply preparation, it also shows the approximate time since the panel first saw that stage. When you see 録音済み, the recording is complete and you can wait for recognition without repeating yourself.

With lights available, six teal segments on each side count down, turn amber on pause and white at expiry. The face and speech bubble announce completion when the main loop is available. Menus and network requests can delay the bubble. Tap the device screen while the notification is visible or select 確認しました to acknowledge it. Select 5分後にもう一度 to snooze it. Messages are visible on the device and connected admin pages, so keep sensitive information out of them.

## Settings

| Section | Sets |
| --- | --- |
| 管理画面の表示 | Text size of this browser |
| 本体の呼び名 | The device's name, used when calling it |
| 話し相手の登録 | People recognized by the camera (below) |
| 音声の送り方 | Voice input, transmission mode, lights and follow-up |
| 本体のマイク | Gain, sensitivity, recording times |
| 眠り方・会話の保存 | History, sleep and autonomy |
| センサーの動作 | What each sensor event does (below) |
| 覚えていること | Memories: browse, delete, organize |
| StackChan のいまの状態 | Mood, energy, curiosity and learning weights the device updates itself |
| 本体の吹き出し | Font size, bubble width, scroll speed |

### Sleep and modes

| Setting | Choices (default) |
| --- | --- |
| 本体の音声入力 | OFF, 画面タップ, 呼びかけ, タップと声 (OFF) |
| 合図の後だけ音声を送る | Send only after a trigger (off) |
| 音声の状態をランプで知らせる | Indicate voice activity with the side lights (on) |
| 呼ばれた後の会話 | 毎回名前で呼ぶ, 応答継続, 絶対応答継続 (応答継続) |
| 応答継続で名前なしに待つ時間 | 1, 3, 5, 10 minutes (3) |
| 会話の保存 | 保存しない, 履歴のみ, 履歴と記憶 (履歴と記憶) |
| 呼ばれないときは眠る | on/off (on) |
| 眠るまでの時間 | 30 s, 1, 3, 5, 10 minutes (3 minutes) |
| 眠っているときの明るさ | 5, 10, 20, 30% (10%) |
| 自律動作 | OFF, 表情のみ, 表情と首 (OFF) |
| 動く間隔 | 15 s, 30 s, 1, 3, 5 minutes (1 minute) |

- Voice input needs タップして音声入力; calls need ライブ音声会話. Follow-up is described in [AKFW firmware](stackchan-voice-firmware.md#talk-to-it).
- Sleep dims the screen and narrows the eyes. A screen tap, a chat, neck control or a sensor action wakes it. Reading info or video does not.
- 保存しない keeps the conversation in RAM only. 履歴のみ saves the last 4 turns. 履歴と記憶 also learns memories. Changing the mode does not delete saved data.
- Autonomy starts only after 自律動作を再開する. A mode change, manual control, conversation, sleep or restart pauses it. Glances begin only near home (±12° yaw, −3° to 10° pitch) and move at 8°/s toward a target within ±8° yaw and 3–6° pitch.

#### When to send speech and how to read the lights

On AKFW 0.7.12 and later, choose a mode under 設定 → 音声の送り方 and press 音声設定を保存する. Check the device status beside the setting. Saving sleep or sensor settings leaves any voice changes in draft. If the connection drops during a save, the page checks the device again after reconnecting. It keeps unsaved choices for you to retry and never resends the change automatically.

- Leave 合図の後だけ音声を送る off for one continuous phrase such as 「スタックちゃん、おはよう」. The device sends detected speech for transcription to check the name.
- Turn it on to keep standby audio on the device. Say 「ハイ、スタックチャン」, wait for 「どうぞ…」 and speak once. Configured screen or head touches can also start a recording, even when the wake model is unavailable.

In this mode the device suspends follow-up and treats listening actions for motion, proximity and room light as wake-only actions. It retains the previous assignments. The manual phrase test still uses speech recognition. Changes do not recall audio already sent.

With 音声の状態をランプで知らせる enabled and the motion plugin installed, each side shows two green lights for recording, four blue for transcription, and six purple for preparing a reply. The countdown display resumes after voice activity. The six white lights of an expired timer take priority.

### Sensor actions

Pick an action for each event and press センサーの動作を保存する. Events, actions and defaults are listed in [AKFW firmware](stackchan-voice-firmware.md#sensor-actions).

- 試す runs the saved action on the device. It is disabled for disconnected sensors, while edits are pending or while the device menu is open. It becomes available again after a successful reading. 起きて聞く starts recording and sends detected speech for transcription.
- The readings show 頭のタッチ (front, middle, back, 0–3), 加速度 (G), 近接・明るさ (raw proximity and lux) and 最後に反応したこと (last event, its action and when). From 0.7.10, the reported delay runs from detection to the start of the action. A tap is detected after release. Rendering and transcription time are excluded.
- The admin page offers 起きて聞く with voice input and ことばで返す with AI chat. AKFW 0.8.0 uses local phrases for ことばで返す with no API charge. You can also inspect sensor state via [MCP](stackchan-mcp.md).

### Memory

With 履歴と記憶, the device keeps up to 8192 memories in its `memory` partition and passes only related ones to the LLM. A memory is saved only if its text appears in what the user said. Recalling strengthens a memory; time weakens it. Emotional, new or surprising topics start stronger. 「覚えて」 memories never fade and are never organized away. During sleep, similar memories merge and weak small ones are forgotten.

| Above 75% | Result |
| --- | --- |
| 自動で整理 (default) | Removes the least valuable memories down to 60% |
| 整理前に確認 | Notifies on the device and here; 今すぐ記憶を整理する reduces to 60%. When full, no new memories are added |

The list shows 20 memories at a time. 削除を選ぶ, then この記憶を削除する deletes one. The device's 記憶 tab offers the same.

### Microphone

On 0.7.10 or later, enable voice input and press 音声設定を保存する. Tests under 本体のマイク use the device microphone, which defaults to the built-in pair. No browser microphone permission is required.

#### Use a Unit Mini PDM (experimental, AKFW 0.7.16 or later)

1. Turn off the device. Plug a [Unit Mini PDM (U089)](https://docs.m5stack.com/en/unit/Unit_Mini_PDM) into [StackChan K151 PORT.B](https://docs.m5stack.com/en/StackChan) with its Grove cable. Yellow carries data (G9) and white carries the clock (G8). This setting targets the U089.
2. Power up and select 設定 → 本体のマイク → 入力マイク → PDM (PORT.B). Press マイク設定を保存する. Alternatively, long-press the device screen and choose マイク → 入力 → PDM (PORT.B) を使う → とじる.
3. Press 音量だけ測る and speak from your usual distance when the face says 話してね. Look for a peak above the room level. This test keeps audio on the device. The selected input is a setting. The device cannot automatically detect a connected microphone.

Calls, taps and microphone tests use the same input and share gain, sensitivity and timing settings. Select 内蔵マイク and save to switch back before unplugging the unit or if it produces no signal.

On AKFW 0.7.17 or later, set 声の検出感度 to 5 for soft calls on the PDM microphone. This lowers the recording threshold in quiet rooms. For hands-free calls, these newly audible sounds must vary in volume before the device sends them for transcription. In noisy rooms, bring the microphone closer to the speaker.

#### Check calls and sensitivity

On 0.7.13 or later, normal hands-free mode shows the recent peak level and speech threshold. If you speak and the peak stays below the threshold, raise sensitivity by one step and save, or try the phrase test. A brief knock alone is not sent.

If background noise keeps triggering the device, lower 声の検出感度 by one step, save and try calling from your usual distance. 話し終わりを待つ時間 controls the pause that ends a recording. To keep standby audio on the device, turn on 合図の後だけ音声を送る.

The latest detection result stays visible for up to five minutes. It distinguishes a sound too short to send, a recognition error, an empty transcript and a missing name. The panel shows no recording or transcript. These readings pause during a microphone test and in wake-only mode.

1. Press 指定文の音声を送って感度を調べる and stay quiet while the device measures room noise.
2. When 今、話してください appears, read the displayed name and greeting (by default, 「スタックちゃん、おはよう」) at your usual distance. Recording lasts five seconds. You can cancel before transmission.
3. The device compares all five detection levels on the same recording. It selects the least sensitive level that captures enough speech above the room noise and sends that segment to the configured speech recognition service. Only a matching transcript produces a recommendation. The test does not enter conversation history or memory. Cloud usage still counts.
4. Select the suggested level and press マイク設定を保存する to apply it. You can retry without changing any settings.

While this page stays connected, use 変更前の感度 to select the previous sensitivity and save again. This preserves your gain and recording times.

Use 音量だけ測る to measure levels without sending test audio. Compare room and maximum speech levels (RMS). If they are close, move nearer or reduce background noise. If the audio clips, reduce the recording gain. Normal voice input resumes after the test.

The recognition time is shown separately. Adjusting sensitivity cannot shorten network delays. With on-device wake detection active, you can also say “Hi, Stack Chan” and wait for どうぞ… before speaking.

| Setting | Range | Default |
| --- | --- | --- |
| 録音音量 | 50–300%, step 25 | 100% |
| 声の検出感度 | 5 levels | 標準 |
| 話し終わりを待つ時間 | 0.5–5 s, step 0.25 | 1 s |
| 話し始めを待つ時間 | 1–10 s | 4 s |
| 1回の録音上限 | 4–20 s | 8 s |

Settings apply from the next recording and survive restarts. 本体の設定を読み直す discards unsaved edits.

### Speech bubble

| Setting | Choices | Default |
| --- | --- | --- |
| 文字サイズ | 12, 16, 20, 24 px | 12 px |
| 吹き出しの幅 | 160, 220, 280 px | 160 px |
| 文字が流れる速さ | ゆっくり, 標準, 速い | 標準 |

Long replies scroll inside the bubble. AKFW 0.8.0 displays replies for 4–45 seconds based on their length.

## People and names

1. Run `python3 pc/stackchan-control/face_models.py` once. It fetches YuNet and SFace and checks their SHA-256.
2. Open 設定 → 話し相手の登録 on this PC. With one person facing the camera, enter the name without honorifics and press 今映っている顔を登録する.
3. While a registered person is in view, the device adds their name to the conversation. No name is used for a mismatch, several faces or a close call. The name expires about 4 s after the link drops.

Only the name and a 128-dimension feature vector are saved, to `.local/stackchan-control/faces.json` (owner-only). Images are not stored or sent to the cloud. 登録を削除 removes a person; with nobody registered, matching stops. For matching without a PC, see [PC-less face matching](stackchan-voice-firmware.md#pc-less-face-matching).

## Neck

Drag the joystick on 操作, hold a direction button, or use the arrow keys. Release or press Space to stop. On AKFW 0.8.0 正面に戻す returns to 0° yaw and 3° pitch relative to the calibrated position. Left and right are from StackChan's point of view. Hiding the page, switching tabs or losing the connection stops the neck. The device also stops 900 ms after the last command. Use one browser at a time to move the neck.

## Info and usage

情報・利用枠 shows battery (estimated from the INA226 voltage), charge state, SD capacity and the firmware version. Usage covers input, cached input and output tokens, speech-recognition seconds and AI calls, by today, 7 days, this month, 30 days or a date range (Japan time). The device keeps 32 days of daily records.

With Abacus on AKFW 0.7.18 or later, the conversation page shows how many credits this device has left. 情報・利用枠 shows the weekly and billing-cycle balances and usage, next reset in Japan time, estimated calendar-month cost, chat and transcription models, and any reason for pausing cloud requests. Usage includes reservations and excludes activity on the web and other devices. The page reads the device's counters without calling Abacus. While the initial balance is pending, a balance check has failed, or the device reports a budget stop, you can still test local input with 音量だけ測る. The phrase test that sends audio is disabled during this time.

For a custom date range, select 日付を指定, enter both dates, then press この期間で表示する. The date range applies to usage and microphone outcomes. The budget always reflects the current period and is hidden while disconnected.

### Device microphone outcomes

In AKFW 0.7.15 and later, 本体マイクの判定回数 uses the same period as usage. Select 今日 for today or set both dates to the same day. The device counts each microphone input once, according to its final outcome.

| Outcome | Meaning |
| --- | --- |
| Noise or short sound | The device discarded steady noise or a short sound during standby before transcription. |
| Empty transcript or recognition error | The recognizer returned no words, or recognition failed during a request or while reading the response. |
| No name | The device recognized words but heard no name and was outside the follow-up window. |
| Reply or reply failure | Replies include local answers and acknowledgments of the name alone. A failed reply or a timed-out PC request counts as a failure. |

Counting starts after clock synchronization. Only daily counts are stored for this feature. Microphone tests and text chat are excluded. The counts cannot tell whether someone intended to call the device.

Only days with records in the last 32 days are included. Dates before the update have no records. Noise and short sounds appear immediately in the totals and are saved in batches about every five minutes. Power loss discards unsaved counts. The PC also exposes the totals through `GET /api/listening-stats?from=2026-12-24&to=2026-12-24`.

## Remote access with Tailscale

`task stackchan:control` also listens on the PC's Tailscale IPv4. Open `http://<PC Tailscale IPv4>:8781` from a device on the same tailnet. Access is controlled by Tailscale; the app has no accounts. The browser microphone button needs HTTPS:

```sh
tailscale serve status
tailscale serve --bg --https=8443 http://127.0.0.1:8781
```

Remote pages can chat, watch video, move the neck and switch between saved connections. Changing the connection target, updating firmware and registering faces work only on `http://127.0.0.1:8781`. For another host name, run `./pc/stackchan-control/run.sh --tailscale --public-host <hostname>`.

## Launcher and plugins

ランチャー manages the firmware, the PC app and these docs. In 本体に入れる機能, tick plugins or pick a preset (音声なし, 音声あり, 顔と首); dependencies follow. USBで本体に書き込む builds and writes; PCでビルドのみ only builds. Updates use the sources in this working folder.

Before writing, the neck stops and control pauses. The same device and backup checks as `task stackchan:flash:run` apply. A successful write is recorded in `.local/packages/stackchan-voice.json`. 更新ログを見る shows the log with device IDs and secrets masked.

Plugins can also be chosen on the device: 情報 → プラグインの選択・導入へ, then この構成をPCで導入する with the device on USB and this app running. The PC builds and writes it. The request runs once; retry from the device after a failure.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Page does not open | The PC app is running and the PC is awake |
| Cannot connect | Device power, transport and address. Use the IP if `.local` fails |
| Bluetooth finds nothing | PC Bluetooth (BlueZ on Linux); no other PC connected |
| 通信キーが一致しません | The device was built in this repository (`.local/stackchan-remote-token`) |
| No face image | Close the device menu; check Wi-Fi and port 8081 |
| Thinking but no reply | Close the device menu; check Wi-Fi, API key, balance or the local server |
| Microphone button disabled | Voice-input plugin, HTTPS or localhost, browser support |
| Slow replies over the PC's Wi-Fi | Turn off Wi-Fi power saving: `nmcli connection modify --temporary '<connection>' 802-11-wireless.powersave 2`, then `nmcli connection up '<connection>'` |
