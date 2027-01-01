//! Only writes a new shard after the old file was read and validated.
//! The temporary file is closed before the atomic LittleFS rename.
use super::sys::*;
use crate::{
    memory::{Files, CAPACITY, SHARD, SIZE},
    Result,
};
use alloc::{ffi::CString, format, vec, vec::Vec};
use core::mem::zeroed;

pub struct Flash;
impl Flash {
    pub fn mount() -> Result<Self> {
        let mut c: esp_vfs_littlefs_conf_t = unsafe { zeroed() };
        c.base_path = c"/mem".as_ptr();
        c.partition_label = c"memory".as_ptr();
        c.set_format_if_mount_failed(0);
        if unsafe { esp_vfs_littlefs_register(&c) } != 0 {
            return Err("memory_mount");
        }
        Ok(Self)
    }
    fn path(n: usize) -> Result<CString> {
        if n >= CAPACITY / SHARD {
            return Err("memory_index");
        }
        CString::new(format!("/mem/m{n:03}.bin")).map_err(|_| "memory_path")
    }
}
impl Files for Flash {
    fn read(&self, n: usize) -> Result<Vec<u8>> {
        super::persist::call(move || Flash.read_direct(n))
    }
    fn replace(&self, n: usize, data: &[u8]) -> Result<()> {
        let owned = data.to_vec();
        super::persist::call(move || Flash.replace_direct(n, &owned))
    }
}
impl Flash {
    fn read_direct(&self, n: usize) -> Result<Vec<u8>> {
        let name = Self::path(n)?;
        unsafe {
            let file = fopen(name.as_ptr(), c"rb".as_ptr());
            if file.is_null() {
                return if *__errno() == 2 {
                    Ok(Vec::new())
                } else {
                    Err("memory_open")
                };
            }
            let len = if fseek(file, 0, 2) == 0 {
                ftell(file)
            } else {
                -1
            };
            if len < 0
                || len as usize > SIZE * SHARD
                || len as usize % SIZE != 0
                || fseek(file, 0, 0) != 0
            {
                fclose(file);
                return Err("memory_size");
            }
            let len = len as usize;
            let mut data = vec![0u8; len];
            let got = fread(data.as_mut_ptr().cast(), 1, len, file);
            if fclose(file) != 0 || got != len {
                return Err("memory_read");
            }
            Ok(data)
        }
    }
    fn replace_direct(&self, n: usize, data: &[u8]) -> Result<()> {
        if data.is_empty() || data.len() > SHARD * SIZE || data.len() % SIZE != 0 {
            return Err("memory_size");
        }
        let path = Self::path(n)?;
        // Caller serializes all updates under a single archive mutex.
        unsafe {
            let temp = c"/mem/akfw.tmp".as_ptr();
            let file = fopen(temp, c"wb".as_ptr());
            if file.is_null() {
                return Err("memory_create");
            }
            let complete = fwrite(data.as_ptr().cast(), 1, data.len(), file) == data.len()
                && fflush(file) == 0
                && fsync(fileno(file)) == 0;
            if fclose(file) != 0 || !complete || rename(temp, path.as_ptr()) != 0 {
                remove(temp);
                return Err("memory_write");
            }
        }
        Ok(())
    }
}
