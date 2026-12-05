# StackChanAKFM ファームウェア

StackChanAKFMは、M5StackChan K151用にこのリポジトリで開発するファームウェアです。
本体に顔を表示し、音声・テキストによる会話、首の操作、顔とカメラの映像取得をまとめています。
0.3.0では機能をビルド時に選択できます。標準構成は音声入力・ライブ音声会話がOFFで、本体マイクを起動しません。
PC・スマートフォンで使う画面は[管理画面の使い方](stackchan-control.md)を参照してください。

## できること

| 機能 | 入力・操作 | 結果 |
| --- | --- | --- |
| 本体で会話 | 本体の画面を短くタップして話す | 音声を文字に変換し、LLMの返事を顔の吹き出しに表示 |
| 管理画面で会話 | テキスト入力、ブラウザーまたはスマホの音声入力 | 同じ会話処理へ送り、返事を本体と管理画面に表示 |
| 首の操作 | ジョイスティック、方向ボタン、矢印キー | 左右・上下のサーボを動かす |
| 通信の切り替え | 管理画面の「設定」 | PCと本体の間をWi-FiまたはBluetoothに切り替える |
| マイクの調整（導入時） | 本体の設定画面または管理画面 | 録音音量・声の検出感度・無音終了・発話開始待ち・録音上限を変更し、NVSへ保存 |
| 吹き出しの調整 | 本体の「表示」または管理画面 | 文字サイズ・幅・横スクロール速度を変更し、NVSへ保存 |
| 顔を見る | 管理画面の「顔を見る」 | 本体へ描画した顔のフレームをWi-Fiで取得 |
| カメラを見る | 管理画面の「カメラを見る」 | 本体のGC0308カメラ映像をWi-Fiで取得 |
| 外出先から操作 | TailscaleでPCの管理画面へ接続 | PCを中継して同じ会話・映像・首の操作を使う |

音声操作を導入した場合、読み上げは管理画面を開いたPC・スマートフォンの音声合成を使います。本体スピーカーでの回答読み上げは実装していません。
カメラ映像の表示とLLMの会話は独立しています。カメラ画像をLLMへ送って内容を説明させる機能はありません。

## 構成

```text
PC / iPhone / Android のブラウザー
          │ 同じPCならlocalhost、外出先ならTailscale
          ▼
PCの管理画面サーバー（aiohttp、8781番）
          ├─ Wi-Fi HTTP / Bluetooth BLE → 会話・首の操作
          └─ Wi-Fi HTTP → 本体の顔・カメラ画像
          ▼
M5StackChan K151
          ├─ 会話処理 → cloud / local のLLM
          ├─ 本体マイク → cloud / local のSTT
          ├─ Avatar → 本体ディスプレイ・顔の映像
          └─ 独立したモータータスク → サーボ
```

本体にTailscaleを入れる必要はありません。PCを本体の近くで起動しておきます。
Bluetoothは会話と操作用です。映像、およびLLM/STTへ接続する会話処理には、本体のWi-Fi接続が必要です。

## ビルドと書き込み

初期環境は[安全な実機手順](safe-workflow.md)を参照してください。
`task setup`で固定版のBoard Manager、M5Unified、M5Stack-Avatar、StackChan-BSP等を導入します。

1. `stackchan/voice/.env.example`を`stackchan/voice/.env`へコピーする。既に設定済みなら上書きしない。
2. Wi-Fiと、使用するAPI・ローカルサーバーを設定する。
3. 対象機器をStackchanに固定し、全Flashバックアップと検証済みmarkerを確保する。
4. ビルド・書き込み・管理画面の起動を行う。

```bash
task stackchan:build
./stackchan/voice/flash.sh --allow-flash --replace-factory-firmware
task stackchan:control
```

書き込みには既存の安全ゲートが適用されます。機器の識別・バックアップが不足している場合は処理が止まります。
音声版のビルドと書き込みは共通ロックで直列化します。書き込み前に全Flashバックアップの実ファイル・容量・SHA-256を再検証し、ビルド時に記録したSHA-256と一致するバイナリーをアップロードします。
CI用ビルドは`.local/build/voice-ci/`を使用し、実機用バイナリーを上書きしません。
既存の公式版・コミュニティ版を置き換えるため、その画面・機能と同時には動作しません。

