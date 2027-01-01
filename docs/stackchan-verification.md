# Verification

[日本語](ja/stackchan-verification.md)

Run these from the repository root. The first three never touch the device.

| Step | Command |
| --- | --- |
| Static checks, unit tests, docs build | `nix develop --no-write-lock-file -c task check` |
| Admin page in a browser (mocked device API; needs Playwright and Chromium) | `task stackchan:control:browser:test` |
| Firmware build | `nix develop --no-write-lock-file -c task stackchan:build` |
| Write to the device | `nix develop --no-write-lock-file -c task stackchan:flash:run` |
| Version, install record and voice mode after reboot | `task stackchan:status` |
| Read the paired board through MCP with the admin app closed | `nix develop --no-write-lock-file -c task stackchan:mcp:verify` |
| Reload the admin app after a change | `systemctl --user restart stackchan-control.service` |
| Secret scan before publishing | `nix develop --no-write-lock-file -c ./scripts/scan-secrets.sh` |

- The browser test takes `PLAYWRIGHT_MODULE` (Node module path), `PLAYWRIGHT_CHROMIUM` (browser binary) and `STACKCHAN_UI_URL`. It covers connection switching, stop on release, double submits, every tab at 320 and 1200 CSS px, and 200% text.
- `task stackchan:build:ci` builds the Rust image using public example settings.
- `task stackchan:rust:test` runs offline with no device or API key. It checks audio, budget, timer, memory, sensor reconnects, motor stops and the MCP argument validation, permissions and stdio transport. `task check` also runs compatibility tests for the C++ implementation.

## On the device

1. Compare the running build ID with the install record using `task stackchan:status`. Check voice mode, selected input and weekly and monthly limits. If the USB port reappears without permissions, authenticate `task device:grant-port` in a terminal on the connected computer.
2. Check [MCP](stackchan-mcp.md) `diagnostics` for `engine=rust`, increasing frame count, `read_errors` and `stalled`. Inspect stack headroom with `stacks`. For USB, close the serial monitor and run `./scripts/stackchan-mic.sh status` and `./scripts/stackchan-mic.sh level`. A level check does not send recordings to transcription.
3. Check all three readiness flags and live readings with `sensors`. The 試す button in the admin page exercises the configured response. An action set to 起きて聞く can record and transmit audio. Test actual taps, strokes, holds, shaking, hand proximity and transitions to dark and bright rooms separately.
4. Review the [pinout](hardware-inventory.md) and power down before connecting a supported unit. On restart check that absent sensors stay quiet and only responding sensors become available. A held contact during recovery or an open menu must not start a recording. Use the host tests for faults and disconnections. Never obstruct the neck to test stall detection.
5. Check the boot greeting, screen taps, device menu, wake word and memory count. For cloud tests compare `budget` before and after each step, separating transcription from chat usage.

Keep device logs, images, settings and backups under `.local/`. Do not publish them.
