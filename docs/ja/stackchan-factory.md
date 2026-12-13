# 公式ファームのビルド

[English](../stackchan-factory.md)

公開されている [m5stack/StackChan](https://github.com/m5stack/StackChan) のソースを、固定したコミットと ESP-IDF v5.5.4 で、表示言語を日本語にしてビルドします。本体へは書き込みません。

```sh
task stackchan:factory:setup       # StackChan、StackChan-BSP、ESP-IDF v5.5.4、ツールチェーンを .local/ に入れる
task stackchan:factory:build       # 出力: .local/build/stackchan-factory-ja/
```

- URL とコミットは [`config/upstream.lock`](../../config/upstream.lock) と照合します。取得済みのソースに手元の変更があれば中止します。
- ビルドは上流の依存を取得し、各コミットと同梱の `xiaozhi-esp32` パッチを確かめ、首の動きのホストテストを実行し、ESP32-S3 向けにビルドし、生成した `sdkconfig` で日本語が有効・英語が無効であることを確かめます。
- 公開する差分は [`config/stackchan/sdkconfig.defaults.local`](../../config/stackchan/sdkconfig.defaults.local) だけです。手元のサーバー URL などは、上流の取得先の Git 管理外の `firmware/sdkconfig.defaults.local` に書き、このリポジトリには入れません。
- 公開ソースは工場出荷のイメージより古いことがあるため、自動の書き込みは用意していません。工場版には M5Burner で戻します（[復旧](recovery.md)）。