実キーを使わずコンパイルのみ確認する場合は`task stackchan:build:ci`です。
例ヘッダの遠隔操作キーは空なので、CI用ビルドのリモコン・映像APIは無効です。

## 設定

秘密情報はGit管理外の`stackchan/voice/.env`に保存します。Wi-Fi・APIの変更は再ビルド・再書き込みで反映します。

| 項目 | 役割 |
| --- | --- |
| `WIFI_SSID` / `WIFI_PASSWORD` | 本体が接続する2.4GHz Wi-Fi |
| `DEEPSEEK_API` / `DEEPSEEK_HOST` / `DEEPSEEK_MODEL` | cloudモードの会話先 |
| `STT_API_KEY` / `STT_HOST` / `STT_MODEL` | 本体マイクのcloud音声認識先 |
| `PREFER_LOCAL` | 起動時のモード。`0`=cloud、`1`=local |
| `LOCAL_HOST` / `LOCAL_LLM_PORT` / `LOCAL_LLM_MODEL` | 本体から到達できるPC上のLLM |
| `LOCAL_STT_PORT` / `LOCAL_STT_MODEL` | PC上の音声認識サーバー |
| `MONTHLY_BUDGET_USD` | 概算コストの警告目安。API利用を強制停止する上限ではない |

cloudモードではAI会話を選んだ場合にLLMキー、本体の音声入力を選んだ場合にSTTキーが必要です。
音声OFFではSTTキーを要求しません。`PREFER_LOCAL=1`ではcloudキーを要求しません。
管理画面のマイク入力にはブラウザー側の音声認識を使うため、本体マイクのSTT設定とは別です。
ブラウザーの音声認識が端末内だけで処理されるとは限りません。

遠隔操作の共有キーはビルド時に`.local/stackchan-remote-token`へ生成され、同じ値をファームに埋め込みます。
再ビルドでキーは維持します。PCの管理画面サーバーだけが読み、ブラウザーへは返しません。
別のPCへ管理画面を移す場合は、このキーを非公開の方法で移すか、新しいキーで本体を再ビルドしてください。

## 本体の操作

| 操作 | 動作 |
| --- | --- |
| 画面を短くタップ | 音声入力を導入し、音声モードを選んだ場合に録音。標準8秒、設定で4〜20秒。未導入なら案内を表示 |
| 画面を700ms長押し | 設定メニューを表示 |
| メニューの「モード」 | cloud / localを切り替える |
| 「会話」タブの音声設定 | OFF / タップ / 呼びかけを選ぶ。未導入のモードは選べない |
| 「マイク」タブ | 録音音量・検出感度。「録音時間の設定へ」で無音終了・発話開始待ち・上限を変更 |
| 「表示」タブ | 吹き出しの文字サイズ・幅・流れる速さを変更 |
| 「情報」タブ | 電池・SD・期間別使用量・本体からのプラグイン導入 |
| 「記憶」タブ | 学習した内容の確認・整理・削除 |
| 「とじる」 | 保存して顔の表示へ戻る |
| 「usage教えて」 | 本体の音声または管理画面から期間別の使用量を確認 |
| 「○○っておぼえて」 | 会話に使う情報を記憶 |

管理画面の会話は本体のメニューを閉じてから処理されます。
会話の記憶・キャッシュ・個性は既存の音声処理と共通です。画面内の顔の傾き・うなずきと、物理的な首のサーボ操作は別の処理です。

