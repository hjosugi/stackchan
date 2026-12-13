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
| Reload the admin app after a change | `systemctl --user restart stackchan-control.service` |
| Secret scan before publishing | `nix develop --no-write-lock-file -c ./scripts/scan-secrets.sh` |

- The browser test takes `PLAYWRIGHT_MODULE` (Node module path), `PLAYWRIGHT_CHROMIUM` (browser binary) and `STACKCHAN_UI_URL`. It covers connection switching, stop on release, double submits, every tab at 320 and 1200 CSS px, and 200% text.
- `task stackchan:build:ci` compiles with the public example header.
- `task check` compiles and runs the C++ policy tests for behavior, sensors, memory, rendering and remote control.

On the device, check what tests cannot: the startup greeting, a screen tap, the device menu, each sensor event (use 試す on the admin page, then the real sensor), a call by name, and the readings under 設定 → センサーの動作.

Keep device logs, images, settings and backups under `.local/`. Do not publish them.
