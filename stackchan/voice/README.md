# AKFW 0.8.0 source

[日本語](README.ja.md) · [User guide](../../docs/stackchan-voice-firmware.md) · [K151 wiring](../../docs/hardware-inventory.md) · [Rust MCP server](../../docs/stackchan-mcp.md)

The K151 (CoreS3) application starts at `app_main` in `firmware/src/board/mod.rs`. Rust `no_std` and `alloc` cover application logic and board control, including the microphone, screen, servos, Wi-Fi and BLE. The application links FreeRTOS and the ESP-IDF libraries supplied with M5Stack Core for radio, TLS, camera and WakeNet.

## Build and verify

Run from the repository root. Skip setup if the SDK and device settings are already in place.

```sh
nix develop
task arduino:setup          # SDK, GCC and BMI270 configuration under .local/
task setup:stackchan        # Wi-Fi and service configuration on first setup
task stackchan:rust:test    # firmware and MCP host tests
task stackchan:build:ci     # public example only
task stackchan:build        # private build with .env
```

Follow the [guarded device workflow](../../docs/safe-workflow.md) to identify the board and prepare a verified backup. Run `task stackchan:flash:run` to install. Once it restarts, run `task stackchan:status` with the control app running to compare the installed build ID, voice settings and budget.

## Source map

| Files | Responsibilities |
| --- | --- |
| `plugins.json`, `build.sh`, `package-info.py` | Features, settings, build fingerprint and installation receipt |
| `rust/build.sh`, `firmware/build.py`, `firmware/sdk.h` | Pinned Xtensa Rust toolchain, SDK bindings, ABI checks and linker |
| `firmware/src/board/{mod,rt,persist}.rs` | Startup, tasks, external RAM and flash operations on an internal stack |
| `firmware/src/board/{bus,lcd,sensors,motor,mic,video,hardware}.rs` | Power, display, sensors, neck, audio, camera, battery and SD |
| `firmware/src/{sense,listen,motion,timer}.rs` | Reconnection, recording decisions, servo stop conditions and timer |
| `firmware/src/{render,menu,state,settings}.rs` | Avatar, speech balloons, touch menu and saved settings |
| `firmware/src/{cloud,dialog,spend,usage}.rs`, `rust/src/{audio,budget}.rs` | Conversation, WAV, preauthorization, settlement and usage totals |
| `firmware/src/{memory,media}.rs` | LittleFS memory, optional SD cache and history |
| `firmware/src/{wire,console}.rs`, `firmware/src/board/{remote,ble,net,http}.rs` | USB mic controls, Wi-Fi, BLE and HTTPS |
| `wake-model.py`, `StackchanVoice/partitions.csv`, `flash.sh` | WakeNet9, existing flash layout and guarded installation |

On Linux x86_64 and aarch64 the first build checks the SHA-256 digests of [Xtensa Rust](https://github.com/esp-rs/rust-build/releases) and its source and extracts them under `.local/esp-rust/`. The build checks SDK type sizes, alignments and field offsets against GCC before linking. `sdk.h` provides headers and SDK initializers. Keep `.local/` private, including generated configuration, backups and personalized images.

The original C++ application under `StackchanVoice/` remains available for comparison and compatibility tests. The uploader still expects the name `StackchanVoice.ino.bin`. AKFW 0.8.0 links the Rust `libakfw.a`, SDK initializers and platform libraries. `task check` exercises both Rust and legacy policy tests, the control app and documentation.
