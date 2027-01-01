//! Read and update AKFW's existing LittleFS shards without casting flash to a
//! native struct. Never format an unreadable partition or reuse an invalid slot.
#![forbid(unsafe_code)]
use crate::{clip, Result, Store};
use alloc::{
    format,
    string::{String, ToString},
    vec::Vec,
};
use serde_json::{json, Value};
pub const CAPACITY: usize = 8192;
pub const SHARD: usize = 32;
pub const SIZE: usize = 512;
const KINDS: [&str; 5] = ["fact", "habit", "preference", "event", "feeling"];
const DAY: f32 = 86400.;
pub trait Files {
    /// Absent shard = empty. I/O failures must be reported separately.
    fn read(&self, index: usize) -> Result<Vec<u8>>;
    fn replace(&self, index: usize, data: &[u8]) -> Result<()>;
}
pub fn sensitive(s: &str) -> bool {
    let clean = s
        .chars()
        .filter(|c| !c.is_whitespace())
        .collect::<String>()
        .to_ascii_lowercase();
    [
        "password",
        "api_key",
        "apikey",
        "apiキー",
        "token",
        "パスワード",
        "暗証番号",
        "秘密鍵",
        "クレジット",
        "sk-",
        "s2_",
        "bearer",
    ]
    .iter()
    .any(|v| clean.contains(v))
}
fn crc(data: &[u8]) -> u32 {
    let mut v = !0u32;
    for b in data {
        v ^= u32::from(*b);
        for _ in 0..8 {
            v = (v >> 1) ^ (0xedb88320 & 0u32.wrapping_sub(v & 1))
        }
    }
    !v
}
fn u32at(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}
fn put(b: &mut [u8], at: usize, n: u32) {
    b[at..at + 4].copy_from_slice(&n.to_le_bytes())
}
fn f32at(b: &[u8], at: usize) -> f32 {
    f32::from_bits(u32at(b, at))
}
fn hash(h: u32, b: &[u8]) -> u32 {
    b.iter()
        .fold(h, |n, x| (n ^ u32::from(*x)).wrapping_mul(16777619))
}
pub fn digest(s: &str) -> u32 {
    hash(2166136261, s.as_bytes()) | 1
}
fn embedding(s: &str) -> [i8; 128] {
    let mut sums = [0f32; 128];
    let points: Vec<_> = s
        .chars()
        .map(|c| c.to_ascii_lowercase() as u32)
        .map(|p| {
            if (0x30a1..=0x30f6).contains(&p) {
                p - 0x60
            } else {
                p
            }
        })
        .filter(|p| {
            !matches!(p,0x3000..=0x303f|0xff01..=0xff0f|0x30fb|0xff1f)
                && (*p >= 128 || (*p as u8).is_ascii_alphanumeric())
        })
        .collect();
    for i in 0..points.len() {
        for (j, w) in [0.5, 1., 0.7].into_iter().enumerate() {
            let n = j + 1;
            if i + n > points.len() {
                break;
            }
            let mut h = hash(2166136261, &(n as u32).to_le_bytes());
            for p in &points[i..i + n] {
                h = hash(h, &p.to_le_bytes())
            }
            sums[h as usize % 128] += if h >> 31 == 0 { w } else { -w };
        }
    }
    let norm = libm::sqrtf(sums.iter().map(|x| x * x).sum());
    if norm <= 0. {
        return [0; 128];
    }
    sums.map(|x| libm::roundf(x / norm * 127.) as i8)
}

