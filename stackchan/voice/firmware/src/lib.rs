//! AKFW. Hardware I/O is isolated under board; all policies run on the host too.
#![cfg_attr(target_arch = "xtensa", no_std)]
#![deny(unsafe_op_in_unsafe_fn)]
extern crate alloc;

#[path = "../../rust/src/audio.rs"]
pub mod audio;
#[path = "../../rust/src/budget.rs"]
pub mod budget;

#[cfg(target_arch = "xtensa")]
mod board;

pub mod settings;
pub mod spend;
pub mod timer;
pub type Result<T> = core::result::Result<T, &'static str>;

pub const MIC: u16 = 1;
pub const CAMERA: u16 = 2;
pub const BLE: u16 = 4;
pub const MOTION: u16 = 8;
pub const CHAT: u16 = 16;
pub const MEMORY: u16 = 32;
pub const ANSWER_CACHE: u16 = 64;
pub const HISTORY: u16 = 128;
pub const PROMPT_CACHE: u16 = 256;
pub const AUTONOMY: u16 = 512;
pub const LIVE_VOICE: u16 = 1024;

/// Limit bytes without ever splitting a Japanese character.
pub fn clip(text: &str, limit: usize) -> &str {
    &text[..text.floor_char_boundary(limit.min(text.len()))]
}

pub fn number(v: &serde_json::Value) -> Option<u32> {
    v.as_u64()?.try_into().ok()
}

pub trait Store {
    fn blob(&self, key: &str) -> Result<Option<alloc::vec::Vec<u8>>>;
    fn put(&self, key: &str, data: &[u8]) -> Result<()>;
    fn text(&self, key: &str) -> Result<Option<alloc::string::String>>;
    fn put_text(&self, key: &str, value: &str) -> Result<()>;
    fn byte(&self, key: &str) -> Result<Option<u8>>;
    fn put_byte(&self, key: &str, value: u8) -> Result<()>;
    fn uint(&self, key: &str) -> Result<Option<u32>>;
    fn put_uint(&self, key: &str, value: u32) -> Result<()>;
}

#[cfg(test)]
pub mod test_store {
    use super::*;
    use std::{
        cell::{Cell, RefCell},
        collections::BTreeMap,
    };

    #[derive(Default)]
    pub struct Fake {
        values: RefCell<BTreeMap<String, Vec<u8>>>,
        pub fail: Cell<bool>,
    }
    impl Store for Fake {
        fn blob(&self, key: &str) -> Result<Option<Vec<u8>>> {
            Ok(self.values.borrow().get(key).cloned())
        }
        fn put(&self, key: &str, data: &[u8]) -> Result<()> {
            if self.fail.get() {
                return Err("storage");
            };
            self.values.borrow_mut().insert(key.into(), data.into());
            Ok(())
        }
        fn text(&self, key: &str) -> Result<Option<String>> {
            Ok(self.blob(key)?.map(|s| String::from_utf8(s).unwrap()))
        }
        fn put_text(&self, key: &str, value: &str) -> Result<()> {
            self.put(key, value.as_bytes())
        }
        fn byte(&self, key: &str) -> Result<Option<u8>> {
            Ok(self.blob(key)?.map(|s| s[0]))
        }
        fn put_byte(&self, key: &str, value: u8) -> Result<()> {
            self.put(key, &[value])
        }
        fn uint(&self, key: &str) -> Result<Option<u32>> {
            Ok(self
                .blob(key)?
                .map(|s| u32::from_le_bytes(s.try_into().unwrap())))
        }
        fn put_uint(&self, key: &str, value: u32) -> Result<()> {
            self.put(key, &value.to_le_bytes())
        }
    }
}
pub mod cloud;
pub mod console;
pub mod dialog;
pub mod listen;
pub mod media;
pub mod memory;
pub mod menu;
pub mod motion;
pub mod reminder;
pub mod render;
pub mod sense;
pub mod state;
pub mod usage;
pub mod wire;

/// For short, bounded durations shared by tasks. A sample may have arrived
/// after a caller read its timestamp but before it acquired a mutex. Keep
/// clock wraparound while treating a just-arrived sample as zero age.
pub fn elapsed(now: u32, then: u32) -> u32 {
    let dt = now.wrapping_sub(then);
    if dt > u32::MAX - 60_000 {
        0
    } else {
        dt
    }
}
#[cfg(test)]
#[test]
fn concurrent_timestamp_and_wrap() {
    assert_eq!(elapsed(700, 741), 0);
    assert_eq!(elapsed(1, u32::MAX), 2);
    assert_eq!(elapsed(1140, 1100), 40);
}
