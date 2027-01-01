//! CoreS3 GC0308 and the visible LCD. Both JPEG routes require the paired
//! controller key, including when the camera plugin itself is disabled.
use super::{
    rt::{Once, Shared},
    sys::*,
};
use crate::{render::Frame, Result};
use alloc::vec::Vec;
use core::{mem::zeroed, ptr, slice};

static DISPLAY: Once<Shared<Frame>> = Once::empty();
static CAMERA: Once<Shared<bool>> = Once::empty();
pub fn init(camera: bool) {
    DISPLAY.set(Shared::new(Frame::blank()));
    CAMERA.set(Shared::new(camera && start()));
}
fn start() -> bool {
    let mut c: camera_config_t = unsafe { zeroed() };
    // M5Stack/StackChan firmware/main/hal/board/config.h. The crystal
    // supplies XCLK. Camera control shares the existing internal I2C bus.
    c.pin_pwdn = -1;
    c.pin_reset = -1;
    c.pin_xclk = -1;
    c.__bindgen_anon_1.pin_sccb_sda = -1;
    c.__bindgen_anon_2.pin_sccb_scl = -1;
    c.sccb_i2c_port = 0;
    c.pin_d0 = 39;
    c.pin_d1 = 40;
    c.pin_d2 = 41;
    c.pin_d3 = 42;
    c.pin_d4 = 15;
    c.pin_d5 = 16;
    c.pin_d6 = 48;
    c.pin_d7 = 47;
    c.pin_vsync = 46;
    c.pin_href = 38;
    c.pin_pclk = 45;
    c.xclk_freq_hz = 20_000_000;
    c.pixel_format = PIXFORMAT_RGB565;
    c.frame_size = FRAMESIZE_QVGA;
    c.fb_count = 1;
    c.fb_location = CAMERA_FB_IN_PSRAM;
    c.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
    unsafe { esp_camera_init(&c) == 0 }
}
pub fn ready() -> bool {
    CAMERA.get().with(|v| *v)
}
pub fn present(frame: &mut Frame) {
    DISPLAY.get().try_with(0, |dst| core::mem::swap(dst, frame));
}
fn jpeg(encode: impl FnOnce(*mut *mut u8, *mut usize) -> bool) -> Result<Vec<u8>> {
    let mut ptr = ptr::null_mut();
    let mut n = 0;
    let ok = encode(&mut ptr, &mut n);
    // Both encoders return malloc-owned buffers. Free even on a partial encode.
    unsafe {
        let result = if ok && !ptr.is_null() && (4..=200_000).contains(&n) {
            let data = slice::from_raw_parts(ptr, n);
            if data.starts_with(&[0xff, 0xd8]) && data.ends_with(&[0xff, 0xd9]) {
                Ok(data.to_vec())
            } else {
                Err("bad_jpeg")
            }
        } else {
            Err("jpeg")
        };
        free(ptr.cast());
        result
    }
}
pub fn screen() -> Result<Vec<u8>> {
    DISPLAY.get().with(|frame| {
        jpeg(|out, n| unsafe {
            fmt2jpg(
                frame.0.as_mut_ptr(),
                frame.0.len(),
                320,
                240,
                PIXFORMAT_RGB565,
                80,
                out,
                n,
            )
        })
    })
}
pub fn capture(fresh: bool) -> Result<Vec<u8>> {
    CAMERA
        .get()
        .try_with(300, |ready| {
            if !*ready {
                return Err("camera_offline");
            }
            unsafe {
                if fresh {
                    let stale = esp_camera_fb_get();
                    if !stale.is_null() {
                        esp_camera_fb_return(stale)
                    }
                }
                let fb = esp_camera_fb_get();
                if fb.is_null() {
                    return Err("camera_timeout");
                }
                let result = jpeg(|out, n| frame2jpg(fb, 70, out, n));
                esp_camera_fb_return(fb);
                result
            }
        })
        .ok_or("camera_busy")?
}