#[derive(Clone)]
struct Record {
    slot: u16,
    head: [u8; 172],
}
impl Record {
    fn id(&self) -> u32 {
        u32at(&self.head, 0)
    }
    fn created(&self) -> u32 {
        u32at(&self.head, 4)
    }
    fn pinned(&self) -> bool {
        self.head[31] != 0
    }
    fn mentions(&self) -> u16 {
        u16::from_le_bytes([self.head[28], self.head[29]])
    }
    fn number(&self, i: usize) -> f32 {
        f32at(&self.head, i)
    }
    fn strength(&self, t: u32) -> f32 {
        let last = u32at(&self.head, 8);
        if self.pinned() || last == 0 || t <= last {
            1.
        } else {
            libm::expf(-((t - last) as f32) / self.number(12))
        }
    }
    fn similarity(&self, q: &[i8; 128]) -> f32 {
        self.head[35..163]
            .iter()
            .zip(q)
            .map(|(a, b)| i32::from(*a as i8) * i32::from(*b))
            .sum::<i32>() as f32
            / 16129.
    }
    fn parse(slot: usize, data: &[u8]) -> Result<Option<Self>> {
        if u32at(data, 0) == 0 {
            return Ok(None);
        }
        let entry = Self {
            slot: slot as u16,
            head: data[..172].try_into().unwrap(),
        };
        if crc(&data[..168]) != u32at(data, 168)
            || data[30] >= 5
            || data[31] > 1
            || entry.number(12) <= 0.
            || [12, 16, 20, 24]
                .into_iter()
                .any(|i| !entry.number(i).is_finite())
        {
            return Err("memory_header");
        }
        entry.fields(data)?;
        Ok(Some(entry))
    }
    fn fields<'a>(&self, data: &'a [u8]) -> Result<(&'a str, &'a str)> {
        fn string(b: &[u8]) -> Result<&str> {
            let n = b.iter().position(|&c| c == 0).ok_or("memory_length")?;
            core::str::from_utf8(&b[..n]).map_err(|_| "memory_utf8")
        }
        if crc(&data[256..480]) != u32at(data, 480) {
            return Err("memory_crc");
        }
        let key = string(&data[256..297])?;
        if digest(key) != u32at(&self.head, 164) {
            return Err("memory_key");
        }
        Ok((key, string(&data[297..478])?))
    }
    fn shard(&self) -> usize {
        self.slot as usize / SHARD
    }
    fn offset(&self) -> usize {
        self.slot as usize % SHARD * SIZE
    }
    fn read(&self, fs: &impl Files) -> Result<(String, String)> {
        let b = fs.read(self.shard())?;
        let r = b
            .get(self.offset()..self.offset() + SIZE)
            .ok_or("memory_short")?;
        if u32at(r, 0) != self.id() {
            return Err("memory_stale");
        }
        let (k, v) = self.fields(r)?;
        Ok((k.into(), v.into()))
    }
    fn seal(&mut self) {
        let c = crc(&self.head[..168]);
        put(&mut self.head, 168, c)
    }
    fn recall(&mut self, t: u32) {
        if !self.pinned() {
            let growth = 1. + (0.3 + 2. * (1. - self.strength(t))) * (0.5 + self.number(16));
            let span = (self.number(12) * growth).min(400. * DAY);
            put(&mut self.head, 12, span.to_bits())
        }
        if t != 0 {
            put(&mut self.head, 8, t)
        }
        let n = self.mentions().saturating_add(1);
        self.head[28..30].copy_from_slice(&n.to_le_bytes());
        self.seal()
    }
}

