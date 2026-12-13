# 復旧

[English](../recovery.md)

## まず USB を疑う

USB の認識の失敗を、ファームウェアの故障と取り違えないでください。`error -71` や再接続の繰り返しが見えたら、次の順に確かめます。

1. データ通信対応の USB-C ケーブルを差し直す・替える。
2. ハブや延長を外し、PC に直接つなぐ。
3. PC の別の USB ポートを試す。
4. 同じ実機が安定して見えるまで `task device:detect` を繰り返す。

## ダウンロードモード

底面のリセットボタンを、緑の LED が点くまで（約3秒）押してから離します（[M5Stack の StackChan 文書](https://docs.m5stack.com/en/StackChan/)）。本体がリセットされるので、頭の周りを空けておきます。

## 全 Flash バックアップから戻す

バックアップを取ったのと同じ実機をつなぎます。

```sh
task device:detect
task device:grant
./scripts/restore-flash.sh --allow-flash .local/backups/stackchan/<UTC時刻>/flash-16777216.bin
```

USB シリアル、VID:PID、ポートが `.env` と一致すること、ファイルが `.local/backups/` の下にあること、SHA-256 が一致すること、大きさが Flash 容量と同じことを確かめてから書き戻します。書き込み中は抜かないでください。

## バックアップがないとき

まだ Flash を上書きしていなければ、先にバックアップを取ります。上書き済みなら、M5Burner で公式ファームに戻します。

1. [M5Stack の StackChan 文書](https://docs.m5stack.com/en/StackChan/)から M5Burner を入手する。
2. 台座側の USB-C をデータ対応ケーブルでつなぎ、ダウンロードモードに入る。
3. `Only Official` を有効にして `StackChan` を検索し、`Download` してからポートを確かめて `Burn` する。
4. リセットを押し、画面、サーボ、音声、Wi-Fi を確かめる。

## Secure Boot・Flash Encryption

どちらかが有効なら、読み出したイメージはバックアップとして使えず、スクリプトは中止します。eFuse は変更しないでください。
