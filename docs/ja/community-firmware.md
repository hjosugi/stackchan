# コミュニティ版

[English](../community-firmware.md)

[stack-chan/stack-chan](https://github.com/stack-chan/stack-chan) v1.0.0 は K151 用の別のファームウェアです。AKFW と置き換わり、管理画面では使えません。配布 ZIP の SHA-256 は [`versions.env`](../../versions.env) で固定しています。

## Web インストーラーで入れる

1. Web Serial に対応したブラウザーで [Web Firmware Installer](https://stack-chan.github.io/stack-chan/web/flash/) を開く。
2. ダウンロードモードに入る（緑の LED が点くまでリセットを押す）。
3. 汎用の `M5Stack CoreS3` ではなく `M5StackChan CoreS3` を選び、`INSTALL STACK-CHAN` を押す。
4. 終わったらリセットを押す。

## コマンドで入れる

```sh
task device:detect
task device:init
task device:select MODEL=stackchan
task device:grant
./scripts/install-community-stackchan.sh --allow-flash --replace-factory-firmware
```

検証済みの全 Flash バックアップがないときは、M5Burner を用意してから `--official-recovery-ready` を足します。スクリプトは、固定した実機、ZIP の SHA-256、イメージの種類、セキュリティの状態、K151 用の3つの書き込み先を確かめ、書き込みごとに照合します。

## Wi-Fi と MOD

Wi-Fi が未設定なら BLE の設定モードで起動します。画面に触れたままリセットを押し、[Preferences](https://stack-chan.github.io/stack-chan/web/preference/) から SSID とパスワードを送ります。認証情報はブラウザーでだけ入力し、`.env`、文書、Git には書きません。MOD、ブロックエディター、顔エディター、シミュレーターは [MOD Gallery](https://stack-chan.github.io/stack-chan/web/mod-gallery/) から開けます。
