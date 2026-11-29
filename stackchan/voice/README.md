# 自分用 StackChan ファームウェア

画面をタップして質問すると、CoreS3 のマイクで録音し、画面最下部に答えが出ます。文字起こしは Whisper、回答は GPT-6.1 Terra を Wi-Fi 経由で直接呼びます。書き込み後は PC を閉じて使えます。

## 本体での操作

| 操作・発話 | 動作 |
| --- | --- |
| 顔を短くタップ | 最長8秒録音。話し終わると自動で送信 |
| 顔を700ms長押し | アプリ一覧を開く。会話の設定・スマホ操作・首とライト・集中タイマー・SD 写真・時計から選ぶ |
| 「明日の横浜の天気は？」 | Web 検索で地域と日付を指定して予報を確認 |
| 「天気の地域は横浜」 | 次回から使う地域を本体に保存 |
| 「調べて」「検索して」 | 雑談中でもネット検索。検索結果のリンクは設定の「検索の出典」で確認 |
| 用途 → 英会話 | 英語で会話し、日本語のヒントを表示。直前2分以内の1往復を引き継ぐ |
| 用途 → 調べもの | 質問に Web 検索を使う |
| 見て答える | カメラを対象に向けて項目をタップし、「この英語はどういう意味？」などと話す。録音後に1枚撮影し、質問と JPEG を GPT に送る |
| 「○○っておぼえて」 | microSD にメモ。新しいものから最大6件を回答に反映 |
| 今月の使用量 | トークン数、文字起こし時間、SDキャッシュの利用回数、Web検索回数、概算料金を表示 |

字幕は画面の横幅を使い、標準16pxの日本語ゴシックで最大3行を表示します。長い回答は6秒ごとに次のページへ進み、最後まで読むと先頭に戻ります。「会話の設定」の2ページ目で20px・8pxも選べます。

![同じ日本語を8px・16px・20pxで描いた横幅320pxの表示見本](../../docs/subtitle-preview.png)

通常はタッチで録音します。「よびかけ」を有効にすると、声を検出した録音を Whisper に送り、「スタックちゃん」を含む場合に応答します。「じはつ」は本体内の定型文を使います。写真は撮影した回のリクエストにだけ使い、端末に画像ファイルを保存しません。

## スマホ・Claude Code・OpenClaw から使う

本体とスマホを同じ Wi-Fi に接続し、顔を長押しして「スマホ・MCP」の QR を読んでください。ブラウザから表情・首・ライトを操作し、写真や字幕も扱えます。PC 側は TypeScript の MCP ブリッジを使用します。OpenRyoko、Home Assistant、純正スマホアプリ、本体用 TypeScript MOD、ファームの切替手順をまとめました。[接続例と設計](../../docs/personal-firmware.md)

## 自分向けに変える

- 自分の指示を UTF-8 で microSD のルートに `stackchan.txt` として保存し、設定で「用途 → カスタム」を選びます。上限は512バイトです。たとえば「旅先で使う一言を英語で示し、次の行に日本語訳を書いて」。
- `stackchan/voice/.env` の `OPENAI_MODEL` で `gpt-6.1-terra`（既定）または `gpt-4o-mini` を選べます。ビルド時設定です。
- 雑談は原則192出力トークン、検索は512出力トークン・最大1ツール呼び出し。通常の独立した質問は microSD に回答をキャッシュします。検索・写真・英会話は毎回新しい回答を取得します。
- 月の目安は `MONTHLY_BUDGET_USD`（既定5ドル）で変更できます。表示は標準単価による概算で、予算超過時も会話を続けられます。

## 初回セットアップ

1. 本体から OpenAI を使う場合は、リポジトリ直下の非公開ファイル `.env` に `OPENAI_API_KEY` を設定します。キーをファームに埋め込まずに使う場合は、キーだけを1行で自分の microSD のルートに `openai.key` として保存し、キーなしビルドで起動します。カード上のキーは平文です。
2. `nix develop` で開発環境に入り、`task arduino:setup`、`task stackchan:build` の順に実行します。実機用のキーとファームは Git 管理外の `.local/` に生成されます。コンパイルのみの検査には `task stackchan:build:ci` を使えます。
3. 本体を1台接続し、`task device:init`、`task device:select MODEL=stackchan`、`task device:grant` で対象を固定します。全 Flash バックアップを確保し、`task stackchan:flash:run` で書き込みます。
4. 本体を長押しして「会話の設定 → Wi-Fi せってい」を選び、2.4GHz の SSID とパスワードを入力します。接続に成功すると次回起動時にも使えます。事前に Wi-Fi を指定する場合は `stackchan/voice/.env.example` を同じ場所の `.env` にコピーして設定します。

## セキュリティと開発ツール

- OpenAI への接続には ESP32 の CA バンドルと時刻同期を使います。ビルド時に API キーを設定した実機用バイナリには、そのキーが含まれます。配布・CI の検証には仮設定で作るビルドを使ってください。
- `task security:secrets` は公開対象、ステージ済みの変更、Git 履歴を Gitleaks で検査します。開発時は `rtk git status` などでコマンド出力を短くし、`rtk gain` で削減状況を確認できます。

CoreS3 のカメラと microSD は M5Stack の Arduino 例を、OpenAI への直接接続はコミュニティ版の実装を参照しています。[カメラ](https://github.com/m5stack/M5CoreS3/tree/main/examples/Basic/camera)・[microSD](https://github.com/m5stack/M5CoreS3/tree/main/examples/Basic/sdcard)・[StackChan の GPT 実装](https://github.com/stack-chan/stack-chan/blob/v2.1.0/firmware/mods/examples/provider-dialogues/dialogue-chatgpt.ts)