pub struct Brain {
    scores: [f32; 13],
    rested: u32,
    rewards: u32,
}
impl Default for Brain {
    fn default() -> Self {
        Self {
            scores: [
                0., 0.5, 0.5, 0., 0.2, 0.35, 0.25, 0.25, 0.20, 0.25, 0.30, 0.15, 0.10,
            ],
            rested: 0,
            rewards: 0,
        }
    }
}
impl Brain {
    pub fn load(s: &impl Store) -> Result<Self> {
        let Some(b) = s.blob("brain_v1")? else {
            let mut v = Self::default();
            for (i, key) in ["p_mood", "p_energy", "p_curio"].into_iter().enumerate() {
                if let Some(bytes) = s.blob(key)? {
                    if bytes.len() == 4 && f32at(&bytes, 0).is_finite() {
                        v.scores[i] = f32at(&bytes, 0)
                    }
                }
            }
            return Ok(v);
        };
        if b.len() != 64 || u32at(&b, 0) != 1 {
            return Err("brain_version");
        }
        let scores: [f32; 13] = core::array::from_fn(|i| f32at(&b, i * 4 + 4));
        if scores.iter().any(|x| !x.is_finite())
            || scores[5..].iter().any(|x| !(0.0..=1.).contains(x))
        {
            return Err("brain_value");
        }
        Ok(Self {
            scores,
            rested: u32at(&b, 56),
            rewards: u32at(&b, 60),
        })
    }
    fn save(&self, s: &impl Store) -> Result<()> {
        let mut b = [0; 64];
        put(&mut b, 0, 1);
        for (i, v) in self.scores.iter().enumerate() {
            put(&mut b, 4 + i * 4, v.to_bits())
        }
        put(&mut b, 56, self.rested);
        put(&mut b, 60, self.rewards);
        s.put("brain_v1", &b)
    }
    fn rate(&self) -> f32 {
        (0.05 + 0.6 * self.scores[4]).clamp(0.05, 0.5)
    }
    pub fn json(&self) -> Value {
        let x = self.scores;
        let pct = |v: f32| (v * 100. + 0.5) as i32;
        json!({"mood":(100.*x[0]) as i32,"energy":(100.*x[1]) as i32,"curiosity":(100.*x[2]) as i32,
            "expected_reward":(100.*x[3]) as i32,"learning_rate":pct(self.rate()),"rewards":self.rewards,
            "salience":x[5..8].iter().copied().map(pct).collect::<Vec<_>>(),
            "kind_bias":x[8..].iter().copied().map(pct).collect::<Vec<_>>()})
    }
    pub fn mood(&self) -> f32 {
        self.scores[0]
    }
    fn reward(&mut self, t: u32, reward: f32) -> f32 {
        let x = &mut self.scores;
        if self.rested > 0 && t > self.rested {
            let h = (t - self.rested) as f32 / 3600.;
            x[0] *= libm::expf(-h / 6.);
            x[1] = 0.5 + (x[1] - 0.5) * libm::expf(-h / 8.);
            x[2] = 0.5 + (x[2] - 0.5) * libm::expf(-h / 72.);
        }
        if t != 0 {
            self.rested = t
        }
        let reward = reward.clamp(-1., 1.);
        let delta = reward - x[3];
        x[3] += 0.1 * delta;
        x[4] = 0.9 * x[4] + 0.1 * delta.abs();
        x[0] = (x[0] * 0.9 + 0.35 * delta + 0.1 * reward).clamp(-1., 1.);
        x[1] = (x[1] + 0.15 * delta.abs() - 0.02).clamp(0., 1.);
        self.rewards = self.rewards.saturating_add(1);
        delta
    }
}

