# stackchan

[日本語](README.ja.md)

When an M5Stack StackChan K151 (CoreS3) sits on your desk, transcribing every nearby conversation can use up your API credits while you're working.
AKFW lets you keep the microphone on and send speech for transcription only after a wake phrase or a tap. The PC admin page shows when the robot sends audio and how much of its Abacus allowance it has used.

AKFW 0.8.0 shows a face and answers in a speech bubble. You talk to it by text from a PC or phone, by tapping the screen, by touching its head, or by calling its name. Replies come from DeepSeek, OpenAI (GPT), OpenCode Go, Abacus RouteLLM or an LLM on the LAN. Each sensor event — head tap, stroke or hold, a shake, a hand over the face, the room going dark or bright — runs an action you choose. Optional plugins add voice input, calling by name, memory, camera face matching and idle autonomy.

## Layout

The general M5Stack environment and Cardputer live in [hjosugi/m5stack](https://github.com/hjosugi/m5stack).

| Path | Contents |
| --- | --- |
| [`stackchan/voice/`](stackchan/voice/README.md) | AKFW Rust source, build and flash scripts, plugin list |
| [`pc/stackchan-mcp/`](docs/stackchan-mcp.md) | Rust MCP server over Wi-Fi, read-only by default |
| [`pc/stackchan-control/`](pc/stackchan-control/) | Admin page: chat, face and camera, neck, settings, firmware updates |
| [`pc/stackchan-sim/`](pc/stackchan-sim/) | Simulator for chat and the face without a device |
| [`stackchan/screen-link/`](stackchan/screen-link/) | Official firmware with PC screen sharing |
| [`scripts/`](scripts/) | Device pinning, backup, restore, official and community firmware |
| [`docs/`](docs/index.md) | Manual (MkDocs), also served by the admin page at `/docs/` |

## First write

Connect only one StackChan by USB and keep the space around the head clear.

```sh
nix develop
task arduino:setup                 # pinned Arduino core and libraries in .local/
task setup:stackchan               # Wi-Fi (2.4 GHz), LLM, speech recognition, keys
task device:init
task device:select MODEL=stackchan
task device:grant
task device:backup:run             # full 16 MB flash backup
task stackchan:build
task stackchan:flash:run
task stackchan:control             # http://127.0.0.1:8781
```

Keys and Wi-Fi go to `stackchan/voice/.env`, which Git ignores. The root `.env` may hold `ABACUS_API_KEY=`, `OPENGO=` and `RAPIDAPI=`. Run `task stackchan:mcp:build` to build the MCP server.

## Documentation

| Read | For |
| --- | --- |
| [AKFW firmware](docs/stackchan-voice-firmware.md) | Features, talking, sensor actions, device menu, providers |
| [Admin page](docs/stackchan-control.md) | Connecting and every setting |
| [Safe device workflow](docs/safe-workflow.md) | Backup and flashing |
| [Recovery](docs/recovery.md) | USB problems and restoring |
| [Verification](docs/stackchan-verification.md) | Checks before and after a change |

## Checks

```sh
task check             # static checks, unit tests, docs build; no device access
task security:secrets  # Gitleaks over the tree and history
```

USB serials, API keys and flash backups stay in `.env` and `.local/` only.
