# StackChan PC画面リンク

[English](README.md)

PC の画面やウィンドウを StackChan に表示します。PC が共有した画面を 320×240 の JPEG にし、公式 [m5stack/StackChan](https://github.com/m5stack/StackChan) 1.4.3 の `AVATAR` アプリへ WebSocket の JPEG 表示経路で送ります。AKFW とコミュニティ版にはこの経路がありません。PC 側の設定は [PC画面リンク](https://hjosugi.github.io/m5stack/screen-link/) にあります。

```sh
cp stackchan/screen-link/.env.example stackchan/screen-link/.env   # PC relay の LAN IP と token
task stackchan:screen-link:build   # 出力: .local/build/stackchan-screen-link-ja/
task stackchan:screen-link:ci      # 公開用の仮値で確認
```

どちらも本体へ書き込みません。`.env`、生成した `sdkconfig`、ファームウェアは Git に入れません。

1. PC と StackChan を同じ 2.4 GHz の LAN につなぐ。
2. PC relay を起動し、ブラウザーで画面共有を始める。
3. StackChan で `AVATAR` アプリを開く。画面いっぱいに表示される。

relay は JPEG を `type + big-endian length + payload` で包み、video-mode と heartbeat も送ります。音声、マイク、カメラ映像は送りません。
