# 自分用 StackChan ファームウェア

画面をタップして質問すると、CoreS3 のマイクで録音し、画面最下部に答えが出ます。文字起こしは Whisper、回答は GPT-6.1 Terra を Wi-Fi 経由で直接呼びます。書き込み後は PC を閉じて使えます。

## 本体での操作

| 操作・発話 | 動作 |
| --- | --- |
| 顔を短くタップ | 最長8秒録音。話し終わると自動で送信 |
| 顔を700ms長押し | アプリ一覧を開く。会話の設定・スマホ操作・首とライト・集中タイマー・SD 写真・時計から選ぶ |
| 「明日の横浜の天気は？」 | Web 検索で地域と日付を指定して予報を確認 |
| 「天気の地域は横浜」 | 次回から使う地域を本体に保存 |
| 「調べて」「検索して」 | 雑談中でもネット検索。長押し →「検索の出典」→「本文を読む」。スマホには QR で渡せる |
| 用途 → 英会話 | 英語で会話し、日本語のヒントを表示。直前2分以内の1往復を引き継ぐ |
| 用途 → 調べもの | 質問に Web 検索を使う |
| 見て答える | カメラを対象に向けて項目をタップし、「この英語はどういう意味？」などと話す。録音後に1枚撮影し、質問と JPEG を GPT に送る |
| 「○○っておぼえて」 | microSD にメモ。新しいものから最大6件を回答に反映 |
| 今月の使用量 | トークン数、文字起こし時間、SDキャッシュの利用回数、Web検索回数、概算料金を表示 |

顔を長押し →「文字と吹き出し」で、ゴシック・明朝・可変幅ゴシック、8 / 16 / 20 px、字幕帯・吹き出しを選べます。下部に実際の書体で見本が出ます。字幕は最大3行で、長文は6秒おきに改ページします。出典の記事は同じ書体で「次へ」「前へ」を押して読みます。

![実際のフォントで描いたゴシック8px、明朝16px、可変幅ゴシック20pxと吹き出しの見本](docs/subtitle-preview.png)

「会話の設定 → 自発行動」では、のんびり・探検好き・甘えんぼを選べます。待機中は時間帯、頭をなでたこと、会話で変わった気分に応じて、顔・字幕・首の動きを本体で選びます。初期値はオフです。

通常はタッチで録音します。「よびかけ」を有効にすると、声を検出した録音を Whisper に送り、「スタックちゃん」を含む場合に応答します。写真は撮影した回のリクエストにだけ使い、端末に画像ファイルを保存しません。

## スマホ・Claude Code・OpenClaw から使う

本体とスマホを同じ Wi-Fi に接続し、顔を長押しして「スマホ・MCP」の QR を読みます。「リモート表示」で、カメラの景色か本体の液晶を選び、「1枚見る」「連続表示」で確認できます。液晶を見るときは本体で「顔を表示」を選びます。「出典を表示」から直近の検索結果も開けます。外出先では自宅の PC または Raspberry Pi を Tailscale の中継役にし、同じ画面に接続します。SSH での管理先は自宅機です。[接続と設定](docs/personal-firmware.md) · [調査レポートの HTML](docs/index.html) · [コミュニティの掲載先41件](docs/awesome-stack-chan.md)

スマホや Chrome には、本人用の ntfy トピックでプッシュ通知を届けられます。自宅 PC は電池が20%以下になったとき、または開発ツールから返答が届いたときに定型文を送ります。[通知の設定](docs/personal-firmware.md#スマホと-chrome-でプッシュ通知を受け取る) · [GitHub で読む調査レポート](docs/README.md)

## 自分向けに変える

- 自分の指示を UTF-8 で microSD のルートに `stackchan.txt` として保存し、設定で「用途 → カスタム」を選びます。上限は512バイトです。たとえば「旅先で使う一言を英語で示し、次の行に日本語訳を書いて」。
- `stackchan/voice/.env` の `OPENAI_MODEL` で `gpt-6.1-terra`（既定）または `gpt-4o-mini` を選べます。ビルド時設定です。
- 雑談は原則192出力トークン、検索は512出力トークン・最大1ツール呼び出し。通常の独立した質問は microSD に回答をキャッシュします。検索・写真・英会話は毎回新しい回答を取得します。
- 月の目安は `MONTHLY_BUDGET_USD`（既定5ドル）で変更できます。表示は標準単価による概算で、予算超過時も会話を続けられます。

## 初回セットアップ

配布ビルドは Wi-Fi、OpenAI、ペアリングの個人情報を含めずに作成します。公開した時点のファーム・MOD・調査レポートをまとめた [配布 ZIP](https://github.com/hjosugi/stackchan/raw/refs/heads/main/downloads/stackchan-public.zip) を展開すると、`index.html` からオフラインでも読めます。`downloads/commit.txt` はイメージのソース、`downloads/SHA256SUMS` は各ファイルの照合値です。[以降の main ビルド](https://github.com/hjosugi/stackchan/actions/workflows/ci.yml)

配布版を使う場合は下記の手順3で対象を特定し、`task device:backup:run` で工場ファームと設定をバックアップします。次に ZIP の `downloads/` で `sha256sum -c SHA256SUMS` を実行し、`esptool --chip esp32s3 --port /dev/ttyACM0 write-flash 0x0 StackchanVoice.ino.merged.bin` で書き込みます。`/dev/ttyACM0` は確認したポートに置き換えてください。統合イメージは本体の全 16 MiB を置換します。起動後は自分の microSD の `openai.key` と本体の Wi-Fi 設定を使えます。自分でビルドする場合は次の手順です。

1. 本体から OpenAI を使う場合は、リポジトリ直下の非公開ファイル `.env` に `OPENAI_API_KEY` を設定します。キーをファームに埋め込まずに使う場合は、キーだけを1行で自分の microSD のルートに `openai.key` として保存し、キーなしビルドで起動します。カード上のキーは平文です。
2. `nix develop` で開発環境に入り、`task arduino:setup`、`task stackchan:build` の順に実行します。実機用のキーとファームは Git 管理外の `.local/` に生成されます。コンパイルのみの検査には `task stackchan:build:ci` を使えます。
3. 本体を1台接続し、`task device:init`、`task device:select MODEL=stackchan`、`task device:grant` で対象を固定します。全 Flash バックアップを確保し、`task stackchan:flash:run` で書き込みます。
4. 本体を長押しして「会話の設定 → Wi-Fi せってい」を選び、2.4GHz の SSID とパスワードを入力します。接続に成功すると次回起動時にも使えます。事前に Wi-Fi を指定する場合は `stackchan/voice/.env.example` を同じ場所の `.env` にコピーして設定します。

## セキュリティと開発ツール

- OpenAI への接続には ESP32 の CA バンドルと時刻同期を使います。ビルド時に API キーを設定した実機用バイナリには、そのキーが含まれます。配布・CI の検証には仮設定で作るビルドを使ってください。
- `task security:secrets` は公開対象、ステージ済みの変更、Git 履歴を Gitleaks で検査します。開発時は `rtk git status` などでコマンド出力を短くし、`rtk gain` で削減状況を確認できます。

CoreS3 のカメラと microSD は M5Stack の Arduino 例を、OpenAI への直接接続はコミュニティ版の実装を参照しています。[カメラ](https://github.com/m5stack/M5CoreS3/tree/main/examples/Basic/camera)・[microSD](https://github.com/m5stack/M5CoreS3/tree/main/examples/Basic/sdcard)・[StackChan の GPT 実装](https://github.com/stack-chan/stack-chan/blob/v2.1.0/firmware/mods/examples/provider-dialogues/dialogue-chatgpt.ts)
