//! Optional removable storage. No credentials or raw audio are written here.
//! Keep the 0.7 SD files intact in their original directory.
#![forbid(unsafe_code)]
use crate::{clip, cloud::Request, memory::sensitive, wire};
use alloc::{format, string::String, vec::Vec};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};

pub const MAX_CACHE: usize = 8192;
pub const MAX_LOG: usize = 40 * 1024;
const MAX_REPLY: usize = 600;
const PART_LINES: usize = 40;
const EARLIEST: u32 = 1_704_067_200;

/// A missing switch reading must never count as a physical eject. In
/// particular, an unreadable card must not loop through mount attempts.
#[derive(Default)]
pub struct Slot {
    attempted: bool,
}
impl Slot {
    pub fn should_mount(&mut self, present: Option<bool>, mounted: bool) -> bool {
        match present {
            Some(false) => self.attempted = false,
            // The caller unmounts on loss of detection. A working card can
            // return, with a new generation, after a temporary I²C error.
            None if mounted => self.attempted = false,
            Some(true) if !self.attempted && !mounted => {
                self.attempted = true;
                return true;
            }
            _ => {}
        }
        false
    }
}

/// Each turn is bound to the current mount. Retire its write access on any
/// I/O error, or on removal, even when the next card has the same contents.
#[derive(Default)]
pub struct Volume {
    mounted: bool,
    generation: u32,
    pub failed: bool,
    pub cursor: Option<Log>,
}
impl Volume {
    pub fn set_mounted(&mut self, mounted: bool) {
        if self.mounted != mounted {
            *self = Self {
                mounted,
                generation: self.generation.wrapping_add(1),
                ..Self::default()
            }
        }
    }
    pub fn ticket(&self) -> Option<u32> {
        (self.mounted && !self.failed).then_some(self.generation)
    }
    pub fn access<T>(
        &mut self,
        ticket: u32,
        work: impl FnOnce(&mut Self) -> crate::Result<T>,
    ) -> Option<T> {
        if self.ticket() != Some(ticket) {
            return None;
        }
        let result = work(self);
        self.failed = result.is_err();
        result.ok()
    }
}

pub struct Tag {
    pub slot: u8,
    digest: String,
}
impl Tag {
    /// Include the endpoint and every transmitted message (including the model).
    /// Never put the API key or raw prompt in the cache index.
    pub fn new(req: &Request) -> Self {
        let ep = req.ep;
        let mut h = Sha256::new();
        h.update(format!(
            "akfw-1|{}://{}:{}{}|",
            if ep.tls { "https" } else { "http" },
            ep.host,
            ep.port,
            ep.path
        ));
        h.update(&req.body);
        let digest = h.finalize();
        Self {
            slot: digest[0] % 64,
            digest: format!("{digest:x}"),
        }
    }
    pub fn encode(&self, now: u32, reply: &str) -> Option<Vec<u8>> {
        if now < EARLIEST || reply.is_empty() || reply.len() > MAX_REPLY || sensitive(reply) {
            return None;
        }
        serde_json::to_vec(&json!({"key":self.digest,"at":now,"answer":reply}))
            .ok()
            .filter(|b| b.len() <= MAX_CACHE)
    }
    pub fn lookup(&self, now: u32, raw: &[u8]) -> Option<String> {
        if raw.len() > MAX_CACHE || !wire::shallow(raw, 2) {
            return None;
        }
        let row: Value = serde_json::from_slice(raw).ok()?;
        let at = crate::number(&row["at"])?;
        let answer = row["answer"].as_str()?;
        if row["key"] != self.digest
            || at < EARLIEST
            || now.checked_sub(at)? > 3600
            || answer.is_empty()
            || answer.len() > MAX_REPLY
            || sensitive(answer)
        {
            return None;
        }
        Some(answer.into())
    }
}

