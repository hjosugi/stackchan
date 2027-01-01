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

## AKFW wiring

Check the [K151 pin map](https://docs.m5stack.com/en/StackChan/) and the schematics for the [CoreS3](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/490/Sch_M5_CoreS3_v1.0.pdf), [power board](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1205/SCH_Power.pdf), [adapter](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1205/SCH_Adapter.pdf), [head](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1205/SCH_Touch.pdf) and [ring](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1205/SCH_Ring.pdf). GPIO numbers refer to the ESP32-S3 unless a specific expander is named.

| Function | Connections | Operation |
| --- | --- | --- |
| Internal I²C | SDA G12, SCL G11. FT6336 touchscreen `0x38`, BMI270 `0x69` | Read the head and accelerometer about every 20 ms and proximity and light every 100 ms |
| Power | AXP2101 `0x34`, AW9523 `0x58` | P1.7 enables boost, P1.1 resets the LCD, P1.0 resets the camera. Ramp boost only if off and the battery is discharging |
| LCD and microSD | SPI2 SCLK G36, MOSI G37, LCD CS G3, SD CS G4 | G35 drives LCD D/C during display transactions and returns to SD MISO afterwards. AW9523 P0.4 detects insertion. Failed mounts never trigger formatting |
| Audio | ES7210 `0x40`, AW88298 `0x36`. MCLK G0, WS G33, BCLK G34, input G14, output G13 | Switch I²S between recording and playback. See below for external input |
| Base | PY32 `0x6F`, UART1 TX G6, RX G7 | Zero-based PY32 pin 0 enables servo power, 13 drives two groups of six RGB LEDs. AKFW leaves the alternate address `0x71` alone |

### Sensor recovery

A failed read drops pending gestures from that sensor. AKFW checks the sensor configuration on the next normal poll. If the check or the next read fails, AKFW retries initialization about every 5 seconds. Other sensors keep running. Allow one second for the readings to stabilize after reconnection. Release a finger held against the head before making a new gesture.

When an I²C transfer fails, the periodic USB log reports `AKFW i2c addr=… err=…` once for each affected sensor. Each line contains the most recent ESP-IDF error code for that address since the preceding report. Use the control app or MCP to check cumulative failures and current availability.

### External units

Turn off power and check the model and pinout before connecting a unit. Black is ground and red is 5 V.

| Port | Yellow / white | Behavior |
| --- | --- | --- |
| PORT.A | G2 / G1 | No external I²C scans |
| PORT.B | G9 / G8 | DAT / CLK only when [Unit Mini PDM U089](https://docs.m5stack.com/en/unit/Unit_Mini_PDM) is selected. Switch to the internal microphone before using this port for another purpose |
| PORT.C | G17 / G18 | No external UART output |

PDM has no device identification. On a detected input fault AKFW discards the recording and retries the selected input. AKFW does not operate the IR pins (G5/G10) or NFC (`0x50`).

### Neck limits and stops

[Factory firmware 5832c48](https://github.com/m5stack/StackChan/blob/5832c4816a51861735958ec8332057be32db6083/firmware/main/hal/hal_servo.cpp#L334-L353) limits yaw to ±128° and pitch to 3–87°. [BSP de2d3e6](https://github.com/m5stack/StackChan-BSP/blob/de2d3e6a5171940d7790c22fcb6e754473d2698a/src/M5StackChan.cpp#L290-L309) allows 0–90° pitch. AKFW keeps its existing API of ±60° yaw and 0–75° pitch and applies a 3° minimum pitch. It reads `servo/zero_pos_1` and `zero_pos_2` and checks actual positions at startup. It leaves calibration and servo EEPROM unchanged.

- Manual motion stops after more than 900 ms without a heartbeat. Continuous movement has a 27 second cutoff.
- On startup, AKFW reads the resting position with torque off. If the neck is outside the target range the device still waits for a command. It preloads the measured position before applying torque and advances gradually toward the requested angle.
- During movement and while holding a pose, AKFW samples pitch position, load and current together. Two high or rising load/current readings without progress in the commanded direction, or repeated loss of position feedback, cut power to both axes. Check for obstructions and inspect wiring before restarting.
