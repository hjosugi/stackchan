# ハードウェア

[English](../hardware-inventory.md)

対象は M5Stack StackChan K151 です。製品の情報は[公式 StackChan リポジトリ](https://github.com/m5stack/StackChan)によります。

| 部品 | 内容 |
| --- | --- |
| 制御 | CoreS3: ESP32-S3、Flash 16 MB、PSRAM 8 MB |
| USB | Espressif USB JTAG/serial、VID:PID `303a:1001`、Linux では `cdc_acm`（`/dev/ttyACM*`） |
| サーボ | SCS0009 を2つ、UART（1 Mbps）。ID 1 が左右、ID 2 が上下。電源は PY32 IO エキスパンダー経由 |
| 頭のタッチ | Si12T、内部 I2C `0x68`、前・中・後ろの3か所 |
| 加速度 | CoreS3 の BMI270 |
| 近接・照度 | CoreS3 の LTR-553ALS、内部 I2C `0x23` |
| 電池の計測 | INA226、内部 I2C `0x41` |
| そのほか | カメラ、マイク、RGB LED 12個（PY32）、microSD（FAT32） |

`303a:1001` は多くの ESP32-S3 機器に共通なので、スクリプトは `.env` の USB シリアルで実機を固定します。シリアルは SHA-256 の先頭か `[redacted]` でだけ表示します。

## AKFW で使う配線

[K151 の端子表](https://docs.m5stack.com/en/StackChan/)、[CoreS3](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/490/Sch_M5_CoreS3_v1.0.pdf)、[電源](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1205/SCH_Power.pdf)、[変換基板](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1205/SCH_Adapter.pdf)、[頭部](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1205/SCH_Touch.pdf)、[リング](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1205/SCH_Ring.pdf)の回路図と照合しています。GPIO 番号と I/O エキスパンダーの端子番号は別です。

| 系統 | 接続 | AKFW の動作 |
| --- | --- | --- |
| 内部 I²C | SDA G12、SCL G11。タッチパネル FT6336 `0x38`、BMI270 `0x69` | 頭部・加速度は約20 ms、照度・近接は約100 ms ごとに読む |
| 電源 | AXP2101 `0x34`、AW9523 `0x58` | AW9523 P1.7 が昇圧、P1.1 が LCD リセット、P1.0 がカメラリセット。電池放電中で昇圧がオフのときだけ段階的に起動 |
| LCD と microSD | SPI2 の SCLK G36、MOSI G37、LCD CS G3、SD CS G4 | G35 は描画中だけ D/C 出力にし、SD の MISO に戻す。AW9523 P0.4 で挿入を検出。マウント失敗時に初期化しない |
| 音声 | 内蔵 ES7210 `0x40`、AW88298 `0x36`。MCLK G0、WS G33、BCLK G34、入力 G14、出力 G13 | マイクとスピーカーで I²S を切り替える。外付け入力は下表参照 |
| 台座 | PY32 `0x6F`、UART1 TX G6、RX G7 | PY32 のピン番号を0から数えたとき、0 はサーボ電源、13 は左右6灯ずつの RGB 用。アドレス変更品 `0x71` は自動で操作しない |

### センサーの通信が途切れたとき

頭部・加速度・照度の読み取りに失敗すると、そのセンサーの未処理の動作を取り消します。次の読み取り周期で設定を確認し、設定や読み取りに再び失敗した場合は約5秒ごとに再初期化を試みます。ほかのセンサーは動作を続けます。復帰後1秒間は反応を抑え、頭に触れたままの場合は手が離れるのを待ちます。

USB の定期ログの `AKFW i2c addr=… err=…` は、前回の出力以降に起きた I²C 通信エラーを示します。アドレスごとに最後の ESP-IDF エラー番号だけを出力します。失敗回数と現在の接続状態は管理画面か MCP で確認できます。

### 外部ユニット

電源を切ってから型番と配線を確認して接続します。コネクターの黒が GND、赤が 5 V です。

| ポート | 黄／白 | 選択時の動作 |
| --- | --- | --- |
| PORT.A | G2／G1 | 外部 I²C を走査しない |
| PORT.B | G9／G8 | [Unit Mini PDM U089](https://docs.m5stack.com/en/unit/Unit_Mini_PDM) を設定したときだけ DAT／CLK として使用。別のユニットに交換する前に内蔵マイクに戻す |
| PORT.C | G17／G18 | 外部 UART へ送信しない |

PDM は機種を取得できません。入力の異常時には録音を破棄して同じ入力を再試行します。赤外線（G5/G10）と NFC（`0x50`）は AKFW の操作対象外です。

### 首の可動範囲と停止

[公式ファーム 5832c48](https://github.com/m5stack/StackChan/blob/5832c4816a51861735958ec8332057be32db6083/firmware/main/hal/hal_servo.cpp#L334-L353) は左右 ±128°、上下 3〜87° に制限しています。[BSP de2d3e6](https://github.com/m5stack/StackChan-BSP/blob/de2d3e6a5171940d7790c22fcb6e754473d2698a/src/M5StackChan.cpp#L290-L309) の上下は 0〜90° です。AKFW は互換性のため左右 ±60°、上下 0〜75° を受け付け、下限は3°に補正します。起動時に `servo/zero_pos_1` と `zero_pos_2` を読み、現在位置を確認します。校正値やサーボの EEPROM を書き換えません。

- 手動操作で通信が900 ms を超えて途絶えた場合は停止します。連続動作の上限は27秒です。
- 起動時は脱力した位置を測定します。首の重みで目標範囲外にある場合も、勝手に正面に戻しません。手動操作時は実測位置を先に設定してからトルクを有効にし、目標に少しずつ近づけます。
- 上下動の最中と姿勢の保持中は位置・電流・負荷を同時に読みます。指示方向に進まない状態で負荷の上昇などを2回検知したときや、位置を再取得できなかったときは両軸の電源を切ります。障害物や配線を点検してから再起動してください。