/// Alternate bounded log segments. A write failure never replaces the latest segment.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Log {
    pub part: usize,
    pub lines: usize,
}
impl Log {
    pub fn resume(files: [&[u8]; 2]) -> Option<Self> {
        let mut last = [0u32; 2];
        let mut lengths = [0; 2];
        for (i, file) in files.iter().enumerate() {
            if file.len() > MAX_LOG || !file.is_empty() && !file.ends_with(b"\n") {
                return None;
            }
            for line in core::str::from_utf8(file).ok()?.lines() {
                let (time, rest) = line.split_once("\tQA\t")?;
                let stamp = time.parse::<u32>().ok()?;
                if !rest.contains('\t') || stamp < EARLIEST || stamp < last[i] {
                    return None;
                }
                last[i] = stamp;
                lengths[i] += 1;
                if lengths[i] > PART_LINES {
                    return None;
                }
            }
        }
        let part = usize::from(
            last[1] > last[0]
                || last[1] == last[0] && lengths[0] == PART_LINES && lengths[1] < PART_LINES,
        );
        Some(
            Self {
                part,
                lines: lengths[part],
            }
            .next_part(),
        )
    }
    fn next_part(self) -> Self {
        if self.lines >= PART_LINES {
            Self {
                part: 1 - self.part,
                lines: 0,
            }
        } else {
            self
        }
    }
    pub fn advanced(mut self) -> Self {
        self.lines += 1;
        self.next_part()
    }
    pub fn row(now: u32, q: &str, a: &str) -> Option<String> {
        if now < EARLIEST || q.is_empty() || a.is_empty() || sensitive(q) || sensitive(a) {
            return None;
        }
        let clean = |s: &str| s.replace(char::is_control, " ");
        Some(format!(
            "{now}\tQA\t{}\t{}\n",
            clean(clip(q, 280)),
            clean(clip(a, MAX_REPLY))
        ))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::cloud::{Endpoint, ABACUS, CHAT};
    const STAMP: u32 = 1_798_778_880;
    #[test]
    fn slot_mounts_once_and_rejects_a_turn_from_another_card() {
        let (mut slot, mut volume) = (Slot::default(), Volume::default());
        assert!(volume.ticket().is_none());
        assert!(!slot.should_mount(None, false));
        assert!(slot.should_mount(Some(true), false));
        // A mount failure and I²C noise are not a new insertion.
        for reading in [Some(true), None, Some(true), Some(false)] {
            assert!(!slot.should_mount(reading, false));
        }
        assert!(slot.should_mount(Some(true), false));
        volume.set_mounted(true);
        let first = volume.ticket().unwrap();
        assert!(!slot.should_mount(Some(true), true));
        volume.set_mounted(true);
        assert_eq!(volume.access(first, |_| Ok(5)), Some(5));
        assert!(!slot.should_mount(None, true));
        volume.set_mounted(false);
        assert!(volume.ticket().is_none());
        assert!(slot.should_mount(Some(true), false));
        volume.set_mounted(true);
        assert_eq!(volume.access::<()>(first, |_| panic!("old turn")), None);
        let second = volume.ticket().unwrap();
        assert_ne!(first, second);
        assert_eq!(volume.access::<()>(second, |_| Err("sd_write")), None);
        assert!(volume.failed);
        assert_eq!(volume.access::<()>(second, |_| panic!("write retry")), None);
        volume.set_mounted(false);
        volume.set_mounted(true);
        assert!(volume.ticket().is_some());
        assert!(!volume.failed);
    }
    #[test]
    fn exact_request_cache_is_bounded_and_rejects_clock_rollback() {
        let ep = Endpoint {
            host: ABACUS,
            path: CHAT,
            port: 443,
            tls: true,
            key: "unit-test",
            model: "fixed",
        };
        let first = Tag::new(&Request::once(ep, "question").unwrap());
        let data = first.encode(STAMP, "答え").unwrap();
        assert!(first.slot < 64);
        assert!(!core::str::from_utf8(&data).unwrap().contains("question"));
        assert_eq!(first.lookup(STAMP + 3600, &data).as_deref(), Some("答え"));
        for now in [0, STAMP - 1, STAMP + 3601] {
            assert!(first.lookup(now, &data).is_none())
        }
        for n in 0..data.len() {
            assert!(first.lookup(STAMP, &data[..n]).is_none())
        }
        for (provider, text) in [
            (ep, "question2"),
            (
                Endpoint {
                    model: "other",
                    ..ep
                },
                "question",
            ),
            (
                Endpoint {
                    host: "example.invalid",
                    ..ep
                },
                "question",
            ),
        ] {
            let other = Tag::new(&Request::once(provider, text).unwrap());
            assert!(other.lookup(STAMP, &data).is_none());
        }
        assert!(first.encode(STAMP, "api_key").is_none());
    }
    #[test]
    fn removable_log_remounts_at_each_boundary_and_refuses_a_partial_tail() {
        let mut files = [String::new(), String::new()];
        let mut cursor = Log::resume([b"", b""]).unwrap();
        for i in 0..203 {
            let row = Log::row(STAMP + i, "a\nb", "c\td").unwrap();
            assert_eq!(row.lines().count(), 1);
            let file = &mut files[cursor.part];
            if cursor.lines == 0 {
                file.clear();
            }
            file.push_str(&row);
            cursor = cursor.advanced();
            assert_eq!(
                Log::resume([files[0].as_bytes(), files[1].as_bytes()]),
                Some(cursor)
            );
            assert!(files.iter().map(|s| s.lines().count()).sum::<usize>() <= 80)
        }
        assert!(Log::resume([b"short", b""]).is_none());
        assert!(Log::row(STAMP, "a", "パスワード").is_none());
    }
}
