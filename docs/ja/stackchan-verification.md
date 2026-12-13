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
| 変更後の管理アプリの再起動 | `systemctl --user restart stackchan-control.service` |
| 公開前の秘密情報の検査 | `nix develop --no-write-lock-file -c ./scripts/scan-secrets.sh` |

- ブラウザー検証は `PLAYWRIGHT_MODULE`（Node モジュールのパス）、`PLAYWRIGHT_CHROMIUM`（ブラウザーの実行ファイル）、`STACKCHAN_UI_URL` を受け付けます。通信の切り替え、離したときの停止、二重送信、全タブの 320・1200 CSS px 幅、文字 200% を確かめます。
- `task stackchan:build:ci` は公開用の例ヘッダでコンパイルします。
- `task check` は、スリープなどの動作、センサー、記憶、描画、遠隔操作の C++ 方針テストもコンパイルして実行します。

テストで確かめられないことは本体で確かめます。起動時のあいさつ、画面のタップ、本体のメニュー、センサーで起きたことそれぞれ（管理画面の「試す」の後に実際のセンサーで）、名前での呼びかけ、「設定 → センサーの動作」の値です。

本体のログ、画像、設定、バックアップは `.local/` に置き、公開しません。
