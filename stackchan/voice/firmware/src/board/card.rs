//! Files on the optional SD card. A mount/unmount and a file operation may
//! never overlap. A reply cannot migrate to a card inserted mid-conversation.
use super::{
    epoch,
    rt::{Once, Shared},
    sys::*,
};
use crate::{
    cloud::Request,
    media::{Log, Tag, Volume, MAX_CACHE, MAX_LOG},
    Result,
};
use alloc::{ffi::CString, format, string::String, vec, vec::Vec};
use core::ffi::CStr;

static VOLUME: Once<Shared<Volume>> = Once::empty();
pub fn init() {
    VOLUME.set(Shared::new(Volume::default()))
}

pub fn poll(refresh: impl FnOnce() -> bool) {
    VOLUME.get().with(|v| v.set_mounted(refresh()))
}
pub fn failed() -> bool {
    VOLUME.get().with(|v| v.failed)
}

const LOGS: [&CStr; 2] = [c"/sd/akfw/chat0.tsv", c"/sd/akfw/chat1.tsv"];

fn path(tag: &Tag) -> Result<CString> {
    CString::new(format!("/sd/akfw/c{:02}.json", tag.slot)).map_err(|_| "sd_path")
}

fn read(path: &CStr, max: usize) -> Result<Vec<u8>> {
    // SAFETY: filenames are generated locally. The file is closed before
    // releasing the volume lock. The buffer is bounded even for a bad card.
    unsafe {
        let f = fopen(path.as_ptr(), c"rb".as_ptr());
        if f.is_null() {
            return if *__errno() == 2 {
                Ok(Vec::new())
            } else {
                Err("sd_open")
            };
        }
        let len = if fseek(f, 0, 2) == 0 { ftell(f) } else { -1 };
        if len < 0 || len as usize > max || fseek(f, 0, 0) != 0 {
            fclose(f);
            return Err("sd_size");
        }
        let mut buf = vec![0; len as usize];
        let n = fread(buf.as_mut_ptr().cast(), 1, buf.len(), f);
        if fclose(f) != 0 || n != buf.len() {
            return Err("sd_read");
        }
        Ok(buf)
    }
}
fn save(path: &CStr, data: &[u8], append: bool) -> Result<()> {
    // SAFETY: synchronous write under the volume lock. Neither data nor
    // filename can be invalidated until the final fclose.
    unsafe {
        if mkdir(c"/sd/akfw".as_ptr(), 0o700) != 0 && *__errno() != 17 {
            return Err("sd_directory");
        }
        let mode = if append { c"ab" } else { c"wb" };
        let f = fopen(path.as_ptr(), mode.as_ptr());
        if f.is_null() {
            return Err("sd_open");
        }
        let ok = fwrite(data.as_ptr().cast(), 1, data.len(), f) == data.len()
            && fflush(f) == 0
            && fsync(fileno(f)) == 0;
        if fclose(f) != 0 || !ok {
            return Err("sd_write");
        }
        Ok(())
    }
}
pub struct Turn {
    generation: u32,
    tag: Option<Tag>,
    log: bool,
}
impl Turn {
    pub fn open(req: &Request, cache: bool, log: bool) -> Option<Self> {
        if (!cache && !log) || epoch() == 0 {
            return None;
        }
        let generation = VOLUME.get().with(|v| v.ticket())?;
        Some(Self {
            generation,
            tag: cache.then(|| Tag::new(req)),
            log,
        })
    }
    fn access<T>(&self, work: impl FnOnce(&mut Volume) -> Result<T>) -> Option<T> {
        VOLUME.get().with(|v| v.access(self.generation, work))
    }
    pub fn lookup(&self) -> Option<String> {
        let tag = self.tag.as_ref()?;
        self.access(|_| Ok(tag.lookup(epoch(), &read(&path(tag)?, MAX_CACHE)?)))?
    }
    pub fn finish(&self, q: &str, answer: &str, cached: bool) {
        let now = epoch();
        self.access(|v| {
            if !cached {
                if let Some(tag) = &self.tag {
                    if let Some(bytes) = tag.encode(now, answer) {
                        save(&path(tag)?, &bytes, false)?;
                    }
                }
            }
            if self.log {
                if let Some(row) = Log::row(now, q, answer) {
                    let cursor = match v.cursor {
                        Some(c) => c,
                        None => Log::resume([&read(LOGS[0], MAX_LOG)?, &read(LOGS[1], MAX_LOG)?])
                            .ok_or("sd_log")?,
                    };
                    save(LOGS[cursor.part], row.as_bytes(), cursor.lines != 0)?;
                    v.cursor = Some(cursor.advanced());
                }
            }
            Ok(())
        });
    }
}
