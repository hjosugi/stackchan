#pragma once
#include <esp_camera.h>
#include <img_converters.h>

namespace {
std::mutex videoMutex;
uint8_t* videoFace = nullptr;
// Encoding: the HTTP task owns videoFace and the drawing task leaves it alone.
enum class FrameState { Idle, Requested, Capturing, Ready, Encoding };
FrameState videoFrameState = FrameState::Idle;
int videoRows = 0;
bool videoCameraReady = false;

bool videoCameraBegin() {
  camera_config_t config = {};
  config.pin_pwdn = -1; config.pin_reset = -1; config.pin_xclk = -1;
  // Share M5Unified's existing bus. Do not release the touch/power I2C bus.
  config.pin_sccb_sda = -1; config.pin_sccb_scl = -1;
  config.sccb_i2c_port = M5.In_I2C.getPort();
  config.pin_d0 = 39; config.pin_d1 = 40; config.pin_d2 = 41; config.pin_d3 = 42;
  config.pin_d4 = 15; config.pin_d5 = 16; config.pin_d6 = 48; config.pin_d7 = 47;
  config.pin_vsync = 46; config.pin_href = 38; config.pin_pclk = 45;
  config.xclk_freq_hz = 20000000;
  config.ledc_timer = LEDC_TIMER_0; config.ledc_channel = LEDC_CHANNEL_0;
  config.pixel_format = PIXFORMAT_RGB565; config.frame_size = FRAMESIZE_QVGA;
  // GC0308 supplies RGB, not JPEG. A single buffer stops capture between reads;
  // continuous RGB DMA competes with Wi-Fi and caused lost frames/timeouts.
  config.fb_count = 1; config.fb_location = CAMERA_FB_IN_PSRAM;
  config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
  esp_err_t error = esp_camera_init(&config);
  Serial.printf("SCV_CAMERA init=%d\n", int(error));
  return error == ESP_OK;
}

// The video server and the face lookup share the single camera buffer.
std::mutex cameraMutex;
// JPEG of the camera view; the caller frees *jpeg. fresh drops the buffered
// frame, which GC0308 may have captured long before the request.
bool captureCameraJpeg(uint8_t** jpeg, size_t* length, bool fresh, int quality = 70) {
  *jpeg = nullptr;
  *length = 0;
  if (!videoCameraReady) return false;
  std::lock_guard<std::mutex> guard(cameraMutex);
  // 1枚だけの枠は、前に読んだ直後に撮った絵のまま残る。しばらく読んでいなければ撮り直す
  // （映像を見ていないときの「今映っている顔を登録する」で、数分前の絵を使わない）。
  static uint32_t readAt = 0;
  if (millis() - readAt > 1000) fresh = true;
  camera_fb_t* frame = esp_camera_fb_get();
  if (frame && fresh) {
    esp_camera_fb_return(frame);
    frame = esp_camera_fb_get();
  }
  if (!frame) return false;
  const bool encoded = frame2jpg(frame, quality, jpeg, length);
  esp_camera_fb_return(frame);
  readAt = millis();
  if (encoded && *length) return true;
  free(*jpeg);
  *jpeg = nullptr;
  *length = 0;
  return false;
}

esp_err_t videoRequest(httpd_req_t* request) {
  char token[65] = {};
  if (httpd_req_get_hdr_value_len(request, "X-Stackchan-Key") != 64 ||
      httpd_req_get_hdr_value_str(request, "X-Stackchan-Key", token, sizeof(token)) != ESP_OK ||
      !remoteTokenMatches(token)) {
    httpd_resp_send_err(request, HTTPD_401_UNAUTHORIZED, "unauthorized");
    return ESP_OK;
  }
  uint8_t* jpeg = nullptr;
  size_t length = 0;
  if (strcmp(request->uri, "/camera.jpg") == 0) {
    if (!scv_features::has(scv_features::Camera)) {
      httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, "camera_not_installed");
      return ESP_OK;
    }
    captureCameraJpeg(&jpeg, &length, false);
  } else {
    {
      std::lock_guard<std::mutex> guard(videoMutex);
      if (!videoFace) videoFace = static_cast<uint8_t*>(ps_malloc(320 * 240 * 3));
      if (videoFace) videoFrameState = FrameState::Requested;
    }
    for (int retry = 0; retry < 30; ++retry) {
      delay(10);
      std::lock_guard<std::mutex> guard(videoMutex);
      if (videoFrameState == FrameState::Ready) break;
    }
    bool ready;
    {
      std::lock_guard<std::mutex> guard(videoMutex);
      ready = videoFrameState == FrameState::Ready;
      videoFrameState = ready ? FrameState::Encoding : FrameState::Idle;
    }
    if (ready) {
      // Encode without the mutex: the drawing task takes it for every strip, so
      // holding it here froze the face (and say()) for the whole JPEG encode.
      // readRectRGB は R,G,B の順、fmt2jpg の RGB888 は B,G,R の順で読む。並べ替えてから渡す。
      for (size_t i = 0; i < size_t(320) * 240 * 3; i += 3) std::swap(videoFace[i], videoFace[i + 2]);
      fmt2jpg(videoFace, 320 * 240 * 3, 320, 240, PIXFORMAT_RGB888, 80, &jpeg, &length);
      std::lock_guard<std::mutex> guard(videoMutex);
      videoFrameState = FrameState::Idle;
    }
  }
  if (!jpeg || !length) {
    free(jpeg);
    httpd_resp_set_status(request, "503 Service Unavailable");
    httpd_resp_sendstr(request, "frame unavailable");
    return ESP_OK;
  }
  httpd_resp_set_type(request, "image/jpeg");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  esp_err_t result = httpd_resp_send(request, reinterpret_cast<const char*>(jpeg), length);
  free(jpeg);
  return result;
}

