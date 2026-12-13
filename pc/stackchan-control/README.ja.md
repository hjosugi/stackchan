# StackChanAKFM 管理画面

[English](README.md)

AKFW をブラウザーから操作する管理画面です。PC で動き、Wi-Fi（HTTP）か Bluetooth（BLE GATT）で本体へ中継します。使い方は [管理画面](../../docs/ja/stackchan-control.md) を読んでください。

```sh
task stackchan:control                      # http://127.0.0.1:8781 と PC の Tailscale IPv4
./pc/stackchan-control/launch.sh --install-shortcut   # アプリ一覧への登録と systemd ユーザーサービス
task stackchan:control:test                 # 単体テスト。実機は操作しない
task stackchan:control:browser:test         # 本体の API を模擬したブラウザーテスト
```

本体との通信キーはビルド時に作る `.local/stackchan-remote-token` です。ブラウザーには送りません。POST には `X-Stackchan-UI: 1` ヘッダーが必要です。接続先の変更、ファームの更新、顔の登録は `127.0.0.1` からだけ行えます。

| ファイル | 役割 |
| --- | --- |
| `server.py` | aiohttp サーバー、API、アクセス制限、`/docs/` |
| `protocol.py` | 本体へ送るすべての操作の検証 |
| `packages.py` | ランチャー。ファームのビルドと USB 書き込み、アプリの同期と再起動、説明書の生成 |
| `faces.py`、`face_models.py` | PC でのカメラの顔登録と照合（YuNet、SFace） |
| `voice_agent.py` | 「パソコン、」で始まる依頼を Codex CLI へ渡す |
| `static/` | 画面、スクリプト、スタイル |
| `tests/` | Python のテスト、ファームの C++ 方針テスト、ブラウザーテスト |
