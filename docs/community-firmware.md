# Community firmware

[日本語](ja/community-firmware.md)

[stack-chan/stack-chan](https://github.com/stack-chan/stack-chan) v1.0.0 is a separate firmware for the K151. It replaces AKFW and does not work with the admin page. The release ZIP's SHA-256 is pinned in [`versions.env`](../versions.env).

## Install with the web installer

1. Open the [Web Firmware Installer](https://stack-chan.github.io/stack-chan/web/flash/) in a browser with Web Serial.
2. Enter download mode (hold Reset until the green LED lights).
3. Choose `M5StackChan CoreS3` (not the generic `M5Stack CoreS3`), then `INSTALL STACK-CHAN`.
4. Press Reset when done.

## Install from the command line

```sh
task device:detect
task device:init
task device:select MODEL=stackchan
task device:grant
./scripts/install-community-stackchan.sh --allow-flash --replace-factory-firmware
```

Without a verified full-flash backup, add `--official-recovery-ready` only after preparing M5Burner. The script checks the pinned device, the ZIP's SHA-256, the image type, the security state and the three K151 write addresses, and verifies each write.

## Wi-Fi and MODs

With no Wi-Fi set, the device starts BLE setup. Hold the screen while pressing Reset, then use [Preferences](https://stack-chan.github.io/stack-chan/web/preference/) to send the SSID and password. Enter credentials in the browser only, never in `.env`, docs or Git. MODs, the block editor, the face editor and the simulator are linked from the [MOD Gallery](https://stack-chan.github.io/stack-chan/web/mod-gallery/).
