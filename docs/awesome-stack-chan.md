# Awesome Stack-chan 全41件の調査

2026年11月29日、日本時間。コミュニティの一覧から、目次・バッジ・投稿案内を除く全41件のリンク先を照合した。GitHub は README・リリース・実ファイル、記事と作品ページは作者の公開内容を読んだ。YouTube の動画3本は公式の配信情報までの確認で、全編視聴と各作品の実機試験は行っていない。[調査対象の一覧（94082ac）](https://github.com/stack-chan/awesome-stack-chan/blob/94082aca4fac9d0c2c17031469d953cb69089ffa/README.md)

K151 でカメラを使うなら CoreS3 向けの DevCam、PC の AI から操作するなら K151 向けの stackchan-mcp が参考になる。SD から複数ファームを起動する BinsPack は Core2 用で、K151 の書き込みには本機用イメージを選ぶ。[個人版の接続・操作ガイド](personal-firmware.md)

## 入門（4件）

| 資料で確認したこと | 掲載先 |
| --- | --- |
| コミュニティの整備・開発ノート。工具、機体の種類、Arduino 版の索引がある。調べたい型番から記事をたどれる。 | [Stack-chan Cosense](https://scrapbox.io/stack-chan/) |
| Moddable と TypeScript の本家。K151 用 Host、Web インストーラー、シミュレーター、MOD の配布先がまとまっている。 | [Stack-chan](https://github.com/stack-chan/stack-chan) |
| 基板・ケース・ファームを組み立てる入口。初期世代の情報を含むので、書き込み時は本家 README のターゲット表と突き合わせる。 | [Stack-chan Documentation](https://stack-chan.github.io/stack-chan/) |
| 開発者が公開した原作の作品ページ。設計の背景、写真、派生作品を見られる。 | [Stack-chan on Protopedia](https://protopedia.net/prototype/2345) |

## ハードウェア（2件）

| 資料で確認したこと | 掲載先 |
| --- | --- |
| タカオ版キットの頒布者がまとめた部品・組み立て資料。SG90 と SCS0009 でケース・取り付け条件が異なる。 | [Takao Kit Notes](https://raspberrypi.mongonta.com/about-products-stackchan-m5gobottom-version/) |
| アールティ版の基板・ケース・ファームと専用の書き込み手順。RT キットを組むときの出典。 | [RT Stack-chan](https://github.com/rt-net/stack-chan) |

## 3D プリント部品（6件）

| 資料で確認したこと | 掲載先 |
| --- | --- |
| タカオ版の造形データ集。SCS0009 用ケースなど、サーボやボトムごとにディレクトリが分かれている。 | [Takao 3D Models](https://github.com/mongonta0716/3DPrinter_Models) |
| 360 Unit 用のサーボスペーサーと USB-C 部品の上下。STEP と STL がある。 | [Stack-chan 360 Unit Parts](https://github.com/washishi/stack-chan_360unit/tree/main/3D_Model) |
| リンク先の実ファイルは LEGO コネクターとミニフィギュアの 3DM 2点。K151 の取り付け寸法や画面素材は別途確認が必要。 | [Xiaozhi Avatar Face](https://github.com/Gitshaoxiang/xiaozhi-esp32-avatar/tree/main/3Dfiles) |
| 本家の dev/v1.0 にある筐体とサーボ取り付けの資料。機械寸法を調べるときに使う。 | [Stack-chan Case](https://github.com/stack-chan/stack-chan/tree/dev/v1.0/case) |
| Basic v2.7 と SG90 用の磁石式ケース。STEP・STL と日本語説明書がある。 | [Basic v2.7 Magnetic Body](https://github.com/kim-xps12/stack-chan/tree/feature/magnet_shell_basic_v2.7/case/contributed/magnet_shell_basic_v2.7_SG90) |
| M30 ケース用の左右の猫耳パーツ。GitHub のディレクトリ API で STEP/STL のファイルを確認した。 | [NekomimiLED for M30 Case](https://github.com/washishi/nekomimi_led_M30/tree/main/case) |

## ファームウェア（10件）

| 資料で確認したこと | 掲載先 |
| --- | --- |
| Arduino から PWM・SCS・Dynamixel サーボと YAML 設定を扱うライブラリ。サーボ方式を選べる。 | [stackchan-arduino](https://github.com/stack-chan/stackchan-arduino) |
| robo8080 氏の AI StackChan2 の利用手順。音声認識・音声合成・AI 側で用意する設定を追える。 | [AI StackChan2 README](https://github.com/robo8080/AI_StackChan2_README) |
| 一覧が指しているのは ToshihiroMakuuchi 氏の派生版。左右の画面タッチによる内蔵／猫耳 LED パターンの切替がある。 | [AI StackChan2](https://github.com/ToshihiroMakuuchi/AI_StackChan2) |
| Core2 用の SD-Updater 対応 BIN 集。メニューから Bluetooth スピーカーやラジオなどを選ぶ実例。 | [BinsPack for StackChan Core2](https://github.com/NoRi-230401/BinsPack-for-StackChan-Core2) |
| CoreS3 の内蔵カメラで顔を検出し、会話を始める。画面隅にカメラ画像を表示し、サイレントモードでは顔を追う。 | [AI StackChan DevCam](https://github.com/ronron-gh/AI_StackChan2_DevCam) |
| A2DP の音声とアバター・サーボを組み合わせる。作者が挙げる対象は Basic/Gray/M5Go、Fire、Core2 系。 | [Bluetooth Simple](https://github.com/mongonta0716/stackchan-bluetooth-simple) |
| M5GoBottom キット用。PWM サーボのセンター出しや組み立て時の確認に使う。 | [Stack-chan Tester](https://github.com/mongonta0716/stack-chan-tester) |
| M5GoBottom 用に移植されたインターネットラジオ。音声再生を顔表示と組み合わせた作例。 | [M5Unified StackChan Radiko](https://github.com/robo8080/M5Unified_StackChan_Radiko) |
| micro:bit 用の基板・筐体を含むロボット。ホストや電装が異なる工作例。 | [Stack-chan bit](https://github.com/akita11/Stack-chan_bit) |
| Core2 v1.0 / Core2 for AWS 向け。SD の起動メニューを使い、作者は v1.1 を対象外としている。 | [SDU AI StackChan2](https://github.com/NoRi-230401/SDU-AI_StackChan2) |

## ソフトウェア（2件）

| 資料で確認したこと | 掲載先 |
| --- | --- |
| Stretch3 を入口に Scratch からロボットと遊ぶ作者の作品。遠隔操作の UI を子ども向けに設計するときの例。 | [Scratch with Stack-chan](https://protopedia.net/prototype/4967) |
| M5bitLess と Scratch をつないだ作者の作品。micro:bit 系の仕組みを利用する別の操作方式。 | [Stack-chan meets Scratch with M5bitLess](https://protopedia.net/prototype/4957) |

## AI と会話（4件）

| 資料で確認したこと | 掲載先 |
| --- | --- |
| K151 用 ESP-IDF ファームと PC のゲートウェイ。MCP 経由の首・顔・LED・カメラ・音声操作の実装例。 | [stackchan-mcp](https://github.com/kisaragi-mochi/stackchan-mcp) |
| CoreS3 ほかに対応。音声認識・対話・音声合成をつなぐ構成、Realtime API、画面をフリックしてアプリを切り替える設計。 | [AI StackChan Ex](https://github.com/ronron-gh/AI_StackChan_Ex/) |
| Atom Echo 系の最小構成。ブラウザで Wi-Fi・AI を設定し、会話を試せる。作者はサーボとウェイクワードを省いている。 | [AI StackChan Minimal](https://github.com/A-Uta/AI_StackChan_Minimal) |
| M5Stack の StackFlow リリース。外付け LLM 環境向けの参考資料。今回の個人版は追加の LLM モジュールを必要としない。 | [StackFlow Releases](https://github.com/m5stack/StackFlow/releases) |

## MOD

一覧の Mods 欄は掲載0件。公開済みの MOD は本家の Gallery で機種と起動方法を確認できる。[コミュニティ版 MOD Gallery](https://stack-chan.github.io/stack-chan/web/mod-gallery/)


## 製作記（4件）

| 資料で確認したこと | 掲載先 |
| --- | --- |
| Core2 の版の違い、部材選び、組み立ての過程を作者が記録。旧型キットを入手したときの参考。 | [Stack-chan Build Notes](https://sukkirishitasora.hatenablog.com/entry/2025/09/05/101932) |
| SG90 の選定と製作工程を写真で追える。Whisper、VOICEVOX、ChatGPT を組み合わせる構成を解説。 | [AI Stack-chan Build Guide](https://note.com/lionlab/n/n2367739374d9) |
| Core2 の Arduino 環境、ライブラリ、サーボ用ピンのトラブルシューティング。 | [Core2 StackChan Setup](https://murasan-net.com/2025/04/14/m5stack-core2-stackchan-setup/) |
| 磁石式ケース、タカオ版基板、SG90 2個を使った製作者の記録。部品の組み合わせと取り付け時の調整を記載。 | [Stack-chan Assembly](https://senbaku.info/2023/10/24/stackchan/) |

## 記事（2件）

| 資料で確認したこと | 掲載先 |
| --- | --- |
| アールティ版で AI 会話をセットアップした作者の記録。対象ボード別の M5Burner 設定を確認できる。 | [AI Stack-chan RT Setup](https://zenn.dev/karaage0703/articles/33bee5711bed66) |
| M5Stick や AtomS3 など、Core 系以外で組んだ個体の実例。画面・電池の違いが分かる。 | [Stack-chan on Non-Core M5 Devices](https://qiita.com/Azuma_Kinjo/items/c6084b9b20c97573f7f8) |

## 動画とチャンネル（4件）

| 資料で確認したこと | 掲載先 |
| --- | --- |
| コミュニティのチャンネル。イベントや作品の動画を探す入口。チャンネルページを確認。 | [Stack-chan YouTube Channel](https://www.youtube.com/@stack-chan) |
| 夢波ねいち氏による M5Burner 版の作り方・前半。YouTube のタイトルと制作者を確認。 | [Stack-chan Kit Assembly](https://www.youtube.com/watch?v=nKvgkgAQz84) |
| Welch man 氏による AI StackChan2 PLUS のセットアップ。タイトルに「旧版」の表示がある。YouTube の配信情報を確認。 | [AI Stack-chan Setup](https://www.youtube.com/watch?v=Tit3mTCMoYY) |
| 夢波ねいち氏による ChatGPT API を使う AI スタックチャンの作り方。YouTube のタイトルと制作者を確認。 | [AI Stack-chan PlatformIO Setup](https://www.youtube.com/watch?v=UF3eAtXTjYc) |

## コミュニティ（3件）

| 資料で確認したこと | 掲載先 |
| --- | --- |
| 写真付きの作例集。勤怠管理など、会話以外の用途や外装のアイデアを探せる。 | [Stack-chan Gallery](https://okimoku.com/gallery/) |
| ProtoPedia API v2 で関連作品を並べ、傾向を眺められる作者の Web アプリ。 | [Stack-chan Zoo](https://protopedia.net/prototype/6477) |
| 2025年の作者別・日付別の記事索引。小型個体の工作や製作の振り返りなどがある。 | [Stack-chan Advent Calendar 2025](https://qiita.com/advent-calendar/2025/stack-chan) |
