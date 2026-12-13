# StackChan screen link

[日本語](README.ja.md)

Shows a PC screen or window on StackChan. The PC turns the shared screen into 320×240 JPEG frames and sends them to the `AVATAR` app of the official [m5stack/StackChan](https://github.com/m5stack/StackChan) 1.4.3 firmware over its WebSocket JPEG path. AKFW and the community firmware do not have this path. PC-side setup: [PC screen link](https://hjosugi.github.io/m5stack/screen-link/).

```sh
cp stackchan/screen-link/.env.example stackchan/screen-link/.env   # PC relay LAN IP and token
task stackchan:screen-link:build   # output: .local/build/stackchan-screen-link-ja/
task stackchan:screen-link:ci      # check with public placeholder values
```

Neither command writes to the device. `.env`, the generated `sdkconfig` and the firmware stay out of Git.

1. Connect the PC and StackChan to the same 2.4 GHz LAN.
2. Start the PC relay and share a screen in the browser.
3. Open the `AVATAR` app on StackChan. Frames appear full screen.

The relay wraps each JPEG as `type + big-endian length + payload` and also sends video-mode and heartbeat messages. Audio, microphone and camera are not sent.
