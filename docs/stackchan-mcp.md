# Control StackChan with MCP

[日本語](ja/stackchan-mcp.md)

The `pc/stackchan-mcp` stdio server uses the [Rust SDK](https://github.com/modelcontextprotocol/rust-sdk) and talks directly to AKFW 0.8.0 over Wi-Fi. It works with the admin page closed. Launching the server leaves the camera, microphone, motors and external AI services alone.

## Connect

Use the computer that [installed AKFW](safe-workflow.md). Keep its `.local/stackchan-remote-token` file in place. Connect the PC and device to a trusted LAN. The default name is `stackchan-voice.local`. Save a different Wi-Fi host in the [admin page](stackchan-control.md) if needed.

```sh
nix develop --no-write-lock-file -c task stackchan:mcp:build
.local/build/mcp/release/stackchan-mcp --help
```

To check the connection, run `nix develop --no-write-lock-file -c task stackchan:mcp:verify`. The twelve read-only tools check the installation record, sensor availability, budget, remaining stack space and microphone frames during active listening. A sensor reporting `false` is currently unavailable. This check never requests recording, cloud inference, camera images or motion. Regular `task check` skips the live test.

To check for intermittent faults, set a duration of 1 to 86,400 seconds. This example samples sensors, free memory, stack margins and listening status about once a minute for an hour in one MCP session. An uptime discontinuity or stalled microphone during active listening fails the check. Compare cumulative read errors with current sensor availability to identify recovered failures.

```sh
nix develop --no-write-lock-file -c env AKFW_VERIFY_SECONDS=3600 task stackchan:mcp:verify
```

Register a stdio server in the client. Replace `/path/to/stackchan` with an absolute path. The standard build locates `.local` relative to the executable. If you move the binary, set `STACKCHAN_HOME` to the absolute path of the paired checkout's `.local` directory.

```json
{
  "mcpServers": {
    "stackchan": {
      "command": "/path/to/stackchan/.local/build/mcp/release/stackchan-mcp",
      "args": [],
      "env": {"STACKCHAN_HOME": "/path/to/stackchan/.local"}
    }
  }
}
```

Start with `status`, `diagnostics`, `sensors` and `budget`. These queries use no external AI credits. Running `task stackchan:mcp` from a terminal also starts a stdio server that waits for JSON-RPC input.

## Select capabilities

Add only the flags you use to `args` to keep the tool list small. For example, `["--chat"]` enables questions.

| Flags | Tools |
| --- | --- |
| None | `status`, `hardware`, `diagnostics`, `stacks`, `budget`, `mic_settings`, `screen_settings`, `behavior_settings`, `sensors`, `usage`, `listening_stats`, `timer_status` |
| `--desk` | `notify`, `set_face`, `set_led`, `sound`, `display_frame` including any visible text |
| `--control` | `move_head`, `home`, `stop`, `sleep`, `wake`, `autonomy_pause`, `autonomy_resume`, `timer_start`, `timer_change` |
| `--chat` | `chat_once`, `chat`, `chat_status`, `chat_reset`. Reset clears recent conversation history |
| `--voice` | `mic_level`, `mic_cancel`, `listen`, `speak` |
| `--camera` | `take_photo` returns a camera image to the client |
| `--personal` | `assistant_settings`, `history`, `memory_summary`, `memory`, `brain` can disclose saved names and memories |
| `--settings` | `assistant_config`, `screen_config`, `mic_config` persist changes |
| `--control --voice` | `sensor_test` can start recording if that action is configured |
| `--control --voice --settings` | `behavior_config` saves listening, sensors, conversation history and autonomy settings |

Use the latest `timer_status` revision for `timer_start` and `timer_change`. Check clearance before moving the neck. Yaw spans −60 to 60°, pitch 0 to 75° with a 3° floor, and speed 5 to 45°/s. The firmware initiates a stop when remote motion heartbeats cease for over 900 ms.

## Use the factory tool names

Set `args` to `["--robot"]` to expose only the six names in [M5Stack's K151 MCP implementation](https://github.com/m5stack/StackChan/blob/5832c4816a51861735958ec8332057be32db6083/firmware/main/hal/hal_mcp.cpp). This mode needs AKFW and cannot be combined with other flags. It enables motion, lights and local reminders.

| Tool | Arguments and limits |
| --- | --- |
| `self.robot.get_head_angles` | Measured `yaw` and `pitch` in degrees |
| `self.robot.set_head_angles` | Supply `yaw` (−60 to 60), `pitch` (0 to 75), or both. No commands go to an omitted axis. For `speed` 100–1000 (default 150), AKFW uses one tenth of that value in degrees per second, capped at 45 |
| `self.robot.set_led_color` | `red`, `green` and `blue` each 0–168. Missing channels default to 0. Low brightness for 30 seconds. Recording and expired timer indicators take priority |
| `self.robot.create_reminder` | `duration_seconds` 1–86400 (default 60), `message` up to 120 UTF-8 bytes and `repeat` (default `false`). Returns a reminder ID |
| `self.robot.get_reminders` | Lists IDs, intervals, messages and repeat flags. The client can read the messages |
| `self.robot.stop_reminder` | Cancel a specific reminder by `id` |

Up to five reminders live in device RAM. They survive client disconnection and disappear on reboot. A screen message and short tone wait until the conversation or menu ends. Reminders use no speech synthesis or chat API and leave the desk timer alone.

## Voice and credits

- `mic_level` measures levels on the device. Read `calibration` in `mic_settings`. To cancel pass the measurement ID as `trial_id` to `mic_cancel`.
- `listen` records and sends one utterance for transcription. `speak` sends a short text to Abacus `gpt-audio-mini` for playback. Normal chat skips synthesis.
- `chat_once` sends only the question, leaving history and memory untouched. `chat` follows the device's usual conversation settings. Check `chat_status` and `budget` before resubmitting a request whose result is uncertain.
- The [device budget](stackchan-voice-firmware.md) covers requests originating on this board. Other devices and the AI client have separate usage.

The server reads `wifi_host` from `.local/stackchan-control/config.json`. It accepts private IPv4 addresses, shared address space, or single-label `.local` names resolving to either. HTTP between the client and the device is unencrypted. Keep it on a trusted LAN and avoid port forwarding. Keep provider API keys out of the MCP configuration.