マイクの標準値は音量100%、検出感度3、無音終了1秒、発話開始待ち4秒、録音上限8秒です。
発話開始までの無音を録音時間に含めず、上限20秒のバッファーは音声入力を導入した場合だけPSRAMへ確保します。
録音開始時に設定を取得し、その発話が終わるまで固定します。録音した16bit PCMを指定倍率で増幅し、
範囲を超える値は飽和させます。検出感度1〜5のRMS閾値は1100、800、550、350、200です。
無音時間は100msごとの録音チャンクで判定するため、設定値から最大100ms弱の差が生じます。
M5Unifiedのマイク設定は機種ごとの初期値を維持します。[M5Unified Mic Class](https://docs.m5stack.com/en/arduino/m5unified/mic_class)

設定の保存は録音・会話処理を持つArduinoループが行います。HTTP/BLEのコールバックから直接録音やNVS書き込みを始めません。
APIは保存待ち・保存済み・保存失敗を区別し、設定読取・変更はサーボの停止タイマーを延長しません。

## 機能の選択と会話のキャッシュ

管理画面のランチャーで選んだ構成を`.local/stackchan-control/plugins.json`へ保存し、ビルドに使います。
`stackchan/voice/plugins.json`が機能ID・依存関係・標準構成の定義です。ソース識別値とインストール記録には選択した構成も含みます。
標準のビットマスクは510、タップ音声入力とライブ会話を加えた構成は1535です。
たとえば`./stackchan/voice/build.sh --ci --plugins=1535`で音声ありのコンパイルだけを確認できます。実機への書き込みや選択状態の変更は行いません。

- 会話履歴は直近4往復。保存しない／履歴のみ／履歴と記憶を切り替え、保存ONではNVSから再起動後に復元します。各メッセージをUTF-8の文字境界で制限します。
- 回答キャッシュは接続先と要求JSON全体をSHA-256で識別します。SDの`/cache-v2/`に最大64スロット、1時間有効で保存し、別の会話文脈への誤った再利用を防ぎます。正しい現在時刻が未取得なら使用しません。
- プロンプトキャッシュ最適化は、固定の指示と記憶を先頭へ配置し、履歴・変化する気分・今回の質問を後ろへ置きます。
- 使用量は日本時間で日別にNVSへ記録し、直近32日分から期間別に集計します。会話には常時表示せず、情報画面で確認します。旧月次合計は予算計算用に維持します。

DeepSeekのキャッシュはAPI側で自動適用され、ヒットは保証されません。このプラグインのOFFはAPI側のキャッシュ停止を意味しません。
[DeepSeek Context Caching](https://api-docs.deepseek.com/guides/kv_cache/)、[Chat Completion API](https://api-docs.deepseek.com/api/create-chat-completion/)。

顔・表示設定・Wi-Fi管理は基本機能です。音声OFFではマイク初期化・録音・STTを行いません。
本体だけのOTA、キャラクター音声等の未完了事項は[次の追加項目](stackchan-next.md)で管理します。

## 首の動作と停止

左右は本体から見た向きです。yawの正方向が左、負方向が右です。
範囲は左右±60度、上下0〜75度、速度は5〜45度/秒。中央は左右0度・上下0度です。
起動時に既存の較正値を読み、サーボの位置モードとフィードバックを確認します。較正値やサーボEEPROMは書き換えません。

起動・状態確認・接続切り替えによる自動的な中央移動は行いません。
目標角度を最後まで送信し、読出し値が目標から両軸とも3度以内に入ったら到達と判定します。
K151実機の静止時に約2.5度の誤差を確認しており、表示する実測角度が必ず0.0度になるわけではありません。
操作が900ms届かなければ本体が移動を停止します。LLMの応答待ちや録音とは別タスクで停止判定を行います。
サーボの応答が失われた場合は操作を無効にしてサーボ電源を切ります。
サーボの位置読取は両軸が正常な場合だけ採用し、不完全なUART応答を1回だけ再読取します。再読取も失敗した場合は電源を切り、勝手に再開しません。
停止は現在位置への短い位置指令です。機械的な即時停止を保証するものではありません。

## 開発者向けの入口

| ファイル・場所 | 内容 |
| --- | --- |
| `stackchan/voice/StackchanVoice/StackchanVoice.ino` | 初期化・本体操作ループ |
| `scv_audio.h` | 本体の音声認識と、音声・テキスト共通の`processText` |
| `scv_mic.h` / `scv_mic_policy.h` | マイク設定の共有・NVS保存、値の検証、PCM増幅、検出閾値 |
| `scv_screen.h` / `scv_screen_policy.h` | 吹き出しの設定とNVS保存。Avatar描画タスクへ読み取り専用スナップショットを渡す |
| `scv_render_policy.h` | メニュー表示前に顔のフレーム完了を待ち、描画を休止・再開する |
| `scv_features.h` / `plugins.json` | 選択できる機能と依存関係 |
| `scv_behavior.h` / `scv_behavior_policy.h` | スリープ、保存モード、音声・自律の実行設定 |
| `scv_device_info.h` / `scv_usage_policy.h` | 電池・SDの実測値、日別記録と期間集計 |
| `scv_memory_policy.h` / `scv_memory.h` / `scv_memory_io.h` | 整理規則、NVSと会話への接続、SDログを分離 |
| `scv_chat_request.h` / `scv_json.h` | 会話データの組み立てとPSRAM割当。一時データを通信前に解放 |
| `scv_plugin.h` | 本体からPCへ渡す明示的な構成更新要求 |
| `scv_chat.h` / `scv_cache.h` | 会話履歴、トークン使用量、文脈付き回答キャッシュ |
| `scv_remote.h` | 認証、会話キュー、HTTP/BLE、サーボタスク |
| `scv_remote_policy.h` | 角度・速度の範囲、停止タイマー、移動ステップ |
| `scv_video.h` | 顔のフレーム取得、カメラ、JPEG配信 |
| `stackchan/voice/patch-avatar.py` | 固定したAvatarライブラリへフレーム取得・描画休止のフックを適用 |
| `pc/stackchan-control/` | 管理画面、PC中継、テスト |

本体のコマンドAPIは80番の`POST /api/remote`です。BLEでも同じJSON形式を使います。
`status`、`move`、`home`、`stop`、`heartbeat`、`chat`、`chat_status`、`chat_reset`、
`mic_settings`、`mic_config`、`screen_settings`、`screen_config`、`hardware`、`usage`、`history`、
`behavior_settings`、`behavior_config`、`sleep`、`wake`、`autonomy_resume`、`autonomy_pause`、
`memory`、`memory_delete`、`memory_organize`、`device_update`、`device_update_ack`を受け付けます。
`status`の`plugins_mask`・`microphone_running`・`hands_free`で導入構成と音声の状態を確認できます。
`menu_open`は本体の設定メニューが開いている状態です。メニューの描画前に顔のフレーム完了を待ち、LCDや設定のロックを保持したタスクを強制停止しません。
要求には`token`と`id`が必要で、応答は`id`を返します。`chat`はキューに入れ、`chat_status`で結果を取得します。
状態・会話・画像の取得では首の停止タイマーを更新しません。
BLEは同時に1台のPCだけ接続できます。接続ごとに応答を分離し、再接続直後や認証前に前の会話を読み出せないようにしています。
JSONのエスケープ後も応答が512バイトを超えないように、長い返答をUTF-8の文字境界で短くします。

顔とカメラは8081番の`GET /face.jpg`、`GET /camera.jpg`です。
`X-Stackchan-Key`ヘッダで認証し、PCが画像を中継します。画像用HTTPサーバーは操作用と分離しています。
顔は本体へ転送した描画フレームを取得します。本体メニュー中は顔の描画が止まるため画像取得も一時停止します。
カメラは320×240です。GC0308のRGB撮影はバッファー1枚で行い、画像を読む合間の連続DMAを抑えます。
これは[Espressifのカメラドライバーの指針](https://github.com/espressif/esp32-camera#important-to-remember)に合わせた設定です。管理画面は画像取得完了後500ms待って再取得します。録画・ファイル保存は行いません。
カメラは起動時、タッチ操作等のループが始まる前に共有I2Cバスで初期化します。
BLE・カメラとcloud会話を併用するため、TLSのメモリー確保にはK151のPSRAMを使用します。
BLEには[NimBLE-Arduino 2.6.0](https://github.com/h2zero/NimBLE-Arduino/releases/tag/2.6.0)を固定して使用し、内蔵RAMの消費を抑えます。
K151のビルドではBLEホストのバッファーもPSRAMに配置し、接続枠を実際の同時接続数である1台に設定します。`scv_build_config.h`をC/C++の両方で先に読み込み、ボード既定の内部RAM設定を明示的に上書きします。
参考: [NimBLEのビルド設定](https://github.com/h2zero/NimBLE-Arduino/blob/2.6.0/docs/Command_line_config.md)。
固定しているArduino Core 3.3.8の[DNS/SNTPの不具合](https://github.com/espressif/arduino-esp32/issues/13055)を避けるため、
時刻サーバー名を起動時に解決してから、IPアドレスをSNTPへ渡します。
HTTPの応答待ちはcloudで30秒、localで60秒です。使用するHTTPClientの待ち時間は16ビット値のため、範囲を超える値を渡しません。

```bash
task stackchan:control:test
task check
task docs:build
```

## 制約と復旧

管理画面の会話入力は80文字・UTF-8で280バイトまでです。管理画面へ返す回答は約300バイトで区切り、長い場合は末尾に`…`を付けます。
同時に処理できる遠隔会話は1件です。複数の画面から同時に送信した場合、処理中の本体は次の要求を拒否します。

本体のcloud接続はArduino環境に含まれるCA証明書バンドルでサーバー証明書を検証します。検証の省略には切り替えません。
証明書の検証には正しい時刻が必要です。起動後のNTP時刻同期ができない場合は、Wi-Fiと時刻サーバーへの到達を確認してください。
LAN/BLE区間と、Tailscaleで保護されるPCまでの区間は別です。本体のAPIをインターネットへ直接公開する構成にはしていません。

元へ戻す際は[復旧手順](recovery.md)に従い、対象機器の検証済み全Flashバックアップを使用してください。
バックアップ・生成した秘密ヘッダ・通信キーは`.local/`にあり、公開文書やGitへ含めません。

参考: [M5Stack公式のStackChanカメラ例](https://docs.m5stack.com/en/arduino/stackchan/camera)。

## 待機と記憶の実装

案内は10秒、通常の返事は30秒で消し、標準の表情へ戻します。文字列の交換はフレーム間のロック内で行い、描画中の文字列を解放しません。
スリープは表示の減光とSleepy表情で実現し、通信タスクを維持します。`behavior_settings`は設定に加え、睡眠状態とバックライト値を返します。
読取・映像取得・期間集計は利用者の操作タイマーを更新しません。

記憶は最大8件。`scv_memory_policy.h`はArduinoや通信に依存せず、重複、話題ごとの更新、60日の期限、上限時の置き換え、明示的な記憶の保護を扱います。
`scv_memory.h`がJSONの候補をユーザー発言と照合し、NVSへの保存・次のプロンプトへの参照を行います。
明示的な「覚えて」はローカルで処理します。自動学習は通常の会話応答をJSONで受け取り、抜粋が今回の発言に含まれる場合だけ採用します。
整理に追加のAPI呼び出しを行いません。保存しないモードは新しい記憶・SDログ・SD回答キャッシュの書込を止めます。

本体NVSの`memory_v2`を記憶の正本とし、旧FACTデータは初回だけ移行します。以後、SDログから削除した記憶を復活させません。
SD会話ログは一定件数ごとに末尾80行へ整理します。NVS履歴とSDログは意味記憶の削除とは別です。
PCの入力検証は`protocol.py`へ分離し、HTTP/BLEの接続管理から独立してテストします。

JSON応答は[DeepSeek JSON Output](https://api-docs.deepseek.com/guides/json_mode/)と[OllamaのOpenAI互換API](https://docs.ollama.com/api/openai-compatibility)を使用します。
空や不正なJSONは記憶に採用せず、会話のエラーとして表示します。

会話のJSONプールと送信データはPSRAMへ配置し、Wi-Fi/BLEに必要な内部RAMを空けます。
`scv_chat_request.h`で送信データを完成させてから、一時的な指示文・記憶文字列・JSONを解放してHTTPS通信に移ります。
RAMの会話文脈は4往復、1件の質問280バイト・回答600バイト以内です。NVSへ保存する回答は400バイト以内に制限します。
`scv_json.h`がJSONの割当を集約し、`scv_memory_policy.h`は通信・保存・Arduinoから独立しています。
