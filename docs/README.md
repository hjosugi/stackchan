# StackChan 開発レポート

2026年11月29日調査。対象は M5Stack 公式キット K151 と、その頭部のベースになった CoreS3。個人版のファーム、スマホからの操作、コミュニティの資料を調べた。[K151 の仕様](https://docs.m5stack.com/en/StackChan) · [CoreS3 の仕様](https://docs.m5stack.com/en/core/CoreS3)

| したいこと | 個人版での操作と条件 |
| --- | --- |
| スマホで景色・液晶を見る | 顔を長押しして「スマホ・MCP」の QR を読む。カメラは JPEG、液晶の顔と字幕は 320×240 の BMP。「連続表示」は受信後2秒で次の画像を取得する。液晶を見るときは本体で「顔を表示」を選ぶ。 |
| 外出先から見る・SSH する | 自宅の Linux PC または Raspberry Pi を Tailscale の subnet router にし、本体のアドレスを1台分だけ広告する。スマホのブラウザは同じ接続キーを使う。SSH の宛先は自宅機。[経路と設定例](personal-firmware.md#液晶カメラを自宅と外出先で見る) |
| スマホ・Chrome に通知する | 自宅機から本人の ntfy トピックに、電池が20%以下になったことや開発の返答完了を送れる。端末で購読と通知許可が必要。[受信端末と中継の設定](personal-firmware.md#スマホと-chrome-でプッシュ通知を受け取る) |
| 声で調べた記事を読む | 検索後に「検索の出典 → 本文を読む」。本体は UTF-8 の HTML とテキストを読める。ログインや JavaScript が必要なページは、出典の QR またはペアリングしたスマホの「出典を表示」で元のサイトを開く。 |
| 表情・字幕に個性を出す | 「文字と吹き出し」で3書体・3サイズから選ぶ。待機中の動作は「会話の設定 → 自発行動」で、のんびり・探検好き・甘えんぼを選ぶ。時刻や頭タッチを使う反応は端末内で動く。 |
| 認証付きで履歴を残す | 個人版は Supabase Auth で本人を識別し、電池残量などを1回1行で手動保存する。個人1台の利用なら Neon も Supabase も月0ドルが目安。Neon Free は DB 1 GB・月100 CU 時間で、有料の Launch に最低月額はない。Supabase Free は DB 500 MB、Pro は月25ドルから。[Neon](https://neon.com/docs/introduction/plans) · [Supabase](https://supabase.com/pricing) |

![ゴシック、明朝、可変幅ゴシックの字幕と吹き出しの見本](subtitle-preview.png)

## ファーム選びと資料

- スマホの純正アプリ StackChan World を使う場合は工場ファームが対応する。K151 で本体のファームを選び直す候補は CoreS3 用の M5Launcher。純正の assets、個人版の Arduino パーティション、xiaozhi の OTA に違いがあるため、相互の切り替えと復帰には実機確認が要る。[公式ファーム](https://github.com/m5stack/StackChan) · [M5Launcher 3.0.0](https://github.com/bmorcelli/Launcher/releases/tag/3.0.0)
- コミュニティの Awesome Stack-chan の掲載先41件を確認した。機種別のファーム、3D 部品、Scratch、工作記録、動画の配信情報を、リンク先ごとに一覧にした。[全41件の調査](awesome-stack-chan.md)
- AI ホストとの接続、外付け ASR による日本語の固定コマンド認識、記事表示の制限、Neon と Supabase の料金試算は完全版に収録した。ZIP を展開して `index.html` を開くと、資料とフォント見本を手元で読める。[完全版とファームの ZIP](https://github.com/hjosugi/stackchan/raw/refs/heads/main/downloads/stackchan-public.zip) · [接続・操作ガイド](personal-firmware.md)

CoreS3 向けのコンパイルと、ブラウザでカメラ・液晶の模擬応答を受け取るテストを実施した。実カメラの画質、実画面の読み出し、実際のスマホ回線からの Tailscale 経路は未検証。[テストとビルドの実行記録](https://github.com/hjosugi/stackchan/actions/workflows/ci.yml)
