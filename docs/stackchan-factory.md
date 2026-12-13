# Official firmware build

[日本語](ja/stackchan-factory.md)

Builds the public [m5stack/StackChan](https://github.com/m5stack/StackChan) source at pinned commits with ESP-IDF v5.5.4, with the UI language set to Japanese. It never writes to the device.

```sh
task stackchan:factory:setup       # StackChan, StackChan-BSP, ESP-IDF v5.5.4 and toolchain into .local/
task stackchan:factory:build       # output: .local/build/stackchan-factory-ja/
```

- URLs and commits are checked against [`config/upstream.lock`](../config/upstream.lock). Setup stops if a checkout has local changes.
- The build fetches the upstream dependencies, checks each commit and the bundled `xiaozhi-esp32` patch, runs the host motion tests, builds for ESP32-S3, and checks that the generated `sdkconfig` has Japanese on and English off.
- The only public overlay is [`config/stackchan/sdkconfig.defaults.local`](../config/stackchan/sdkconfig.defaults.local). Put local server URLs in the upstream checkout's ignored `firmware/sdkconfig.defaults.local`, never in this repository.
- The public source may lag the shipped factory image, so there is no automatic flash target. Restore the factory image with M5Burner ([Recovery](recovery.md)).
