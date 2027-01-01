# 検証

[English](../stackchan-verification.md)

リポジトリのルートで実行します。最初の3つは実機に触れません。

| 確認 | コマンド |
| --- | --- |
| 静的検査、単体テスト、説明書の生成 | `nix develop --no-write-lock-file -c task check` |
| 管理画面のブラウザー検証（本体の API は模擬。Playwright と Chromium が要る） | `task stackchan:control:browser:test` |
| ファームのビルド | `nix develop --no-write-lock-file -c task stackchan:build` |
| 本体への書き込み | `nix develop --no-write-lock-file -c task stackchan:flash:run` |
| 再起動後の版、導入記録、音声モード | `task stackchan:status` |
| 管理アプリを介さず MCP から実機を読み取る | `nix develop --no-write-lock-file -c task stackchan:mcp:verify` |
| 変更後の管理アプリの再起動 | `systemctl --user restart stackchan-control.service` |
| 公開前の秘密情報の検査 | `nix develop --no-write-lock-file -c ./scripts/scan-secrets.sh` |

- ブラウザー検証は `PLAYWRIGHT_MODULE`（Node モジュールのパス）、`PLAYWRIGHT_CHROMIUM`（ブラウザーの実行ファイル）、`STACKCHAN_UI_URL` を受け付けます。通信の切り替え、離したときの停止、二重送信、全タブの 320・1200 CSS px 幅、文字 200% を確かめます。
- `task stackchan:build:ci` は公開用の設定例で Rust 版をビルドします。
- `task stackchan:rust:test` は実機と API キーがなくても使えます。音声・予算・タイマー・記憶・センサーの再接続・モーター停止と、MCP の引数・権限・標準入出力を確認します。`task check` には従来の C++ 版との互換性を確かめるテストも含まれます。

## 実機の確認

1. `task stackchan:status` で本体と導入記録のビルド ID、音声モード、入力、週・月の予算を照合します。書き込み直後に USB が再認識された場合は、登録済みの端末で `task device:grant-port` を使い、一時アクセスを認証します。
2. [MCP](stackchan-mcp.md) の `diagnostics` で `engine=rust`、マイクのフレーム数の増加、`read_errors` と `stalled` を確認します。`stacks` は各タスクのスタック使用量の余裕です。USB の場合はシリアルモニターを終了し、`./scripts/stackchan-mic.sh status` と `./scripts/stackchan-mic.sh level` を使います。音量測定は文字起こしに送信しません。
3. `sensors` で3種類の `ready` と読み値を確認します。管理画面の「試す」は設定された動作の確認です。「起きて聞く」は録音・送信があり得ます。実際のタッチ・なでる・長押し・ゆらす・手をかざす・暗くなる・明るくなる動作も別に確認します。
4. [端子と接続](hardware-inventory.md)を確認して電源を切り、対応ユニットを接続します。再起動後に未接続の項目が連続発火せず、接続した項目だけが有効になることを調べます。復帰直後に触れ続けた指や開いたメニューから録音を始めないことを確認します。故障や断線の再現はホストテストで行い、サーボを手で押さえないでください。
5. 起動時のあいさつ、画面タップ、メニュー、呼びかけ、記憶件数を確認します。クラウドに送る試験では `budget` の前後を比較し、文字起こしと会話の消費を区別します。

本体のログ、画像、設定、バックアップは `.local/` に置き、公開しません。
