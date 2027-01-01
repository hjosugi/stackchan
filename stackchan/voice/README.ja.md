# AKFW 0.8.0 のソース

[English](README.md) · [使い方](../../docs/ja/stackchan-voice-firmware.md) · [K151 の配線](../../docs/ja/hardware-inventory.md) · [Rust 版 MCP](../../docs/ja/stackchan-mcp.md)

M5Stack StackChan K151（CoreS3）向けのアプリケーションです。`firmware/src/board/mod.rs` の `app_main` から起動します。Rust の `no_std` と `alloc` を使い、マイク、画面、サーボ、Wi-Fi、BLE の制御を含むアプリケーションを Rust で実装しています。FreeRTOS、無線、TLS、カメラ、WakeNet は M5Stack Core に含まれる ESP-IDF のライブラリを使います。

## ビルドと実機確認

リポジトリのルートで実行します。設定済みなら `task setup:stackchan` は省略できます。

```sh
nix develop
task arduino:setup          # SDK、GCC、BMI270 設定データなどを .local/ に用意
task setup:stackchan        # 初回の Wi-Fi、会話・音声認識先の設定
task stackchan:rust:test    # ファームウェアと MCP のホストテスト
task stackchan:build:ci     # 公開用の例だけでコンパイル
task stackchan:build        # 登録済みの .env を使う
```

[安全な実機手順](../../docs/ja/safe-workflow.md)で機体と復旧用バックアップを照合してから `task stackchan:flash:run` を使います。再起動後は管理アプリを起動して `task stackchan:status` を実行し、版とビルド ID、音声モード、予算を照合します。

## 実装を読む順番

| 場所 | 内容 |
| --- | --- |
| `plugins.json`、`build.sh`、`package-info.py` | プラグイン、設定、ビルド ID と導入記録 |
| `rust/build.sh`、`firmware/build.py`、`firmware/sdk.h` | 固定版 Xtensa Rust、SDK バインディング、ABI 照合、リンク |
| `firmware/src/board/{mod,rt,persist}.rs` | 起動、タスク、PSRAM、内蔵 RAM 上での永続化 |
| `firmware/src/board/{bus,lcd,sensors,motor,mic,video,hardware}.rs` | K151 の電源、表示、入力、首、音声、映像、電池、SD |
| `firmware/src/{sense,listen,motion,timer}.rs` | センサーの再接続、録音判定、サーボ停止条件、タイマー |
| `firmware/src/{render,menu,state,settings}.rs` | アバター、吹き出し、タッチメニュー、保存値の互換性 |
| `firmware/src/{cloud,dialog,spend,usage}.rs`、`rust/src/{audio,budget}.rs` | 会話、WAV、送信前の仮確保と精算、利用統計 |
| `firmware/src/{memory,media}.rs` | LittleFS の記憶と SD の回答キャッシュ・履歴 |
| `firmware/src/{wire,console}.rs`、`firmware/src/board/{remote,ble,net,http}.rs` | USB マイク操作、Wi-Fi、BLE、HTTPS |
| `wake-model.py`、`StackchanVoice/partitions.csv`、`flash.sh` | WakeNet9、従来の領域配置、ガード付き書き込み |

初回は Linux x86_64 / aarch64 用の [Xtensa Rust](https://github.com/esp-rs/rust-build/releases) とソースを SHA-256 で照合し、`.local/esp-rust/` に展開します。`firmware/build.py` は GCC で実測した SDK の型サイズ、アラインメント、フィールド位置を Rust の定数式で検査します。`sdk.h` はヘッダーと SDK の初期値です。生成設定や実機用バイナリは鍵を含むので `.local/` ごと非公開にします。

`StackchanVoice/` の従来の C++ アプリは旧版との比較・互換テスト用です。アップローダーのファイル名は `StackchanVoice.ino.bin` を維持しています。0.8.0 のリンク対象は Rust の `libakfw.a`、SDK の初期値とプラットフォームライブラリです。`task check` で Rust と従来の方針テスト、PC 管理アプリと説明書を検査します。