pub struct Archive {
    entries: Vec<Record>,
    pub brain: Brain,
    ready: bool,
    error: bool,
    ask: bool,
    revision: u32,
    previous: Vec<u32>,
    pending: Vec<u32>,
}
impl Archive {
    pub fn offline() -> Self {
        Self {
            entries: Vec::new(),
            brain: Brain::default(),
            ready: false,
            error: true,
            ask: false,
            revision: 0,
            previous: Vec::new(),
            pending: Vec::new(),
        }
    }
    pub fn load(fs: &impl Files, s: &impl Store) -> Result<Self> {
        let mut a = Self {
            ready: true,
            error: false,
            brain: Brain::load(s)?,
            ask: s.byte("mem_org")?.unwrap_or(0) != 0,
            revision: 1,
            ..Self::offline()
        };
        for i in 0..CAPACITY / SHARD {
            let data = fs.read(i)?;
            if data.len() > SIZE * SHARD || data.len() % SIZE != 0 {
                return Err("memory_size");
            }
            for (j, block) in data.as_chunks::<SIZE>().0.iter().enumerate() {
                if let Some(entry) = Record::parse(i * SHARD + j, block)? {
                    a.entries.push(entry)
                }
            }
        }
        a.sort();
        Ok(a)
    }
    fn sort(&mut self) {
        self.entries
            .sort_unstable_by_key(|v| core::cmp::Reverse((v.created(), v.id())));
    }
    pub fn summary(&self) -> Value {
        let n = self.entries.len();
        json!({"available":self.ready,"count":n,"capacity":CAPACITY,"percent":(n*100+CAPACITY/2)/CAPACITY,
        "organize_mode":if self.ask{"ask"}else{"auto"},"organize_needed":n>=CAPACITY*3/4,
        "save_state":if self.error{"error"}else{"saved"},"revision":self.revision})
    }
    pub fn view(&self, fs: &impl Files, i: usize, t: u32) -> Result<Value> {
        let mut v = json!({"count":self.entries.len(),"capacity":CAPACITY,"index":i,"revision":self.revision,"save_state":if self.error{"error"}else{"saved"}});
        if let Some(r) = self.entries.get(i) {
            let (key, text) = r.read(fs)?;
            let fields = json!({"entry_id":r.id(),"key":key,"text":text,"kind":KINDS[r.head[30] as usize],"manual":r.pinned(),
                "updated":r.created(),"mentions":r.mentions(),"importance":(r.number(16)*100.+0.5) as i32,
                "strength":(r.strength(t)*100.+0.5) as i32,"valence":(r.number(20)*100.) as i32,"liking":(r.number(24)*100.) as i32});
            v.as_object_mut()
                .unwrap()
                .extend(fields.as_object().unwrap().clone());
        }
        Ok(v)
    }
    pub fn mode(&mut self, s: &impl Store, ask: bool) -> Result<()> {
        s.put_byte("mem_org", u8::from(ask))?;
        self.ask = ask;
        Ok(())
    }
    fn commit(&mut self, fs: &impl Files, n: usize, bytes: &[u8]) -> Result<()> {
        let r = fs.replace(n, bytes);
        if r.is_err() {
            self.error = true
        }
        r?;
        self.revision = self.revision.wrapping_add(1);
        Ok(())
    }
    pub fn forget(&mut self, fs: &impl Files, id: u32) -> Result<()> {
        let ix = self
            .entries
            .iter()
            .position(|r| r.id() == id)
            .ok_or("memory_not_found")?;
        let r = &self.entries[ix];
        let n = r.shard();
        let at = r.offset();
        let mut data = fs.read(n)?;
        let block = data.get_mut(at..at + SIZE).ok_or("memory_short")?;
        if u32at(block, 0) != id {
            return Err("memory_stale");
        }
        block.fill(0);
        self.commit(fs, n, &data)?;
        self.entries.remove(ix);
        Ok(())
    }
    pub fn organize(&mut self, fs: &impl Files, t: u32) -> Result<usize> {
        let mut candidates: Vec<_> = self
            .entries
            .iter()
            .filter(|e| !e.pinned())
            .map(|e| {
                let score =
                    e.strength(t) * (0.3 + e.number(16)) * (1. + libm::log1pf(e.mentions() as f32))
                        + 0.3 * e.number(24).max(0.);
                (e.id(), score, e.strength(t) < 0.02 && e.number(16) < 0.5)
            })
            .collect();
        candidates.sort_unstable_by(|a, b| a.1.total_cmp(&b.1));
        let shrink = if self.entries.len() >= CAPACITY * 3 / 4 {
            self.entries.len() - CAPACITY * 3 / 5
        } else {
            0
        };
        let mut count = 0;
        for (i, (id, _, faded)) in candidates.into_iter().enumerate() {
            if faded || i < shrink {
                self.forget(fs, id)?;
                count += 1
            }
        }
        Ok(count)
    }
    pub fn remember(
        &mut self,
        fs: &impl Files,
        key: &str,
        text: &str,
        kind: u8,
        pin: bool,
        t: u32,
    ) -> Result<()> {
        if !self.ready {
            return Err("memory_offline");
        }
        let text = text.trim();
        if key.is_empty()
            || key.len() > 40
            || !key
                .bytes()
                .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b"_.:-".contains(&b))
            || kind >= 5
            || text.is_empty()
            || text.len() > 180
            || text.chars().any(char::is_control)
            || sensitive(text)
        {
            return Err("memory_invalid");
        }
        let q = embedding(text);
        let mut existing = None;
        let mut best = 0f32;
        for (i, e) in self.entries.iter().enumerate() {
            if u32at(&e.head, 164) == digest(key) && e.read(fs)?.0 == key {
                if !pin && e.pinned() {
                    return Err("memory_protected");
                }
                existing = Some(i);
                break;
            }
            let score = e.similarity(&q);
            if score > 0.92 && e.read(fs)?.1 == text && (!pin || e.pinned()) {
                return Ok(());
            }
            best = best.max(score);
        }
        let mut entry = if let Some(i) = existing {
            self.entries[i].clone()
        } else {
            if !self.ask && self.entries.len() >= CAPACITY * 3 / 4 {
                self.organize(fs, t)?;
            }
            let mut used = alloc::vec![false;CAPACITY];
            for r in &self.entries {
                used[r.slot as usize] = true
            }
            let slot = used.iter().position(|b| !*b).ok_or("memory_full")? as u16;
            let id = self
                .entries
                .iter()
                .map(Record::id)
                .max()
                .unwrap_or(0)
                .checked_add(1)
                .ok_or("memory_full")?;
            let mut head = [0; 172];
            put(&mut head, 0, id);
            put(&mut head, 4, t);
            put(&mut head, 8, t);
            let novelty = (1. - best).clamp(0., 1.);
            let emotion = if pin { 0.5 } else { 0.2 };
            let x = &self.brain.scores;
            let importance =
                (x[8 + kind as usize] + x[5] * emotion + x[6] * novelty).clamp(0.05, 1.);
            put(
                &mut head,
                12,
                (DAY * (1. + 13. * importance * importance)).to_bits(),
            );
            put(&mut head, 16, importance.to_bits());
            head[32] = (emotion * 255.) as u8;
            head[33] = (novelty * 255.) as u8;
            Record { head, slot }
        };
        if existing.is_some() {
            entry.recall(t)
        }
        if pin {
            entry.head[31] = 1;
            put(&mut entry.head, 12, 1e9f32.to_bits());
            put(&mut entry.head, 16, 1f32.to_bits())
        }
        entry.head[30] = kind;
        entry.head[35..163].copy_from_slice(&q.map(|m| m as u8));
        put(&mut entry.head, 164, digest(key));
        entry.seal();
        let mut b = fs.read(entry.shard())?;
        let at = entry.offset();
        if b.len() < at + SIZE {
            b.resize(at + SIZE, 0)
        }
        let r = &mut b[at..at + SIZE];
        if u32at(r, 0) != if existing.is_some() { entry.id() } else { 0 } {
            return Err("memory_stale");
        }
        r.fill(0);
        r[..172].copy_from_slice(&entry.head);
        r[256..256 + key.len()].copy_from_slice(key.as_bytes());
        r[297..297 + text.len()].copy_from_slice(text.as_bytes());
        let hash = crc(&r[256..480]);
        put(r, 480, hash);
        self.commit(fs, entry.shard(), &b)?;
        if let Some(i) = existing {
            self.entries[i] = entry
        } else {
            self.entries.push(entry)
        }
        self.brain.scores[2] = (self.brain.scores[2] + 0.05 * (0.6 - best)).clamp(0., 1.);
        self.sort();
        Ok(())
    }
    /// Limit context even when thousands of entries match. Keep private
    /// records and unrelated facts off the wire, including in "remember" mode.
    pub fn context(&mut self, fs: &impl Files, q: &str, t: u32) -> String {
        self.pending.clear();
        if !self.ready || sensitive(q) {
            return String::new();
        }
        let e = embedding(q);
        let mut best = [(0.27, usize::MAX); 2];
        for (i, r) in self.entries.iter().enumerate() {
            let score = r.similarity(&e)
                * (0.4 + 0.6 * r.strength(t))
                * (0.7 + 0.3 * r.number(16))
                * (1. + 0.2 * r.number(24))
                + if r.pinned() { 0.05 } else { 0. };
            if score > best[0].0 {
                best[1] = best[0];
                best[0] = (score, i)
            } else if score > best[1].0 {
                best[1] = (score, i)
            }
        }
        let mut out = String::new();
        for (_, i) in best {
            if let Some(r) = self.entries.get(i) {
                if let Ok((_, v)) = r.read(fs) {
                    if sensitive(&v) || v == q {
                        continue;
                    }
                    if !out.is_empty() {
                        out.push('\n')
                    }
                    out.push_str(clip(&v, 135));
                    self.pending.push(r.id());
                }
            }
        }
        out
    }
    pub fn learn(&mut self, fs: &impl Files, s: &impl Store, t: u32, reward: f32) -> Result<()> {
        if !self.ready {
            return Err("memory_offline");
        }
        let delta = self.brain.reward(t, reward);
        let rate = self.brain.rate();
        let mut ids = core::mem::take(&mut self.previous);
        ids.extend(&self.pending);
        ids.sort_unstable();
        ids.dedup();
        for id in &ids {
            let Some(i) = self.entries.iter().position(|e| e.id() == *id) else {
                continue;
            };
            let mut r = self.entries[i].clone();
            if self.pending.contains(id) {
                r.recall(t)
            }
            // The prior reply, not the current query, earned the reaction.
            if !self.pending.contains(id) {
                let val = (r.number(24) + rate * delta).clamp(-1., 1.);
                put(&mut r.head, 24, val.to_bits());
                if !r.pinned() {
                    for j in 0..3 {
                        let w = &mut self.brain.scores[5 + j];
                        *w = (*w + 0.05 * rate * delta * f32::from(r.head[32 + j]) / 255.)
                            .clamp(0.05, 0.6)
                    }
                    let bias = &mut self.brain.scores[8 + r.head[30] as usize];
                    *bias = (*bias + 0.03 * rate * delta).clamp(0.05, 0.6);
                }
                r.seal();
            }
            let mut b = fs.read(r.shard())?;
            let h = b
                .get_mut(r.offset()..r.offset() + 172)
                .ok_or("memory_short")?;
            if u32at(h, 0) != *id {
                return Err("memory_stale");
            }
            h.copy_from_slice(&r.head);
            self.commit(fs, r.shard(), &b)?;
            self.entries[i] = r;
        }
        self.previous = core::mem::take(&mut self.pending);
        self.brain.save(s)
    }
}
pub fn explicit(q: &str) -> Option<String> {
    if [
        "覚えてる",
        "覚えている",
        "おぼえてる",
        "覚えています",
        "覚えてた",
    ]
    .iter()
    .any(|s| q.contains(s))
    {
        return None;
    }
    for word in ["覚えて", "おぼえて", "メモして", "めもして"] {
        if q.contains(word) {
            let (before, after) = q.split_once(word)?;
            let before = before.trim_end_matches([' ', '、']);
            let fact = if after.trim_matches([' ', '、', '。', '！', 'ね']).is_empty() {
                before.strip_suffix("って").unwrap_or(before).to_string()
            } else {
                format!("{before}{after}")
            };
            return Some(fact.trim_matches([' ', '、', '。', '！']).to_string());
        }
    }
    None
}
pub fn key(prefix: &str, text: &str) -> String {
    format!("{prefix}:{:08x}", digest(text))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn explicit_fact_ends_before_the_request() {
        assert_eq!(
            explicit("金曜は休みって覚えてね。").as_deref(),
            Some("金曜は休み")
        );
        assert_eq!(
            explicit("覚えて、好きな色は白").as_deref(),
            Some("好きな色は白")
        );
        assert_eq!(explicit("覚えてる？"), None);
    }
    use crate::test_store::Fake;
    use std::{
        cell::{Cell, RefCell},
        collections::HashMap,
        fs,
        path::PathBuf,
    };
    #[derive(Default)]
    struct Disk(RefCell<HashMap<usize, Vec<u8>>>, Cell<bool>);
    impl Files for Disk {
        fn read(&self, n: usize) -> Result<Vec<u8>> {
            Ok(self.0.borrow().get(&n).cloned().unwrap_or_default())
        }
        fn replace(&self, n: usize, b: &[u8]) -> Result<()> {
            if self.1.get() {
                return Err("disk_full");
            }
            self.0.borrow_mut().insert(n, b.to_vec());
            Ok(())
        }
    }
    #[test]
    fn round_trip_corruption_and_recovery() {
        let fs = Disk::default();
        let s = Fake::default();
        let mut a = Archive::load(&fs, &s).unwrap();
        for i in 0..34 {
            a.remember(
                &fs,
                &format!("food:{i}"),
                &format!("りんごを{i}個"),
                0,
                true,
                100 + i,
            )
            .unwrap()
        }
        let mut a = Archive::load(&fs, &s).unwrap();
        assert_eq!(a.view(&fs, 0, 150).unwrap()["text"], "りんごを33個");
        assert_eq!(
            a.remember(&fs, "food:1", "梨", 1, false, 152),
            Err("memory_protected")
        );
        assert_eq!(a.organize(&fs, 1000000000).unwrap(), 0);
        assert_eq!(a.context(&fs, "リンゴは何個？", 156).lines().count(), 2);
        a.learn(&fs, &s, 157, 0.5).unwrap();
        assert_eq!(Brain::load(&s).unwrap().json()["rewards"], 1);
        assert_eq!(
            a.remember(&fs, "test", "暗証番号", 0, true, 0),
            Err("memory_invalid")
        );
        fs.1.set(true);
        assert!(a.forget(&fs, 2).is_err());
        assert_eq!(a.entries.len(), 34);
        fs.1.set(false);
        a.forget(&fs, 2).unwrap();
        assert_eq!(Archive::load(&fs, &s).unwrap().entries.len(), 33);
        fs.0.borrow_mut().get_mut(&0).unwrap()[300] ^= 1;
        assert_eq!(Archive::load(&fs, &s).err(), Some("memory_crc"));
    }
    #[test]
    fn existing_shards_read_only() {
        let Some(dir) = std::env::var_os("AKFW_TEST_SHARDS") else {
            return;
        };
        let fs = Disk::default();
        let mut expected = 0;
        for i in 0..CAPACITY / SHARD {
            let p = PathBuf::from(&dir).join(format!("m{i:03}.bin"));
            if !p.exists() {
                continue;
            }
            let b = fs::read(p).unwrap();
            expected += b
                .as_chunks::<SIZE>()
                .0
                .iter()
                .filter(|d| u32at(*d, 0) != 0)
                .count();
            fs.0.borrow_mut().insert(i, b);
        }
        fs.1.set(true);
        let archive = Archive::load(&fs, &Fake::default()).unwrap();
        assert!(expected > 0);
        assert_eq!(archive.entries.len(), expected);
        let mut matches = 0;
        for r in &archive.entries {
            let (_, s) = r.read(&fs).unwrap();
            if r.similarity(&embedding(&s)) > 0.96 {
                matches += 1
            }
        }
        eprintln!("{expected} records verified, {matches} embeddings match");
        assert!(matches >= expected * 95 / 100)
    }
}
