//! Typed access to the existing dsv and servo namespaces. Never erase on
//! an initialization error. Old AKFW used Arduino Preferences::putBytes.
use super::sys::*;
use crate::{Result, Store};
use alloc::{ffi::CString, string::String, vec, vec::Vec};
use core::{
    ffi::{c_char, CStr},
    ptr,
};

const MISSING: i32 = 0x1102;
pub struct Nvs(nvs_handle_t);

fn key(s: &str) -> Result<CString> {
    if s.is_empty() || s.len() > 15 {
        return Err("nvs_key");
    }
    CString::new(s).map_err(|_| "nvs_key")
}

impl Nvs {
    pub fn init() -> Result<Self> {
        // SAFETY: Called once before Wi-Fi. No erase or reformat fallback.
        if unsafe { nvs_flash_init() } != 0 {
            return Err("nvs_init");
        }
        Self::open(c"dsv", NVS_READWRITE)
    }
    fn open(name: &CStr, mode: nvs_open_mode_t) -> Result<Self> {
        let mut h = 0;
        if unsafe { nvs_open(name.as_ptr(), mode, &mut h) } != 0 {
            return Err("nvs_open");
        }
        Ok(Self(h))
    }
    pub fn calibration() -> Result<[i32; 2]> {
        let mut h = 0;
        match unsafe { nvs_open(c"servo".as_ptr(), NVS_READONLY, &mut h) } {
            0 => (),
            MISSING => return Ok([460, 620]),
            _ => return Err("servo_calibration_invalid"),
        }
        let handle = Self(h);
        let mut pair = [460, 620];
        for (k, n) in [c"zero_pos_1", c"zero_pos_2"].into_iter().zip(&mut pair) {
            match unsafe { nvs_get_i32(handle.0, k.as_ptr(), n) } {
                0 | MISSING => (),
                _ => return Err("servo_calibration_invalid"),
            }
        }
        Ok(pair)
    }
    fn commit(&self, code: i32) -> Result<()> {
        if code == 0 && unsafe { nvs_commit(self.0) } == 0 {
            Ok(())
        } else {
            Err("nvs_write")
        }
    }
    fn fixed<T: Default>(
        &self,
        name: &str,
        get: unsafe extern "C" fn(u32, *const c_char, *mut T) -> i32,
    ) -> Result<Option<T>> {
        let mut n = T::default();
        match unsafe { get(self.0, key(name)?.as_ptr(), &mut n) } {
            0 => Ok(Some(n)),
            MISSING => Ok(None),
            _ => Err("nvs_read"),
        }
    }
    fn load(&self, name: &str, text: bool) -> Result<Option<Vec<u8>>> {
        let k = key(name)?;
        let get = |dst: *mut u8, size: &mut usize| unsafe {
            if text {
                nvs_get_str(self.0, k.as_ptr(), dst.cast(), size)
            } else {
                nvs_get_blob(self.0, k.as_ptr(), dst.cast(), size)
            }
        };
        let mut len = 0;
        match get(ptr::null_mut(), &mut len) {
            MISSING => return Ok(None),
            0 if len <= 16384 => (),
            _ => return Err("nvs_read"),
        }
        let mut b = vec![0u8; len];
        // The second call receives the exact buffer limit even if another
        // task changed the key. Never expose partial or non-terminated text.
        if get(b.as_mut_ptr(), &mut len) != 0 || len != b.len() || (text && b.pop() != Some(0)) {
            return Err("nvs_read");
        }
        Ok(Some(b))
    }
}
impl Drop for Nvs {
    fn drop(&mut self) {
        unsafe { nvs_close(self.0) }
    }
}
impl Store for Nvs {
    fn blob(&self, k: &str) -> Result<Option<Vec<u8>>> {
        self.load(k, false)
    }
    fn text(&self, k: &str) -> Result<Option<String>> {
        self.load(k, true)?
            .map(|s| String::from_utf8(s).map_err(|_| "nvs_encoding"))
            .transpose()
    }
    fn put(&self, k: &str, data: &[u8]) -> Result<()> {
        self.commit(unsafe {
            nvs_set_blob(self.0, key(k)?.as_ptr(), data.as_ptr().cast(), data.len())
        })
    }
    fn put_text(&self, k: &str, data: &str) -> Result<()> {
        let value = CString::new(data).map_err(|_| "nvs_encoding")?;
        self.commit(unsafe { nvs_set_str(self.0, key(k)?.as_ptr(), value.as_ptr()) })
    }
    fn uint(&self, k: &str) -> Result<Option<u32>> {
        self.fixed(k, nvs_get_u32)
    }
    fn byte(&self, k: &str) -> Result<Option<u8>> {
        self.fixed(k, nvs_get_u8)
    }
    fn put_uint(&self, k: &str, n: u32) -> Result<()> {
        self.commit(unsafe { nvs_set_u32(self.0, key(k)?.as_ptr(), n) })
    }
    fn put_byte(&self, k: &str, n: u8) -> Result<()> {
        self.commit(unsafe { nvs_set_u8(self.0, key(k)?.as_ptr(), n) })
    }
}
