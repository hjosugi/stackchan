# stackchan

[English](README.md)

M5Stack StackChan K151（CoreS3）を机に置いて使うとき、周囲の話し声を毎回文字起こしすると、話しかけていない間も API の利用枠が減ります。
AKFW ではマイクをオンにしたまま、本体が合図を検出した後やタップした後だけ、用件を音声認識に送れます。PC の管理画面で送信条件と、この本体の Abacus 利用枠を確認できます。

AKFW 0.8.0 は顔を表示し、吹き出しで答えます。PC やスマートフォンからの文字、画面のタップ、頭のタッチ、名前での呼びかけで話せます。返事は DeepSeek、OpenAI (GPT)、OpenCode Go、Abacus RouteLLM、または LAN 上の LLM から受け取ります。頭のタッチ・なでる・長くさわる、ゆらす、顔の前に手をかざす、部屋が暗くなる・明るくなる、のそれぞれに動作を選べます。音声入力、名前での呼びかけ、記憶、カメラの顔照合、自律動作はプラグインで追加します。

## 構成

M5Stack 全般の開発環境と Cardputer は [hjosugi/m5stack](https://github.com/hjosugi/m5stack) にあります。

| 場所 | 内容 |
| --- | --- |
| [`stackchan/voice/`](stackchan/voice/README.ja.md) | Rust 製の AKFW、ビルド・書き込みスクリプト、プラグイン一覧 |
| [`pc/stackchan-mcp/`](docs/ja/stackchan-mcp.md) | Rust 版 MCP。標準は読み取り専用で、本体に Wi-Fi で接続 |
| [`pc/stackchan-control/`](pc/stackchan-control/) | 管理画面。会話、顔とカメラ、首、設定、ファームの更新 |
| [`pc/stackchan-sim/`](pc/stackchan-sim/) | 実機なしで会話と顔を試すシミュレーター |
| [`stackchan/screen-link/`](stackchan/screen-link/) | 公式ファームに PC 画面の表示を足したもの |
| [`scripts/`](scripts/) | 実機の固定、バックアップ、復旧、公式・コミュニティ版 |
| [`docs/`](docs/ja/index.md) | 説明書（MkDocs）。管理画面の `/docs/` でも読める |

## 初めて書き込む

USB でつなぐ StackChan は1台だけにし、頭の周りを空けます。

```sh
nix develop
task arduino:setup                 # 固定版の Arduino Core とライブラリを .local/ に入れる
task setup:stackchan               # Wi-Fi（2.4 GHz）、会話先、音声認識先、キー
task device:init
task device:select MODEL=stackchan
task device:grant
task device:backup:run             # 16 MB の全 Flash をバックアップ
task stackchan:build
task stackchan:flash:run
task stackchan:control             # http://127.0.0.1:8781
```

キーと Wi-Fi は Git 管理外の `stackchan/voice/.env` に保存します。リポジトリ直下の `.env` に `ABACUS_API_KEY=`、`OPENGO=`、`RAPIDAPI=` を置いても読みます。MCP のビルドは `task stackchan:mcp:build` です。

## 説明書

| 文書 | 内容 |
| --- | --- |
| [AKFW ファームウェア](docs/ja/stackchan-voice-firmware.md) | 機能、話し方、センサーの動作、本体メニュー、接続先 |
| [管理画面](docs/ja/stackchan-control.md) | 接続とすべての設定 |
| [安全な実機手順](docs/ja/safe-workflow.md) | バックアップと書き込み |
| [復旧](docs/ja/recovery.md) | USB の問題と書き戻し |
| [検証](docs/ja/stackchan-verification.md) | 変更の前後に行う確認 |

## 検査

```sh
task check             # 静的検査、単体テスト、説明書の生成。実機は操作しない
task security:secrets  # 公開対象と履歴を Gitleaks で検査
```

USB シリアル番号、API キー、Flash バックアップは `.env` と `.local/` にだけ置きます。
