# StackChanAKFM ファームウェア

M5StackChan K151 (CoreS3) 用。顔（M5Stack-Avatar）を表示し、回答は大きさを調整できる吹き出しに出します。
0.3.0の標準構成は音声OFFです。PC・スマートフォンからテキストで会話し、必要になってから音声入力を追加します。
バックエンドはcloud / localの2プロファイルです。本体からの回答読み上げは未実装です。

[MkDocsのファームウェア説明](../../docs/stackchan-voice-firmware.md)と[管理画面の使い方](../../docs/stackchan-control.md)も参照してください。

## 操作

PCの[リモコン管理画面](../../pc/stackchan-control/README.md)から、Wi-Fi／Bluetoothを選んで
本体の首を左右・上下に操作できます。管理画面からテキスト・音声で会話し、顔とカメラの映像も確認できます。
音声導入時の読み上げはブラウザー側で行います。映像取得には本体のWi-Fiが必要です。会話処理中も独立したタスクで操作を受け付けます。
Tailscale経由では、Stackchanの近くにあるPCの同じ管理画面を使用します。

```sh
task stackchan:build
./stackchan/voice/flash.sh --allow-flash --replace-factory-firmware
task stackchan:control
# http://127.0.0.1:8781
```

遠隔操作用キーはビルド時に`.local/stackchan-remote-token`へ生成し、再ビルドで維持します。
本体と管理画面を同じリポジトリ環境で使用してください。キーはブラウザーへ送信しません。
起動時は首を動かさず、操作を受け付けてから動かします。左右±60度・上下0〜75度に制限し、
操作が900ms途絶えると停止します。本体の既存のサーボ較正値を読み、較正値の書換えは行いません。

| 操作 | 動作 |
| --- | --- |
| **画面を短タップ** | 音声入力導入時に録音→音声認識→テキスト回答。未導入なら追加方法を表示 |
| 「スタックちゃん」と呼ぶ | ライブ音声会話を導入し、本体で呼びかけモードに切り替えた場合に会話開始 |
| **画面を長押し（700ms）** | 設定メニュー（**パネル表示**。項目をタッチで切替、「とじる」で保存） |
| （電源ボタン） | 通常の電源（本ファームでは使用しない） |
| 「◯◯っておぼえて」と発話 | その内容をFACTとして記憶（以後の返答に反映） |
| 「usage教えて」と発話 | 今月の使用量・概算コスト |

- 設定メニューは「会話」「マイク」「表示」「情報」「記憶」の5タブ。マイク設定は録音音量・感度・無音終了・発話開始待ち・録音上限を変更できます。
- 表示設定は文字12/16/20/24px、吹き出し幅160/220/280px、横スクロール速度3段階。管理画面でも同じ値を変更できます。
- マイク・ライブ音声会話は標準で未導入。ランチャーで選び、本体へ更新して追加します。ライブは追加後も本体側で開始するまでOFFです。
- 回答が長いと吹き出し内を**電光掲示板のように横スクロール**して読める。
- 考え中の視線、顔の傾き、うなずきはディスプレイ内の動きです。自律プラグインを追加すると、正面付近で小さく首を動かすモードも選べます。
- 「記憶」プラグインはNVSの記憶と気分の値を利用し、会話から選んだ内容を整理します。「会話履歴」プラグインは直近4往復を保持し、保存ONならNVSから復元して、質問の続きを扱います。
- 返事は**カタカナ・ひらがなのみ**（小さい画面で読みやすく）。
- ライブモードは録音とSTTを繰り返すため、cloudではSTT利用量が増えます。双方向の音声ストリーミングではありません。
- 今後の予定・既知の制約（声の方向など）は [ROADMAP.md](ROADMAP.md)。

| モード | 音声導入時のSTT | LLM |
| --- | --- | --- |
| cloud | 設定済みのOpenAI互換STT API | 設定済みのDeepSeek等 |
| local | PC上のOpenAI互換STT | PC上のOllama等 |

- 使用量: cloud利用分のtoken/STT秒をNVSに積算。`usage教えて`と話すと今月の概算コストを表示。
- 回答キャッシュ: 接続先と要求JSON全体を照合し、同じ設定・会話文脈の回答だけをSDから再利用します。最大64スロット、有効期限1時間です。
- プロンプトキャッシュ最適化: 共通の指示を先頭へ配置します。APIが返したキャッシュ済み入力トークン数も管理画面へ表示します。ヒットはAPI側の判定に依存します。
- 秘密情報: WiFi/APIキーは `stackchan/voice/.env`（Git管理外）に置き、build.shが `stackchan_voice_secrets.h` を生成する。

## 使い方

```sh
# 1) 設定（実キーはこのファイルのみ。Git管理されない）
cp stackchan/voice/.env.example stackchan/voice/.env
#   AI会話用のDEEPSEEK_APIを設定。STT_API_KEYは音声を導入するときに設定
#   Wi-Fiは task wifi でPCの現在の接続から取り込める（確認あり）:
task wifi
#   完全ローカルも使うなら PREFER_LOCAL / LOCAL_HOST 等も設定

# 2) ビルド（書込みなし）
task stackchan:build
# 例ヘッダだけで疎通確認するなら: task stackchan:build:ci

# 3) 書込み（StackChanを1台に固定し、全Flashバックアップ確保後）
task device:init && task device:select MODEL=stackchan
task device:grant
./stackchan/voice/flash.sh --allow-flash --replace-factory-firmware
```

## 完全ローカル（任意）

この構成は自分で選んだ場合だけ起動します。音声OFFの標準インストールでは音声モデルをダウンロードしません。
既存の次のコマンドはLLMとSTTの両方を起動するため、ローカル音声も使う場合の手順です。
プラグイン選択に連動したモデルの取得・削除は後続対応です。

```sh
task stackchan:local:up       # Ollama + faster-whisper系サーバを起動
task stackchan:local:status   # 稼働状態を確認（OK/NG）
```

起動後、StackChanの `.env` に `LOCAL_HOST=<PCのIP>` を設定して再ビルド・再書込みし、
**画面長押し→設定メニューの「モード」** で local に切り替える（`PREFER_LOCAL=1` なら起動時からLOCAL）。

## 注意

- 書込みは `stackchan/voice/flash.sh` の安全ゲート（対象1台固定・全Flashバックアップmarker・
  StackChan置換フラグ）を通過した場合のみ実行される。
- cloudのTLSはCA証明書バンドルで検証します。起動後のNTP時刻同期が必要です。
- 単価は概算。改定時は `.ino` の `kPrice*` を更新すること。

0.3.0ではスリープ、期間別使用量、電池・SD情報、履歴保存モード、会話からの自動記憶と整理を追加しました。
案内は10秒で消えます。本体からもプラグイン構成を選び、このPCでUSB更新を開始できます。
詳しい操作と制約は[MkDocsの管理画面説明](../../docs/stackchan-control.md)を参照してください。