void videoBegin() {
  if (strlen(SCV_REMOTE_TOKEN) != 64) return;
  PreferPsram psram;  // 常駐サーバーの通常の確保を外部 RAM に寄せる（remoteBegin と同じ）
  // Image encoding/transfer must never hold the command HTTP server or motor lock.
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = 8081; config.ctrl_port = 32769;
  config.stack_size = 8192; config.lru_purge_enable = true;
  config.recv_wait_timeout = 1; config.send_wait_timeout = 1;
  httpd_handle_t server = nullptr;
  if (httpd_start(&server, &config) != ESP_OK) return;
  for (const char* uri : {"/face.jpg", "/camera.jpg"}) {
    httpd_uri_t route = {};
    route.uri = uri; route.method = HTTP_GET; route.handler = videoRequest;
    httpd_register_uri_handler(server, &route);
  }
}
}  // namespace

// Called on the Avatar drawing task after each transformed strip reaches the LCD.
// Copy a complete frame only on demand; never read the LCD concurrently with drawing.
extern "C" void scv_avatar_strip(M5Canvas* strip, int left, int top, bool first) {
  std::lock_guard<std::mutex> guard(videoMutex);
  if (first && videoFrameState == FrameState::Requested) {
    memset(videoFace, 0, 320 * 240 * 3);
    videoRows = 0;
    videoFrameState = FrameState::Capturing;
  }
  if (videoFrameState != FrameState::Capturing) return;
  int x = max(0, left), y = max(0, top);
  int width = min<int>(320 - x, strip->width() - max(0, -left));
  int height = min<int>(240 - y, strip->height() - max(0, -top));
  for (int row = 0; row < height && width > 0; ++row)
    strip->readRectRGB(x - left, y - top + row, width, 1, videoFace + ((y + row) * 320 + x) * 3);
  videoRows += strip->height();
  if (videoRows >= 240) videoFrameState = FrameState::Ready;
}
