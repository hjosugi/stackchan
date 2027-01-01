//! 32-day JST ring. The two encodings match usageNN and listenNN in NVS.
#![forbid(unsafe_code)]
use crate::{number, Result, Store};
use alloc::{format, string::String, vec, vec::Vec};
use serde_json::{json, Value};
const WEEK_SLOTS: u32 = 32;
// scv_usage::Day uses an 8-byte aligned Totals on ESP32-S3. Both Totals
// and Day have 4 bytes of tail padding. Do not interpret padding as a date.
const DAY_SIZE: usize = 48;
const DAY_OFFSET: usize = 40;
const FIELDS: [&str; 7] = [
    "noise",
    "short",
    "empty",
    "stt_error",
    "no_name",
    "replied",
    "reply_error",
];
#[derive(Clone, Copy)]
pub enum Outcome {
    Noise,
    Short,
    Empty,
    SttError,
    NoName,
    Replied,
    ReplyError,
}
#[derive(Default, Clone, Copy)]
pub struct Count {
    pub input: u32,
    pub cached: u32,
    pub output: u32,
    pub ms: u32,
}
#[derive(Default, Clone)]
struct Slot {
    day: u32,
    totals: [u64; 4],
    calls: u32,
}
#[derive(Default, Clone)]
struct Listening {
    day: u32,
    counts: [u32; 7],
    dirty: bool,
}
pub struct Usage {
    slots: Vec<Slot>,
    listens: Vec<Listening>,
    start: u32,
    previous: u32,
    flushed: u32,
    failed: bool,
}
fn days(y: u32, m: u32) -> u32 {
    match m {
        2 if y.is_multiple_of(4) && (!y.is_multiple_of(100) || y.is_multiple_of(400)) => 29,
        2 => 28,
        4 | 6 | 9 | 11 => 30,
        _ => 31,
    }
}
fn to_day(n: u32) -> Result<u32> {
    let (y, m, d) = (n / 10000, n / 100 % 100, n % 100);
    if !(2020..=2099).contains(&y) || !(1..=12).contains(&m) || !(1..=days(y, m)).contains(&d) {
        return Err("invalid_range");
    }
    let years = (1970..y).map(|yr| 337 + days(yr, 2)).sum::<u32>();
    Ok(years + (1..m).map(|mo| days(y, mo)).sum::<u32>() + d - 1)
}
fn date(mut d: u32) -> u32 {
    if d == 0 || d > 47481 {
        return 0;
    }
    let (mut y, mut m) = (1970, 1);
    while d >= 337 + days(y, 2) {
        d -= 337 + days(y, 2);
        y += 1
    }
    while d >= days(y, m) {
        d -= days(y, m);
        m += 1
    }
    y * 10000 + m * 100 + d + 1
}
fn day(now: i64) -> u32 {
    if (1704067200..4102412400).contains(&now) {
        ((now + 32400) / 86400) as u32
    } else {
        0
    }
}
pub fn period(now: i64, idx: usize) -> u32 {
    let d = day(now);
    match idx {
        0 => date(d),
        1 => date(d.saturating_sub(6)),
        2 => 0,
        _ => date(d.saturating_sub(29)),
    }
}
pub fn month(now: i64) -> u32 {
    date(day(now)) / 100
}

/// All device-side calendar answers use the same JST boundary as the usage ring.
pub fn calendar_answer(q: &str, now: i64) -> Option<String> {
    let date = date(day(now));
    let minute = (now.rem_euclid(86400) / 60 + 540) % 1440;
    let reply = match q {
        "今何時" | "いまなんじ" | "いま何時" | "今の時間" | "時間を教えて" | "何時" =>
        {
            format!("{}時{:02}分だよ", minute / 60, minute % 60)
        }
        "今日は何日"
        | "きょうはなんにち"
        | "今日の日付"
        | "今日は何月何日"
        | "今日は何曜日"
        | "きょうはなんようび"
        | "今日何曜日" => {
            let weekday = ["木", "金", "土", "日", "月", "火", "水"][(day(now) % 7) as usize];
            format!(
                "{}月{}日、{}曜日だよ",
                date / 100 % 100,
                date % 100,
                weekday
            )
        }
        _ => return None,
    };
    Some(if date == 0 {
        "まだ時計を合わせているよ".into()
    } else {
        reply
    })
}

