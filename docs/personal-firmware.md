# 個人用 StackChan の設計と接続

日常は C++ 版を起動しておく。会話・時計・タイマー・写真を本体の長押しメニューで切り替え、スマホや AI に操作を任せたいときだけ「スマホ・MCP」を開く。K151 の CoreS3 は 320×240 の画面、16 MiB のフラッシュ、8 MiB の PSRAM を持つ。ボディの首、頭タッチ、LED はボディ検出時に使える。[M5Stack 製品仕様](https://docs.m5stack.com/ja/StackChan)・[Arduino BSP 1.1.1](https://github.com/m5stack/StackChan-BSP/tree/1.1.1)

| どこで動くか | 言語・成果物 | 担当 |
| --- | --- | --- |
| CoreS3 の日常用ファーム | Arduino C++・`StackchanVoice.ino.bin` | 顔、字幕、音、カメラ、センサー、タッチメニュー、LAN 操作。Wi-Fi があれば単体でクラウド AI に質問できる |
| PC または同じ LAN の常駐機 | TypeScript・`pc/stackchan-mcp/server.ts` | MCP クライアントと本体 API を中継。Slack、AI のログイン、デスクトップの設定はホスト側で管理 |
| コミュニティ版 Host を起動した K151 | TypeScript・`desk.xsa` | ドロワーの「集中・休憩」で緑のライトと吹き出しを切り替える。追加機能を本体で動かす別の開発経路 |
| iPhone・Android のブラウザ | 本体が配信する HTML | QR で接続して操作。アプリのインストール、アカウント、PC は不要 |

## スマホと PC を接続する

1. 本体と操作端末を同じ信頼できる Wi-Fi に接続する。本体の顔を長押しし「スマホ・MCP」を開く。
2. スマホはカメラで QR を読む。状態表示、表情、字幕、読み上げ、首、LED、1枚撮影を使える。カメラ画像はその要求に対してブラウザへ返す。
3. PC はリポジトリ直下で次を実行し、本体画面の URL と接続キーを入力する。Node.js 24 以上を使う。

```sh
nix develop
task mcp:setup
node pc/stackchan-mcp/server.ts --pair
```

接続情報は `.local/control.json` に権限 0600 で保存する。複数台で使うときは起動するプロセスごとに `STACKCHAN_URL` と `STACKCHAN_TOKEN` を指定できる。常駐サービスやコンテナでは、そのプロセスからスクリプト、Node、接続情報が読め、本体の LAN アドレスに届くことが条件になる。

接続キーを持つ端末は、本体がリモコンモードの間だけ操作できる。「顔を表示」で接続を保ったまま顔を表示し、顔をタップすると接続画面に戻る。「終了」で待受を止める。「キー更新」でペアリング済み端末の以前のキーを無効にする。HTTP 通信は平文なので家庭内の信頼できる LAN で使う。

### 液晶・カメラを自宅と外出先で見る

スマホの「リモート表示」で「カメラ」か「本体の液晶（顔と字幕）」を選び、「1枚見る」または「連続表示」を押す。液晶は本体側で「顔を表示」した状態で読み取る。鍵を表示している画面は HTTP 409 を返す。カメラは JPEG、液晶は 320×240 の可逆 BMP。連続表示は受信完了ごとに2秒待ち、タブを隠すと自動停止する。音声は付かない。

外出先では、スマホと自宅の Linux 機に Tailscale を導入し、自宅機を subnet router にする。自宅機で IP forwarding を有効にし、本体の予約済み LAN IP を /32 で広告して管理画面で承認し、スマホからその宛先の TCP 80 を許可する。本体でリモコンを開き、スマホに同じ URL と接続キーを入力する。SSH の接続先は自宅機で、本体には HTTP API と USB シリアルを用意している。公式 K151 の見守り機能には StackChan World と工場ファームを使う。[Subnet router](https://tailscale.com/docs/features/subnet-routers)・[Tailscale SSH の対応機種](https://tailscale.com/docs/features/tailscale-ssh)・[StackChan World](https://docs.m5stack.com/en/StackChan)

たとえば本体の予約アドレスが `192.168.1.50` の場合、同じ LAN の専用 Linux 中継機で IP forwarding を有効にし、tailnet にログインしてから `sudo tailscale set --advertise-routes=192.168.1.50/32` を実行する。既に別の経路を広告している中継機では、その経路もカンマ区切りで含める。管理画面の Machines で経路を承認し、自分の端末からのアクセスを許可する。スマホの Wi-Fi を切って Tailscale をオンにし、ブラウザに `http://192.168.1.50/` と本体の接続キーを入力してカメラを1枚取得すると、外出先の経路を確認できる。[IP forwarding・経路の承認・アクセス設定](https://tailscale.com/docs/features/subnet-routers)

自宅機で `sudo tailscale set --ssh` を有効にし、その機器への TCP 22 と SSH ユーザーを tailnet のポリシーで許可すると、手元の SSH クライアントから `ssh ユーザー名@自宅機のMagicDNS名` で接続できる。本体のカメラを見るだけなら SSH の設定は不要。[Tailscale SSH](https://tailscale.com/docs/features/tailscale-ssh)

### スマホと Chrome でプッシュ通知を受け取る

1. 信頼する HTTPS の ntfy サーバーで本人用の非公開トピックを用意する。自分でホストする場合は既定のアクセスを `auth-default-access: deny-all` にし、PC の送信ユーザーにそのトピックの `write-only`、スマホ・Chrome の受信ユーザーに `read-only` を付ける。トピック名を知る人が匿名で読める公開設定では、送信トークンを設定しても通知は公開される。[ntfy の認証・アクセス権](https://docs.ntfy.sh/config/#access-control)
2. ペアリング済みの PC に `.local/push.env` を権限 0600 で作成する。以下の2行を自分のトピックと ntfy 専用の送信トークンに置き換える。デバイスの接続キー、会話、画像は通知に含めない。

   ```dotenv
   STACKCHAN_NTFY_URL=https://notify.example.org/my-stackchan
   STACKCHAN_NTFY_TOKEN=YOUR_PUBLISHER_TOKEN
   ```

3. iPhone・Android は ntfy アプリに同じサーバーと受信ユーザーを追加して購読し、OS の通知を許可する。Chrome はそのサーバーの Web アプリにログインしてトピックを購読し、通知と「Background notifications」を有効にする。タブを閉じても受信できる。PC では Chrome か PWA 自体が起動中である必要がある場合がある。iOS の Web 版は 16.4 以降でホーム画面に追加する。[スマホアプリ](https://docs.ntfy.sh/subscribe/phone/) · [ブラウザでの購読](https://docs.ntfy.sh/subscribe/web/) · [PWA](https://docs.ntfy.sh/subscribe/pwa/)
4. 下の1行目を実行し、受信端末に通知が出ることを確かめる。電池を見守るときは本体の「スマホ・MCP」を開いた状態で2行目を起動する。PC が1分おきに状態を読み、20%以下で1回送る。25%以上に戻ると次の低下を通知できる。監視は Ctrl+C で終了する。

```sh
node --env-file=.local/push.env pc/stackchan-mcp/push.ts test
node --env-file=.local/push.env pc/stackchan-mcp/push.ts watch-battery
```

開発の完了通知は Stop hook のコマンドを `node --env-file=/absolute/path/to/stackchan/.local/push.env /absolute/path/to/stackchan/pc/stackchan-mcp/server.ts --stop-hook` にする。PC がスマホと本体に並行して通知する。自宅で ntfy をホストする場合、Web Push 用の鍵を設定する。純正 iOS アプリへの即時通知は APNs につながる upstream への転送設定も必要になる。[Web Push 設定](https://docs.ntfy.sh/config/#web-push) · [iOS 即時通知](https://docs.ntfy.sh/config/#ios-instant-notifications)

## ホストごとのつなぎ方

下記の CLI 例はリポジトリ直下で実行する。本体 IP は設定済みのブリッジが解決する。最初の動作確認は「StackChan の電池残量を教えて」でよい。

| ホスト | 登録方法 | 用途・確認範囲 |
| --- | --- | --- |
| Claude Code | `claude mcp add --transport stdio stackchan -- node "$PWD/pc/stackchan-mcp/server.ts"` | ローカルで8ツール。登録確認は `claude mcp list`。[公式ガイド](https://code.claude.com/docs/en/mcp) |
| Claude Desktop | Desktop の `mcpServers.stackchan` に `command` と `args` を設定。Node とスクリプトは絶対パス | カメラツールの応答は JPEG の MCP 画像ブロック |
| Codex CLI | `codex mcp add stackchan -- node "$PWD/pc/stackchan-mcp/server.ts"` | ローカル CLI の stdio 登録形式を確認 |
| Gemini CLI | `gemini mcp add stackchan node "$PWD/pc/stackchan-mcp/server.ts"` | ローカル CLI の stdio 登録形式を確認 |
| OpenClaw | 下の `mcp.servers` に登録。保存後 `openclaw mcp doctor stackchan --probe` | Gateway の tool policy と併用できる。[公式 MCP ガイド](https://docs.openclaw.ai/tools/mcp) |
| OpenRyoko | 下の `mcp.custom` に登録。ローカル Claude 社員を入口に使う | 社員ごとの MCP 選択と Claude への引き渡しをソースで確認。SSH 社員やエンジン切替先の動作は個別に検証が必要。[resolver](https://github.com/rsensui2/OpenRyoko/blob/93d2f2baeb63402a708c6bb8efd5b89cb453621d/packages/jimmy/src/mcp/resolver.ts)・[Claude エンジン](https://github.com/rsensui2/OpenRyoko/blob/93d2f2baeb63402a708c6bb8efd5b89cb453621d/packages/jimmy/src/engines/claude.ts) |
| Home Assistant | 下の `rest_command` をオートメーションのアクションに指定 | 例としてタイマー完了時の字幕を、AI や MCP を経由せずに表示。[RESTful Command](https://www.home-assistant.io/integrations/rest_command/) |

**OpenClaw** の設定例。`/absolute/path/stackchan` は Gateway から見える実際のチェックアウトに置き換える。

```json
{
  "mcp": {
    "servers": {
      "stackchan": {
        "command": "node",
        "args": ["/absolute/path/stackchan/pc/stackchan-mcp/server.ts", "--desk"]
      }
    }
  }
}
```

**OpenRyoko** の `~/.ryoko/config.yaml` には既存設定に次の項目を足す。Slack は許可ユーザーの `allowFrom` を設定する。専用の社員定義には `mcp: [stackchan]` を指定できる。ほかの社員がすべての有効サーバーを継承する構成なら、その社員の許可リストも確認する。[OpenRyoko の構成](https://github.com/rsensui2/OpenRyoko#readme)

```yaml
mcp:
  custom:
    stackchan:
      enabled: true
      command: node
      args: [/absolute/path/stackchan/pc/stackchan-mcp/server.ts, --desk]
```

`--desk` は状態・字幕・表情・LED の4操作だけを MCP で公開し、個別のツール呼び出しにも同じ制限を適用する。私用の標準モードはさらに首、写真、読み上げ、録音・文字起こしを使える。これはこの MCP サーバーに対する制限で、ホストが別途与えるシェルやファイル権限には及ばない。録音・撮影は呼び出し時の単発動作。音声の文字起こしと読み上げは本体の OpenAI キーを使う。

**Claude Code の完了通知**だけ使う場合は、Stop の command hook に `node /absolute/path/stackchan/pc/stackchan-mcp/server.ts --stop-hook` を指定する。固定の字幕を送る。会話や作業ファイルの内容は送信しない。

Hermes Agent は `mcp_servers`、nanobot は `tools.mcpServers` に同じ command と args を置く。PicoClaw v0.3.1 の CLI では `picoclaw mcp add stackchan -- node "$PWD/pc/stackchan-mcp/server.ts" --desk` で登録し、実配布版の `picoclaw mcp test stackchan` で4ツールの列挙を確認した。ZeroClaw では `[[mcp.servers]]` に登録して `mcp_bundles` を使う担当へ許可する。各ホストでの実機操作は未検証。[Hermes](https://hermes-agent.nousresearch.com/docs/user-guide/features/mcp)・[nanobot](https://github.com/HKUDS/nanobot/blob/main/docs/configuration.md)・[PicoClaw](https://github.com/sipeed/picoclaw/blob/main/docs/reference/mcp-cli.md)・[ZeroClaw](https://github.com/zeroclaw-labs/zeroclaw/blob/master/docs/book/src/tools/mcp.md)

**Home Assistant** の `configuration.yaml` の例。`secrets.yaml` に `stackchan_notify_url`（例 `http://192.168.1.50/api/notify`）と `stackchan_authorization`（`Bearer ` に続けて本体の接続キー）を設定する。アクション `rest_command.stackchan_notify` に `message` を渡す。

```yaml
rest_command:
  stackchan_notify:
    url: !secret stackchan_notify_url
    method: POST
    headers:
      authorization: !secret stackchan_authorization
    content_type: application/json
    payload: '{{ {"text": message} | to_json }}'
```

## 本体のアプリとセンサー

- **文字と吹き出し**でゴシック・明朝・可変幅ゴシック、字幕帯・吹き出し、16px・20px・8pxを選べる。設定とアプリ一覧の両方から開ける。横幅はグリフごとに測り、日本語・英数字を混ぜても折り返す。字幕は下端の最大3行で、長文は6秒ごとにページを送る。読み上げを有効にすると、回答の冒頭384バイト以内を有料の音声合成に渡す。料金表示に音声合成代は含まれない。
- **首とライト**はボディを検出した K151 のみ。操作時の首の範囲は横 ±90°、縦 5〜85°。**時計・センサー**は電池、加速度、SD 接続、頭タッチ数を表示する。時計は Wi-Fi で時刻同期後に利用できる。Port A に ENV IV を挿して「ENV IV を読む」を押すと温湿度を取得し、状態 API にも返す。単体で使うときはセンサーを購入する必要はない。[M5Stack の首の可動範囲](https://docs.m5stack.com/en/StackChan)・[SHT4x の測定仕様](https://github.com/Sensirion/embedded-sht/blob/master/sht4x/sht4x.c)
- **集中タイマー**は25分の集中と5分の休憩を交互に選べる。終了音の後、次をタップして開始する。**SD 写真**は microSD の `/photos` に置いた JPEG を順に表示する。「撮って質問」はカメラとクラウド AI を使う。
- 電波・周辺機器の診断は別用途のファームとして扱う。日常版で公開する状態は自分の本体・接続センサーの測定値。専用機能の候補として赤外線家電、NFC、ESP-NOW リモコン、音声の Realtime API がある。ここで実装した音声対話は録音、文字起こし、回答の順で処理する。[公式ファームの実装](https://github.com/m5stack/StackChan)・[AI Stack-chan Ex](https://github.com/ronron-gh/AI_StackChan_Ex)

## 出典を本体で読む

検索の回答を受けたら、長押し →「検索の出典」で最大4件を順番に選ぶ。「本文を読む」で本体が HTTPS を直接開く。リーダーは UTF-8 の HTML・テキストを先頭64 KiBまで受信し、最大8 KiBの文字を抽出する。450バイトまでの URL はここに表示する QR を直接読める。長い URL（最大2048バイト）も「スマホ・MCP」の QR で接続し、スマホで「出典を表示」を押すと元記事を開ける。JavaScript の実行、ログイン、PDF・画像描画、リダイレクトや圧縮応答の処理はスマホ側で行う。

## 自発行動

「会話の設定」の自発行動をタップすると、オフ → のんびり → 探検好き → 甘えんぼの順に変わる。1〜60分の設定間隔、JST の時間帯、元気・好奇心、頭タッチから次の反応を選ぶ。最近の会話、画面タッチ、メニュー・スマホ操作を優先する。首を振る場合は K151 の現在角から6度だけ動かす。オフラインで実行できる。USB 実機での体感・実角度は確認が必要。

## 認証付きの履歴を Supabase に保存する

1. 自分の Supabase プロジェクトの SQL Editor で [history.sql](../pc/stackchan-mcp/history.sql) を実行する。Auth で本人のメールを確認し、パスワードを設定する。本人だけが使う場合は登録後に新規サインアップを閉じられる。
2. ローカルのリポジトリ直下で `mkdir -p .local`、`install -m 600 /dev/null .local/history.env`（新規作成時のみ）。エディタで次の4値を保存する。プロジェクトの **publishable key** を使う。

```dotenv
STACKCHAN_DB_URL=https://YOUR_PROJECT.supabase.co
STACKCHAN_DB_PUBLISHABLE_KEY=sb_publishable_YOUR_PROJECT_KEY
STACKCHAN_DB_EMAIL=YOUR_EMAIL
STACKCHAN_DB_PASSWORD=YOUR_PASSWORD
```

3. PC を本体とペアリングし、本体の「スマホ・MCP」を開く。次のコマンドをリポジトリ直下で実行する。

```sh
node --env-file=.local/history.env pc/stackchan-mcp/history.ts save
node --env-file=.local/history.env pc/stackchan-mcp/history.ts list
```

`save` を実行するたび、ユーザー認証後に電池残量・起動秒数・頭タッチ回数を1行保存する。記録時刻と所有者は DB が設定する。`list` はログイン中の本人の新しい20行を返し、本体の接続は不要。写真・会話・位置・端末の接続キーはテーブルの列に含まれない。無料枠は調査時点で DB 500 MB、利用が1週間ない無料プロジェクトは一時停止される。[無料枠の条件](https://supabase.com/pricing)・[Supabase RLS](https://supabase.com/docs/guides/database/postgres/row-level-security)

## ファームを本体で切り替える

普段の機能切替は長押しメニューで完結し、フラッシュの消去・再起動は発生しない。OS ごと切り替えたい場合は、16 MiB の CoreS3 用 **M5Launcher 3.0.0** が候補になる。

1. 工場版の状態で全フラッシュのバックアップを取る。このリポジトリでは `task device:backup:run`。純正アプリとのペアリングを含む設定も入るため、バックアップは私用に保管する。
2. 初回は USB で CoreS3 用 Launcher を導入する。以降は Launcher の SD メニューまたは WebUI で対応ファームを選べる。SD は MBR・FAT32 の SDHC が上流の推奨。[M5Launcher](https://github.com/bmorcelli/Launcher/tree/3.0.0)
3. 個人版のアプリ単体イメージは `.local/build/voice/StackchanVoice.ino.bin`。キーなしのビルドは `.local/build/voice-ci/StackchanVoice.ino.bin`。この個人版では SD と NVS を利用し、独立した assets パーティションを要求しない。キーなし版でも、本人の microSD のルートに1行の平文ファイル `openai.key` を置いて再起動するとクラウド会話を使える。優先順はビルド時のキー、カードのキー。Launcher を維持する運用では、USB の全体書き込みとイメージの種類に注意する。
4. **StackChan World** の遠隔映像やアバター操作を使うときは工場版を起動する。**kisaragi-mochi/stackchan-mcp** の既製 gateway を使うときは同プロジェクトの xiaozhi ファームを起動する。前者は専用のスマホアプリ・サーバー、後者は Python gateway と WebSocket で通信する。本リポジトリのブラウザと stdio ブリッジは個人版用。[純正モバイルアプリ](https://github.com/m5stack/StackChan/tree/main/app)・[コミュニティ MCP](https://github.com/kisaragi-mochi/stackchan-mcp)
5. 複数ファームの同時常駐には、アプリのサイズ以外に NVS、assets、OTA の書き込み先の整合が必要。純正版は4 MiB の assets を使用する。xiaozhi の OTA は専用構成を前提とする。工場版と各派生版の同居・復帰は実機未検証で、復旧基準は USB バックアップとする。[純正版のパーティション表](https://github.com/m5stack/StackChan/blob/main/firmware/partitions.csv)・[Launcher のパーティション管理](https://github.com/bmorcelli/Launcher/tree/3.0.0#readme)

## 本体用 TypeScript MOD をビルドする

Community Host v2.1.0 の `m5stackchan_cores3` を対象とする。Moddable SDK 10.1.0 の `xsc` と `xsl` を PATH に置き、リポジトリ直下で `task mod:build` を実行する。`.local/build/mod-desk/desk.xsa` が生成される。Host の `xs` パーティションにインストールする形式で、Arduino 版とは起動環境が異なる。ビルド時にアーカイブの形式・長さと XS 17.9 を検査する。上流のセットアップ済み firmware ディレクトリからは、`npm run mod -- /absolute/path/stackchan/.local/build/mod-desk/modules/manifest.json` で実機の Host を検査してから書き込める。[SDK 10.1.0](https://github.com/Moddable-OpenSource/moddable/releases/tag/10.1.0)・[Community Host の MOD 導入](https://github.com/stack-chan/stack-chan/blob/v2.1.0/web/editor/README.md#installing-to-a-real-device)

## 検証範囲

`task check` は字幕の改行、設定とシミュレータ、TypeScript の型、MCP の stdio と模擬本体間の HTTP 通信、共有プロファイルの操作制限、MOD のドロワー操作、秘密情報を検査する。本体用のビルドは `task stackchan:build:ci` と `task mod:build`。GitHub Actions の CI は成功時に、この2つのイメージを `stackchan-images` として保存する。LCD の見え方、サーボの実角度、カメラ、マイク、QR 接続、実サービス経由の操作、ファーム切替と工場版復帰は実機での確認項目。
