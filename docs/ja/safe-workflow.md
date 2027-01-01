# 安全な実機手順

[English](../safe-workflow.md)

本体をリセットする・書き込む手順には、どれも明示のフラグが要ります。`task check` ではどれも実行しません。

## 体の安全

ファームウェアがサーボに給電するため、リセットや書き込みの後に頭が動くことがあります。

- 平らで安定した場所に置く。
- 頭、台座、USB ケーブルの周りを空ける。指や顔を近づけない。
- サーボの関節を手で回さない。
- 書き込みが終わるまで USB と電源を抜かない。

## 対象の実機を固定する

```sh
task device:detect                 # USB の属性だけを読む。ポートは開かない
task device:init                   # この実機の USB シリアルを .env（権限 0600）に保存
task device:select MODEL=stackchan # 製品、FQBN、SoC、Flash 容量を一組で固定
task device:grant                  # このポートに一時的な ACL。抜くと消える
```

USB を挿し直した後や PC の再起動後も使うには、通常のユーザーで
`task device:grant:persist:run` を実行し、端末で管理者認証を行います。
登録済みの VID、PID、シリアルが一致する USB 機器のポートにだけ、自分の UID の
読み書き ACL が付きます。SSH からも使えます。`./scripts/install-udev-rule.sh --check`
で、書き込まずに照合できます。

NixOS では `/usr/local/lib/udev/rules.d`、ほかの Linux では `/etc/udev/rules.d`
にルールを保存します。ホスト側に `setfacl` が必要です。権限を取り消すには、
照合時に表示されたファイルだけを管理者権限で削除し、
`sudo udevadm control --reload-rules` を実行して USB を挿し直します。

## 全 Flash をバックアップする

```sh
task device:backup:run             # 本体をリセットする
task device:backup:usbjtag:run     # USB-Serial-JTAG で分割読み出しが失敗するとき
```

USB シリアル、VID:PID、ポートが `.env` と一致するかを確かめ、Secure Boot か Flash Encryption が有効なら中止し、16 MB 全体を読んで容量と SHA-256 を照合します。そのあとで初めて、書き込みを許す marker を作ります。バックアップは `.local/backups/` に置きます。NVS に Wi-Fi の認証情報が入っていることがあるので、共有しないでください。読み出しが途中で失敗したら、ファイルを消し、marker も作りません。

## AKFW を書き込む

```sh
task stackchan:build
task stackchan:flash:run
task stackchan:status
```

`stackchan:flash:run` は、固定した実機、検証済みバックアップの marker、`--allow-flash`、`--replace-factory-firmware` がそろったときだけ書き込みます。書き込む直前にも実機を確かめ、呼びかけのモデルを `model` 領域へ送ります。バックアップがないときは、`task stackchan:flash:i` が確認してから書き込みます。この場合は M5Burner での復旧を前提にします（[復旧](recovery.md)）。書き込み後は手を離し、最初の起動を見守ります。

## シリアルモニター

ポートを開くだけで、DTR/RTS により ESP32-S3 がリセットされることがあります。

```sh
./scripts/monitor.sh --allow-reset
```
