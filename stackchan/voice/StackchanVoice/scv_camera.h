#pragma once

namespace {

// GC0308 はタッチ・マイクと内部I2Cを共有する。撮影中だけカメラに貸す。
bool takePhoto(String& dataUrl) {
  say("カメラで 1まい さつえい中…");
  uint8_t* jpeg = nullptr;
  size_t length = 0;
  bool started = CoreS3.Camera.begin();
  if (started) {
    if (CoreS3.Camera.get()) {
      if (!frame2jpg(CoreS3.Camera.fb, 75, &jpeg, &length)) length = 0;
      CoreS3.Camera.free();
    }
    esp_camera_deinit();
  }
  M5.In_I2C.begin();
  if (jpeg && length) {
    String encoded = base64::encode(jpeg, length);
    if (!encoded.isEmpty() && encoded != "-FAIL-") dataUrl = "data:image/jpeg;base64," + encoded;
  }
  free(jpeg);
  if (dataUrl.isEmpty()) say("撮影できなかったよ。カメラを確認してね");
  return !dataUrl.isEmpty();
}

}  // namespace
