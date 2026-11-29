#pragma once
#include <memory>

namespace {

using ImageBuffer = std::unique_ptr<uint8_t, decltype(&free)>;

// GC0308 はタッチ・マイクと内部 I2C を共有する。1枚ごとに返す。
bool captureJpeg(ImageBuffer& photo, size_t& length) {
  say("カメラで撮影中…");
  uint8_t* jpeg = nullptr;
  length = 0;
  if (CoreS3.Camera.begin()) {
    if (CoreS3.Camera.get()) {
      if (!frame2jpg(CoreS3.Camera.fb, 75, &jpeg, &length)) length = 0;
      CoreS3.Camera.free();
    }
    esp_camera_deinit();
  }
  M5.In_I2C.begin();
  photo.reset(jpeg);
  if (photo && length) return true;
  say("撮影できなかったよ。カメラを確認してね");
  return false;
}

bool takePhoto(String& dataUrl) {
  ImageBuffer photo(nullptr, &free);
  size_t length;
  if (!captureJpeg(photo, length)) return false;
  String encoded = base64::encode(photo.get(), length);
  if (!encoded.length() || encoded == "-FAIL-") return false;
  dataUrl = "data:image/jpeg;base64," + encoded;
  return dataUrl.length() > encoded.length();
}

}  // namespace
