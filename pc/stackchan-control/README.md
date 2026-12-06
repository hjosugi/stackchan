# StackChanAKFM 管理画面

AKFWファームを使うM5StackChan K151とテキスト・音声で会話し、顔・カメラを見ながら首を操作します。
標準構成は音声OFFです。ランチャーで必要な機能を選び、本体へ更新して追加します。
同じ画面でWi-Fi／Bluetoothを切り替えます。画面はPCで動き、PCから本体へ通信します。
公式版やコミュニティ版のファームとはプロトコルが異なります。

詳細は[MkDocsの管理画面ガイド](../../docs/stackchan-control.md)と[ファームウェアの説明](../../docs/stackchan-voice-firmware.md)にあります。

## 起動

```bash
task stackchan:build
./stackchan/voice/flash.sh --allow-flash --replace-factory-firmware
task stackchan:control
```

[管理画面](http://127.0.0.1:8781)を開きます。初回は`uv`で固定版依存を導入します。
ランチャーで管理画面が起動済みのときは、`task stackchan:control`は起動中のアドレスを表示して終了します。
USBは初回書き込みに必要です。以後の操作はWi-FiまたはBluetoothで行います。

- **Wi-Fi:** 本体のLAN IPv4アドレス、または`stackchan-voice.local`を入力し「接続・切り替え」。
- **Bluetooth:** 「近くのStackchanを検索」し、本体を選んで「接続・切り替え」。PCにBluetoothアダプターが必要です。BLEで接続すると、本体のWi-Fiアドレスも取得できます。
- **会話:** 「会話」でテキストを送信。マイク入力は認識結果を確認してから送信します。回答は本体と管理画面に表示し、ブラウザー側の読み上げも選べます。
- **映像:** 「顔を見る」「カメラを見る」で切り替えます。操作・会話がBluetoothでも、映像は本体のWi-Fi経由です。
- **操作:** ジョイスティックをドラッグ、方向ボタンを長押し、または矢印キー。離すと停止します。「正面に戻す」は左右0度・上下0度（本体の較正済みの正面）へ移動します。スペースキーでも停止できます。
- **切り替え:** 旧接続で停止してから新接続を検証します。成功した設定のみ`.local/stackchan-control/config.json`へ保存します。

首の範囲は左右±60度、上下0〜75度、速度は5〜45度/秒です。表示する角度はサーボからの読出し値です。
起動・接続確認・Bluetooth検索だけでは首を移動しません。サーボの位置モードや較正値を確認できない場合は操作を無効にします。

## 外出先からTailscaleで使う

管理画面を動かすPCを起動したままにします。別のPC・スマートフォンから同じTailnetへ接続して開きます。
会話・操作の通信方式は、管理画面で選んだWi-Fi／Bluetoothのままです。
`task stackchan:control`はPCのTailscale IPv4でも待ち受けます。起動時に表示された`http://<Tailscale IP>:8781`で利用できます。スマホのキーボードの音声入力も使えます。
画面のマイクボタンにはHTTPSが必要なので、使う場合は以下を設定します。

```bash
# 管理画面が動いているPCで実行。既存のServe設定を先に確認する。
tailscale serve status
tailscale serve --bg --https=8443 http://127.0.0.1:8781
```

初回にServeの有効化URLが表示された場合は、Tailnet管理者が有効化してから再実行します。
表示されたHTTPS URLへアクセスします。Tailscale ServeのアクセスはTailnet内に限定されます。
この構成で本体にTailscaleをインストールする必要はありません。
`run.sh`単体はループバックだけ、`--tailscale`付きはPCのTailscale IPv4にも待ち受けます。
PCのTailscale DNS名を自動で許可します。
追加の名前を使う場合は`./pc/stackchan-control/run.sh --tailscale --public-host <hostname>`を指定します。

## ランチャーと更新

Linuxのアプリ一覧に追加し、管理画面を開きます。

```bash
./pc/stackchan-control/launch.sh --install-shortcut
```

以後はアプリ一覧の「StackChanAKFM 管理画面」か`launch.sh`で起動できます。
systemdのユーザーサービスを使うため、ターミナルを閉じても動きます。ログイン中のPCを起動しておいてください。
「ランチャー」ではファームのビルド・USB更新、PC依存関係の同期・再起動、説明書の生成ができます。
更新はこの作業フォルダーのソースを使います。GitHubからの取得や任意の外部ファームのインストールは行いません。
本体更新は対象機器の照合と既存の全Flashバックアップ確認を通り、成功した版とバイナリーのSHA-256を`.local/packages/`に保存します。
更新中は操作を止めます。失敗しても成功扱いにせず、画面にログを残します。
管理画面を止めるには`systemctl --user stop stackchan-control`を実行します。

## 実装と確認

- 本体: Wi-FiのHTTP APIとBLE GATTで同じ認証付きJSONコマンドを受け付けます。
- PC: `aiohttp`で管理画面を配信し、HTTPまたは`bleak`で本体へ中継します。通信キーは`.local/stackchan-remote-token`を使用し、Web APIには返しません。
- 停止: ブラウザーからの操作が900ms途切れると、本体の独立したモータータスクが停止します。PC側が操作を自動更新することはありません。通信断・ブラウザー終了・音声API待ちで首が動き続けることを防ぎます。
- Wi-FiとBLEはLAN／近距離通信用です。外部からはPCのTailscale経由でアクセスします。

```bash
task stackchan:control:test
```

テストは実機を動かさず、操作範囲、停止タイマーの桁あふれ、通信切替時の停止順序、切替失敗時の保存、誤った応答、クロスオリジン要求の拒否を確認します。
