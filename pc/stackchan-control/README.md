# StackChanAKFM admin page

[日本語](README.ja.md)

Browser admin page for AKFW. It runs on the PC and relays to the device over Wi-Fi (HTTP) or Bluetooth (BLE GATT). How to use it: [Admin page](../../docs/stackchan-control.md).

```sh
task stackchan:control                      # http://127.0.0.1:8781 and the PC's Tailscale IPv4
./pc/stackchan-control/launch.sh --install-shortcut   # app-list entry and systemd user service
task stackchan:control:test                 # unit tests; no device access
task stackchan:control:browser:test         # browser test with a mocked device API
```

The device token is `.local/stackchan-remote-token`, created at build time. It is never sent to the browser. POST requests need the `X-Stackchan-UI: 1` header. Connection target, firmware updates and face registration are allowed only from `127.0.0.1`.

| File | Role |
| --- | --- |
| `server.py` | aiohttp server, API, access rules, `/docs/` |
| `protocol.py` | Validation of every device command |
| `packages.py` | Launcher: firmware build and USB write, app sync and restart, docs build |
| `faces.py`, `face_models.py` | Camera face registration and matching on the PC (YuNet, SFace) |
| `voice_agent.py` | Requests starting with 「パソコン、」 to the Codex CLI |
| `static/` | Page, script and styles |
| `tests/` | Python tests, C++ firmware policy tests, browser test |
