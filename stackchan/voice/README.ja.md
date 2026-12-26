# AKFW のソース

[English](README.md)

M5Stack StackChan K151（CoreS3）用 AKFW 0.7.17 のソースです。使い方は [AKFW ファームウェア](../../docs/ja/stackchan-voice-firmware.md) を読んでください。

```sh
task setup:stackchan       # .env に Wi-Fi、会話先、音声認識先、キーを書く
task stackchan:build       # ビルドだけ
task stackchan:build:ci    # 公開用の例ヘッダでビルド
task stackchan:flash:run   # 書き込み。固定した実機と検証済みバックアップが必要
```

## ファイル

| ファイル | 役割 |
| --- | --- |
| `VERSION` | ファームウェアの版 |
| `plugins.json` | プラグインのビット、名前、依存 |
| `build.sh` | `.env` から `stackchan_voice_secrets.h` を作り、`.local/build/voice/` にビルドする |
| `flash.sh` | 実機とバックアップを確かめ、アプリと呼びかけモデルを書き込む |
| `wake-model.py` | 固定版の WakeNet9 モデルを取得し、SHA-256 を照合して `model` 領域用にまとめる |
| `package-info.py` | 版、プラグイン構成、ビルドと導入の記録 |
| `patch-avatar.py`、`StackchanVoice/vendor/Balloon.h` | 固定版 M5Stack_Avatar への修正 |
| `lock.sh` | ビルドと書き込みを順番に行う |

`StackchanVoice/StackchanVoice.ino` は1つの翻訳単位で、`scv_*.h` を依存順に読み込みます。`*_policy.h` は Arduino に依存しない C++ で、PC の `pc/stackchan-control/tests/*_test.cpp` でテストします。

| モジュール | 役割 |
| --- | --- |
| `scv_behavior*.h` | スリープ、音声入力、呼ばれた後の会話、自律動作、センサーの動作の設定（NVS） |
| `scv_sensor*.h` | 頭のタッチ、加速度、近接、照度。起きたことの判定と動作 |
| `scv_conversation.h` | 文字、タップ、呼びかけ、名前なしの続きへの返事 |
| `scv_audio.h`、`scv_mic*.h`、`scv_wakeword.h`、`scv_wake_policy.h` | 録音、話し声の検出、WakeNet9 とその RAM の見積もり |
| `scv_chat*.h`、`scv_http.h`、`scv_cache.h` | LLM への要求、HTTPS、回答キャッシュ |
| `scv_memory*.h`、`scv_personality.h` | 記憶ときぶん |
| `scv_menu.h` | 本体メニュー |
| `scv_display.h`、`scv_screen*.h`、`scv_render_policy.h` | 顔、表情、吹き出し |
| `scv_assistant.h`、`scv_voice_agent.h` | 本体の呼び名、話し相手の名前、PC の Codex への依頼 |
| `scv_plugin.h`、`scv_features.h` | 本体でのプラグイン選択、ビルドに含めたプラグイン |
| `scv_remote*.h` | Wi-Fi と BLE の遠隔操作、サーボ、自律動作 |
| `scv_video.h`、`scv_cloudface.h` | 顔とカメラの画像、RapidAPI の顔照合 |
| `scv_usage*.h`、`scv_listening_policy.h`、`scv_device_info.h` | 使用量、マイクの判定回数、電池と SD |
