# Safe device workflow

[日本語](ja/safe-workflow.md)

Every step that resets or writes the device needs an explicit flag. Nothing here runs during `task check`.

## Physical safety

The firmware powers the servos, so the head can move after a reset or a write.

- Put StackChan on a flat, stable surface.
- Keep the head, base and USB cable clear. Keep fingers and face away.
- Do not turn the servo joints by hand.
- Keep USB and power connected until a write finishes.

## Pin the target device

```sh
task device:detect                 # reads USB attributes only; does not open the port
task device:init                   # saves this device's USB serial to .env (mode 0600)
task device:select MODEL=stackchan # fixes product, FQBN, SoC and flash size together
task device:grant                  # temporary ACL on this port; lost when unplugged
```

`task device:grant:persist:run` installs a udev rule instead (asks for pkexec).

## Back up the full flash

```sh
task device:backup:run             # resets the device
task device:backup:usbjtag:run     # use when split reads over USB-Serial-JTAG fail
```

The script checks that the USB serial, VID:PID and port match `.env`, aborts if Secure Boot or Flash Encryption is on, reads all 16 MB, and verifies size and SHA-256. Only then does it write the marker that allows flashing. Backups go to `.local/backups/`. They contain NVS, which may hold Wi-Fi credentials: never share them. An incomplete read is deleted and leaves no marker.

## Write AKFW

```sh
task stackchan:build
task stackchan:flash:run
task stackchan:status
```

`stackchan:flash:run` writes only when the pinned device, the verified backup marker, `--allow-flash` and `--replace-factory-firmware` all match. It re-checks the device right before upload and writes the wake-word model to the `model` partition. Without a backup, `task stackchan:flash:i` asks for confirmation and assumes recovery through M5Burner ([Recovery](recovery.md)). After a write, keep hands off and watch the first boot.

## Serial monitor

Opening the port can reset the ESP32-S3 through DTR/RTS.

```sh
./scripts/monitor.sh --allow-reset
```
