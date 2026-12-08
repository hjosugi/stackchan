# stackchan

M5StackChan K151（CoreS3）用の自作ファームウェア AKFW と、PC の管理画面、安全に書き込むための手順をまとめたリポジトリです。M5Stack 全般の開発環境と Cardputer は [hjosugi/m5stack](https://github.com/hjosugi/m5stack) に分けています。

AKFW 0.7.1 は本体に顔を表示し、PC やスマートフォンから文字で会話します。返事は DeepSeek、OpenAI (GPT)、OpenCode Go の LLM から受け取り、本体の吹き出しと管理画面に表示します。標準構成では本体のマイクを使いません。音声入力、ライブ音声会話、自律動作は管理画面で選んでから追加します。本体マイクの音声認識先は会話先と別に選べます。たとえば、OpenCode Go で会話しながら、Deepgram や LAN の Whisper で文字起こしできます。

| やりたいこと | 読む場所 |
| --- | --- |
| ファームの機能、設定、書き込み | [AKFW ファームウェア](docs/stackchan-voice-firmware.md) |
| PC・スマートフォンで会話し、首を動かす | [管理画面の使い方](docs/stackchan-control.md) |
| 書き込み前の確認、バックアップ | [安全な実機手順](docs/safe-workflow.md) |
| 起動しない、USB がつながらない | [復旧と USB トラブル対応](docs/recovery.md) |
| 未実装の項目と確認待ち | [追加機能と確認待ち](docs/stackchan-next.md) |

「設定」で本体の呼び名を変更できます。音声入力を「呼びかけ」にすると、「スタックチャン、今日は何曜日？」のように呼び名から話しかけるだけで答えます。「ハイ、スタックチャン」は本体の中で聞き取ります。呼び名だけで呼べるように、本体は話し声を毎回音声認識へ送り、呼び名で始まるときだけ答えます。PCで顔と呼び名を登録すると、カメラの前で認識した人の名前を会話に添えます。[顔の登録と呼びかけ](docs/stackchan-control.md#話し相手の登録と本体の呼び名)　PC なしで名前を呼ぶ場合は、RapidAPI の顔照合を有効にして本体に「顔を覚えて、なまえ」と話します。[PC なしの顔照合](docs/stackchan-voice-firmware.md#pc-なしで話し相手を名前で呼ぶ)

「記憶」を入れると、会話から覚えたことを本体に最大8192件残し、質問に関係する記憶だけを返事に使います。思い出すほど強まり、使わないと薄れ、相手の反応から好きな話題や自分のきぶんを学びます。[自分で学ぶ記憶と整理](docs/stackchan-control.md#自分で学ぶ記憶と整理)

## 構成

| ディレクトリ | 内容 |
| --- | --- |
| [`stackchan/voice/`](stackchan/voice/) | AKFW のソース、ビルド・書き込みスクリプト、機能（プラグイン）一覧 |
| [`pc/stackchan-control/`](pc/stackchan-control/) | 管理画面。会話、顔・カメラ、首の操作、Wi-Fi／Bluetooth 切替、ファーム更新 |
| [`pc/stackchan-sim/`](pc/stackchan-sim/) | 実機なしで会話と顔を試すシミュレーター |
| [`stackchan/screen-link/`](stackchan/screen-link/) | 公式ファームに PC 画面の受信を足す試験実装 |
| [`scripts/`](scripts/) | 実機の特定、バックアップ、復旧、公式・コミュニティ版の導入 |

## 初めて書き込む

USB でつなぐ StackChan は1台だけにし、首の周りを空けておきます。書き込みは全 Flash のバックアップと検証が済むまで止まります。

1. `nix develop` で開発環境に入り、`task arduino:setup` で固定版の Arduino Core とライブラリを `.local/` に導入します。
2. `task setup:stackchan` で Wi-Fi（2.4GHz）を設定し、会話先を選びます。GPT を使う場合は `2) OpenAI (GPT)` を選びます。OpenAI API キーは GPT 会話と本体の音声認識で共用できます。すでに音声認識用に保存してあれば、Enter で引き継げます。DeepSeek は `1`、OpenCode Go は `3` です。設定は Git 管理外の `stackchan/voice/.env` に保存されます。OpenCode Go と RapidAPI のキーは、リポジトリ直下の `.env`（Git 管理外）に `OPENGO=` と `RAPIDAPI=` で置いても読みます。
3. `task device:init`、`task device:select MODEL=stackchan`、`task device:grant` で書き込み先を固定します。
4. `task device:backup:run` で全 16 MB の Flash を読み出し、SHA-256 を記録します。
5. `task stackchan:build` でビルドし、`task stackchan:flash:run` で書き込みます。
6. `task stackchan:control` で管理画面を起動し、`http://127.0.0.1:8781` を開きます。

公開用の例ヘッダだけでコンパイルを確かめる場合は `task stackchan:build:ci` を使います。実機には触れません。

`task setup:completion` は task のシェル補完（bash・zsh・fish）を `.local/` に生成し、有効にする1行を表示します。

## ほかのファームウェア

| ファームウェア | 用途 | 手順 |
| --- | --- | --- |
| 公式ファーム（StackChan 1.4.3 相当） | 固定した公式ソースと ESP-IDF 5.5.4 で再現ビルド。書き込みはしない | [公式ファームの再現ビルド](docs/stackchan-factory.md) |
| stack-chan コミュニティ版 v1.0.0 | 配布 ZIP を SHA-256 で照合して導入 | [コミュニティ版の導入](docs/community-firmware.md) |

## 検査

```sh
task check            # Shell・YAML・JSON・Python の静的検査、単体テスト、説明書の生成
task security:secrets # 公開対象と Git 履歴を Gitleaks で検査
```

どちらも実機を操作しません。USB シリアル番号、API キー、Flash バックアップは `.env` と `.local/` にだけ置き、公開対象に含めません。
