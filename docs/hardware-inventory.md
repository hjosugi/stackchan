# Hardware

[日本語](ja/hardware-inventory.md)

The target is the M5Stack StackChan K151. Product facts come from the [official StackChan repository](https://github.com/m5stack/StackChan).

| Part | Detail |
| --- | --- |
| Controller | CoreS3: ESP32-S3, 16 MB flash, 8 MB PSRAM |
| USB | Espressif USB JTAG/serial, VID:PID `303a:1001`, Linux `cdc_acm` (`/dev/ttyACM*`) |
| Servos | Two SCS0009 on UART (1 Mbps): ID 1 yaw, ID 2 pitch. Power through the PY32 IO expander |
| Head touch | Si12T, internal I2C `0x68`, three zones (front, middle, back) |
| Accelerometer | BMI270 in the CoreS3 |
| Proximity and light | LTR-553ALS in the CoreS3, internal I2C `0x23` |
| Battery monitor | INA226, internal I2C `0x41` |
| Other | Camera, microphone, 12 RGB LEDs (PY32), microSD (FAT32) |

`303a:1001` is shared by many ESP32-S3 boards, so the scripts pin the device by its USB serial in `.env`. Scripts print the serial only as a short SHA-256 or `[redacted]`.