fn period_for(q: &str) -> (usize, &'static str) {
    let mentions = |terms: &[&str]| terms.iter().any(|word| q.contains(word));
    if mentions(&["今日", "きょう"]) {
        (0, "今日")
    } else if mentions(&["7日", "７日", "一週間", "1週間", "１週間"]) {
        (1, "直近7日間")
    } else if mentions(&["30日", "３０日"]) {
        (3, "直近30日間")
    } else {
        (2, "今月")
    }
}
fn word(b: &[u8], i: usize) -> u32 {
    u32::from_le_bytes(b[i..i + 4].try_into().unwrap())
}
impl Usage {
    pub fn answer(&self, now: i64, q: &str) -> Result<String> {
        if day(now) == 0 {
            return Ok("時計が合ったら使用量を確認してね".into());
        }
        let (index, name) = period_for(q);
        let stats = self.json(now, &json!({"from":period(now,index)}), false)?;
        Ok(format!(
            "{}は入力 {}、うちキャッシュ {}、出力 {} トークン。音声認識は {} 秒だよ",
            name,
            stats["input_tokens"],
            stats["cached_input_tokens"],
            stats["output_tokens"],
            stats["stt_ms"].as_u64().unwrap_or_default() / 1000
        ))
    }
    pub fn load(s: &impl Store) -> Self {
        let mut u = Self {
            slots: vec![Slot::default(); 32],
            listens: vec![Listening::default(); 32],
            start: 0,
            previous: 0,
            flushed: 0,
            failed: false,
        };
        let read = |u: &mut Self| -> Result<()> {
            u.start = s.uint("usage_start")?.unwrap_or(0);
            for i in 0..WEEK_SLOTS {
                if let Some(b) = s.blob(&format!("usage{i:02}"))? {
                    // Also accept the packed format from early 0.8 development builds.
                    let offset = if b.len() == 40 { 36 } else { DAY_OFFSET };
                    if !matches!(b.len(), 40 | DAY_SIZE) || word(&b, offset) % WEEK_SLOTS != i {
                        u.failed = true
                    } else {
                        u.slots[i as usize] = Slot {
                            day: word(&b, offset),
                            calls: word(&b, 32),
                            totals: core::array::from_fn(|j| {
                                u64::from_le_bytes(b[j * 8..j * 8 + 8].try_into().unwrap())
                            }),
                        }
                    }
                }
                if let Some(b) = s.blob(&format!("listen{i:02}"))? {
                    if b.len() != 32 || word(&b, 0) % 32 != i {
                        u.failed = true
                    } else {
                        u.listens[i as usize] = Listening {
                            day: word(&b, 0),
                            counts: core::array::from_fn(|j| word(&b, 4 + j * 4)),
                            dirty: false,
                        }
                    }
                }
            }
            Ok(())
        };
        if read(&mut u).is_err() {
            u.failed = true
        }
        u
    }
    fn today(&mut self, d: u32) -> &mut Listening {
        let entry = &mut self.listens[(d % 32) as usize];
        if entry.day != d {
            *entry = Listening {
                day: d,
                dirty: true,
                ..Default::default()
            }
        }
        entry
    }
    pub fn note(&mut self, now: i64, o: Outcome) {
        let d = day(now);
        if d == 0 {
            return;
        }
        let entry = self.today(d);
        let n = &mut entry.counts[o as usize];
        *n = n.saturating_add(1);
        entry.dirty = true;
    }
    pub fn tick(&mut self, s: &impl Store, now: i64, t: u32) {
        let d = day(now);
        if d == 0 {
            return;
        }
        if self.start == 0 {
            self.start = d;
            if s.put_uint("usage_start", d).is_err() {
                self.failed = true
            }
        }
        self.today(d);
        if d == self.previous && t.wrapping_sub(self.flushed) < 300_000 {
            return;
        }
        self.previous = d;
        self.flushed = t;
        for (i, l) in self.listens.iter_mut().enumerate() {
            if !l.dirty {
                continue;
            }
            let bytes: Vec<_> = core::iter::once(l.day)
                .chain(l.counts)
                .flat_map(u32::to_le_bytes)
                .collect();
            if s.put(&format!("listen{i:02}"), &bytes).is_ok() {
                l.dirty = false
            } else {
                self.failed = true
            }
        }
    }
    pub fn add(&mut self, s: &impl Store, now: i64, c: Count) {
        let d = day(now);
        if d == 0 {
            return;
        }
        let i = d % 32;
        let slot = &mut self.slots[i as usize];
        if slot.day != d {
            *slot = Slot {
                day: d,
                ..Default::default()
            }
        }
        for (n, v) in slot
            .totals
            .iter_mut()
            .zip([c.input, c.cached.min(c.input), c.output, c.ms])
        {
            *n = n.saturating_add(u64::from(v))
        }
        if c.ms == 0 {
            slot.calls = slot.calls.saturating_add(1)
        }
        let mut b = [0u8; DAY_SIZE];
        for (n, out) in slot.totals.iter().zip(b.as_chunks_mut::<8>().0) {
            out.copy_from_slice(&n.to_le_bytes())
        }
        b[32..36].copy_from_slice(&slot.calls.to_le_bytes());
        b[DAY_OFFSET..DAY_OFFSET + 4].copy_from_slice(&d.to_le_bytes());
        if s.put(&format!("usage{i:02}"), &b).is_err() {
            self.failed = true
        }
    }
    pub fn json(&self, now: i64, v: &Value, listening: bool) -> Result<Value> {
        let d = day(now);
        let val = |key: &str, default: u32| match v.get(key) {
            None => Ok(default),
            Some(val) => match number(val).ok_or("invalid_range")? {
                0 => Ok(default),
                k => to_day(k),
            },
        };
        let from = val("from", if d == 0 { 0 } else { d + 1 - date(d) % 100 })?;
        let to = val("to", d)?;
        if d != 0 && (from > to || to > d) {
            return Err("invalid_range");
        }
        let min = d.saturating_sub(31);
        let mut out = json!({"from":date(from),"to":date(to),"today":date(d),"retained_from":date(min),"time_ready":d!=0,"save_error":self.failed});
        let in_range = |n| n != 0 && n >= from && n >= min && n <= to;
        if listening {
            let mut sum = [0u64; 7];
            let mut first = None;
            let mut days = 0u32;
            for l in self.listens.iter().filter(|e| in_range(e.day)) {
                first = Some(first.unwrap_or(l.day).min(l.day));
                days += 1;
                for (dst, n) in sum.iter_mut().zip(l.counts) {
                    *dst += u64::from(n)
                }
            }
            out["recorded_from"] = date(first.unwrap_or(0)).into();
            out["recorded_days"] = days.into();
            out["partial"] = (d != 0 && days < to - from + 1).into();
            for (key, n) in FIELDS.into_iter().zip(sum) {
                out[key] = n.into()
            }
        } else {
            let mut sum = [0u64; 4];
            let mut calls = 0u64;
            for e in self.slots.iter().filter(|e| in_range(e.day)) {
                for (dst, n) in sum.iter_mut().zip(e.totals) {
                    *dst = dst.saturating_add(n)
                }
                calls += u64::from(e.calls);
            }
            for (key, n) in [
                "input_tokens",
                "cached_input_tokens",
                "output_tokens",
                "stt_ms",
            ]
            .into_iter()
            .zip(sum)
            {
                out[key] = n.into()
            }
            out["calls"] = calls.into();
            out["budget_supported"] = true.into();
            out["listening_supported"] = true.into();
            out["recorded_from"] = date(self.start).into();
            out["partial"] = (d != 0 && from < self.start.max(min)).into();
        }
        Ok(out)
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    use crate::test_store::Fake;
    #[test]
    fn reads_and_updates_xtensa_day_without_touching_other_slots() {
        let s = Fake::default();
        let day = to_day(20270101).unwrap();
        let now = day as i64 * 86400;
        let key = format!("usage{:02}", day % 32);
        let mut bytes = [0x77u8; 48];
        for (i, n) in [352u64, 125, 31, 56].into_iter().enumerate() {
            bytes[i * 8..i * 8 + 8].copy_from_slice(&n.to_le_bytes())
        }
        bytes[32..36].copy_from_slice(&7u32.to_le_bytes());
        bytes[40..44].copy_from_slice(&day.to_le_bytes());
        s.put(&key, &bytes).unwrap();
        let mut u = Usage::load(&s);
        assert!(!u.failed);
        assert_eq!(u.json(now, &Value::Null, false).unwrap()["calls"], 7);
        assert_eq!(s.blob(&key).unwrap().unwrap(), bytes);
        u.add(
            &s,
            now,
            Count {
                input: 18,
                ..Default::default()
            },
        );
        let saved = s.blob(&key).unwrap().unwrap();
        assert_eq!(saved.len(), 48);
        assert_eq!(word(&saved, 0), 370);
        assert_eq!(word(&saved, 32), 8);
        assert_eq!(word(&saved, 40), day);
        assert_eq!(word(&saved, 36), 0);
        assert_eq!(word(&saved, 44), 0);
        assert!(!Usage::load(&s).failed);
        s.put(&key, &bytes[..35]).unwrap();
        assert!(Usage::load(&s).failed);
    }
    #[test]
    fn clock_matches_jst_and_usage_periods() {
        let midnight = to_day(20270101).unwrap() as i64 * 86400 - 32400;
        assert_eq!(
            calendar_answer("今何時", midnight - 1).as_deref(),
            Some("23時59分だよ")
        );
        assert_eq!(
            calendar_answer("今日は何日", midnight).as_deref(),
            Some("1月1日、金曜日だよ")
        );
        assert!(calendar_answer("何時", 0).unwrap().contains("時計"));
        assert!(calendar_answer("時間を大切に", midnight).is_none());
        let s = Fake::default();
        let mut u = Usage::load(&s);
        u.add(
            &s,
            midnight - 86400,
            Count {
                input: 121,
                ..Default::default()
            },
        );
        assert!(u
            .answer(midnight, "一週間の使用量")
            .unwrap()
            .contains("121"));
        assert!(u.answer(midnight, "30日間").unwrap().contains("121"));
        assert!(!u.answer(midnight, "今月").unwrap().contains("121"));
        assert!(!u.answer(midnight, "きょう").unwrap().contains("121"));
    }
    #[test]
    fn calendar_and_ring() {
        for d in [20200229, 20260101, 20270101, 20991231] {
            assert_eq!(date(to_day(d).unwrap()), d)
        }
        assert!(to_day(20270229).is_err());
        let s = Fake::default();
        let mut u = Usage::load(&s);
        let epoch = 1798778880;
        u.note(epoch, Outcome::NoName);
        u.tick(&s, epoch, 100);
        u.add(
            &s,
            epoch,
            Count {
                input: 400,
                cached: 100,
                output: 30,
                ms: 0,
            },
        );
        let u = Usage::load(&s);
        let v = u.json(epoch, &Value::Null, false).unwrap();
        assert_eq!(v["today"], 20270101);
        assert_eq!(v["cached_input_tokens"], 100);
        assert_eq!(u.json(epoch, &Value::Null, true).unwrap()["no_name"], 1);
        assert!(u.json(epoch, &json!({"to":20270102}), false).is_err());
        assert_eq!(
            u.json(epoch + 86400 * 32, &json!({"from":20270101}), false)
                .unwrap()["calls"],
            0
        );
    }
}
