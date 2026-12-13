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
