# Recovery

[日本語](ja/recovery.md)

## USB problems first

Do not mistake a USB enumeration failure for broken firmware. If you see `error -71` or repeated reconnects:

1. Reseat or replace the USB-C data cable.
2. Connect directly to the PC, without a hub or extension.
3. Try another USB port on the PC.
4. Run `task device:detect` until the same device shows up steadily.

## Download mode

Hold the Reset button on the bottom until the green LED lights (about 3 s), then release ([M5Stack StackChan docs](https://docs.m5stack.com/en/StackChan/)). This resets the device; keep the head clear.

## Restore a full-flash backup

Connect the same device the backup came from.

```sh
task device:detect
task device:grant
./scripts/restore-flash.sh --allow-flash .local/backups/stackchan/<UTC time>/flash-16777216.bin
```

The script checks that the USB serial, VID:PID and port match `.env`, that the file is under `.local/backups/`, that its SHA-256 matches, and that its size equals the flash size. Do not unplug during the write.

## No backup

If the flash has not been overwritten yet, make a backup first. Otherwise restore the official firmware with M5Burner:

1. Get M5Burner from the [M5Stack StackChan docs](https://docs.m5stack.com/en/StackChan/).
2. Connect the base's USB-C with a data cable and enter download mode.
3. Search `StackChan` with `Only Official` on, `Download` the image, check the port, then `Burn`.
4. Press Reset and check the screen, servos, audio and Wi-Fi.

## Secure Boot or Flash Encryption

If either is on, a raw image is not a usable backup and the scripts abort. Do not change eFuses.
