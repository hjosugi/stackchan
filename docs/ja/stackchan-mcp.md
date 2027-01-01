# StackChan を MCP から操作する

[English](../stackchan-mcp.md)

`pc/stackchan-mcp` は [Rust SDK](https://github.com/modelcontextprotocol/rust-sdk) を使う標準入出力の MCP サーバーです。AKFW 0.8.0 の本体に Wi-Fi で直接つながります。管理画面を閉じたまま使えます。MCP を起動しただけでは録音・撮影・質問の送信や首の駆動は始まりません。

## 最初の接続

1. [本体への書き込み](safe-workflow.md)に使った PC で、`.local/stackchan-remote-token` があることを確認します。中身をコピーする必要はありません。
2. 本体と PC を同じ信頼できる LAN につなぎます。通常は `stackchan-voice.local` でつながります。接続できない場合は [管理画面](stackchan-control.md)で Wi-Fi の接続先を保存します。
3. リポジトリのルートで実行します。

```sh
nix develop --no-write-lock-file -c task stackchan:mcp:build
.local/build/mcp/release/stackchan-mcp --help
```

接続を試すには `nix develop --no-write-lock-file -c task stackchan:mcp:verify` を実行します。標準の読み取り専用12操作で導入記録と照合し、センサーの接続状態、予算、タスクのスタック残量、待受中のマイクの更新を調べます。センサーの `false` はその時点で利用できないことを示します。録音開始、クラウドへの送信、撮影、首の移動は行いません。通常の `task check` はこの実機テストを除外します。

長時間の確認には秒数（1〜86,400）を指定します。次の例では、1時間にわたり約1分ごとに同じ接続でセンサー、メモリ、タスクのスタック残量、待受状態を読みます。起動時間の不連続や待受中のマイク停止を検出すると失敗します。一時的な読み取りエラーは累計と現在の接続状態で確認できます。

```sh
nix develop --no-write-lock-file -c env AKFW_VERIFY_SECONDS=3600 task stackchan:mcp:verify
```

MCP クライアントに標準入出力で起動するサーバーを登録します。次の例の `/path/to/stackchan` はリポジトリの絶対パスに置き換えます。標準の配置では実行ファイルの位置から `.local` を特定します。バイナリを移動した場合は `STACKCHAN_HOME` にペアリング済みの `.local` の絶対パスを指定してください。

```json
{
  "mcpServers": {
    "stackchan": {
      "command": "/path/to/stackchan/.local/build/mcp/release/stackchan-mcp",
      "args": [],
      "env": {"STACKCHAN_HOME": "/path/to/stackchan/.local"}
    }
  }
}
```

最初に `status`、`diagnostics`、`sensors`、`budget` を呼びます。これらは外部 AI の利用枠を消費しません。ターミナルで `task stackchan:mcp` を実行した場合も、標準入力に JSON-RPC が届くまで待ちます。

## 有効にする操作を選ぶ

必要なものだけ `args` に足します。例えば `["--chat"]` を渡すと質問を送れます。機能を絞ると、クライアントに渡すツール定義も小さくなります。

| 引数 | 使えるツール |
| --- | --- |
| なし | `status`、`hardware`、`diagnostics`、`stacks`、`budget`、`mic_settings`、`screen_settings`、`behavior_settings`、`sensors`、`usage`、`listening_stats`、`timer_status` |
| `--desk` | `notify`、`set_face`、`set_led`、`sound`、`display_frame`。画面に表示中の文章も取得できます |
| `--control` | `move_head`、`home`、`stop`、`sleep`、`wake`、`autonomy_pause`、`autonomy_resume`、`timer_start`、`timer_change` |
| `--chat` | `chat_once`、`chat`、`chat_status`、`chat_reset`。`chat_reset` は直近の会話履歴を消します |
| `--voice` | `mic_level`、`mic_cancel`、`listen`、`speak` |
| `--camera` | `take_photo`。カメラの画像をクライアントに返します |
| `--personal` | `assistant_settings`、`history`、`memory_summary`、`memory`、`brain`。登録した名前や記憶を読めます |
| `--settings` | `assistant_config`、`screen_config`、`mic_config`。本体に保存します |
| `--control --voice` | `sensor_test`。保存済みの動作が「起きて聞く」なら録音を始めます |
| `--control --voice --settings` | `behavior_config`。待ち受け、センサー、履歴、自律動作の設定を保存します |

`timer_start` と `timer_change` には直前の `timer_status` の `revision` が必要です。首を動かす前は周囲を空けてください。左右は −60〜60°、上下は 0〜75°（3°未満は3°）、速度は毎秒 5〜45°です。移動の継続信号が900ミリ秒を超えて途絶えると本体が停止処理に入ります。

## 公式のツール名を使う

`args` を `["--robot"]` にすると、[M5Stack 公式 K151 の MCP](https://github.com/m5stack/StackChan/blob/5832c4816a51861735958ec8332057be32db6083/firmware/main/hal/hal_mcp.cpp) と同名の6操作だけを公開します。他の引数とは併用できません。首・ライト・通知の変更が可能になります。接続には AKFW が必要です。

| ツール | 引数と制約 |
| --- | --- |
| `self.robot.get_head_angles` | 実測した `yaw`、`pitch` を度数で取得 |
| `self.robot.set_head_angles` | `yaw`（−60〜60）、`pitch`（0〜75）の一方または両方。省略した軸には書き込まない。`speed` は100〜1000（初期値150）。AKFW では10分の1を毎秒の度数とし45で制限 |
| `self.robot.set_led_color` | `red`・`green`・`blue` は各0〜168。指定しない色は0。低輝度で30秒間点灯。録音中の表示とタイマー満了を優先 |
| `self.robot.create_reminder` | `duration_seconds` は1〜86400（初期値60）、`message` は UTF-8 で120バイト以内、`repeat` は初期値 `false`。通知 ID を返す |
| `self.robot.get_reminders` | ID、間隔、通知文、繰り返し設定をまとめて取得。通知文はクライアントから読める |
| `self.robot.stop_reminder` | `id` で特定の通知を取り消す |

通知は本体のメモリに最大5件保持します。接続を切っても続き、再起動で消えます。会話やメニューが終わってから画面と短い音で知らせます。音声合成やチャットの API は呼びません。通常のタイマーとは独立しています。

## 音声と予算

- `mic_level` は本体で音量だけを測ります。`mic_settings` の `calibration` に状態が出ます。取り消しは `mic_cancel` の `trial_id` に測定 ID を指定します。
- `listen` は録音して文字起こしに送ります。`speak` は短い文を Abacus の `gpt-audio-mini` に送り、本体で再生します。通常の会話では読み上げ API を呼びません。
- `chat_once` は質問文だけを送り、履歴や記憶の読み書きを省きます。`chat` は本体の通常の会話処理を使います。送信したか分からないときは再送する前に `chat_status` と `budget` を確認します。
- [本体の利用上限](stackchan-voice-firmware.md)は本体発の API 利用に適用されます。MCP クライアント側の AI 料金や他の端末での消費は含みません。

接続先は管理アプリの `.local/stackchan-control/config.json` の `wifi_host` です。プライベート IPv4、共有アドレス帯、これらに解決される単一ラベルの `.local` 名を受け付けます。本体との HTTP は暗号化されません。外部公開やポート転送を避けてください。Abacus のキーは MCP 設定に入れません。
