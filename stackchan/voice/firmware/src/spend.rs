//! One in-flight request owns the durable hold. A reset, timeout or missing
//! usage never grants that allowance back. A failed write stops requests.
#![forbid(unsafe_code)]
use crate::{
    budget::{self, State, Stop, HOLD},
    Result, Store,
};
use serde_json::{json, Value};

const KEY: &str = "budget_v1";
#[derive(Clone, Copy)]
pub struct Plan {
    pub credits: u32,
    pub day: u32,
    pub minute: u32,
    pub dollars: f64,
    pub chat: &'static str,
    pub stt: &'static str,
    pub abacus: bool,
}
impl Plan {
    pub fn weekly(self) -> u32 {
        self.credits.saturating_mul(20)
    }
}

#[derive(Clone, Copy)]
pub struct Charge {
    pub abacus: bool,
    pub dollars: f64,
}
pub struct Receipt {
    before: State,
    charge: Charge,
    serial: u32,
}
pub struct Ledger {
    pub plan: Plan,
    saved: State,
    failed: bool,
    core_ok: bool,
    serial: u32,
    pending: bool,
}

/// Run the original on-device boundary checks at startup. Both the ledger
/// and the diagnostic flag use the same result, including on real Xtensa.
#[inline(never)]
fn check_core() -> bool {
    use crate::audio;
    let expected = b"UklGRigAAABXQVZFZm10IBAAAAABAAEAgD4AAAB9AAACABAAZGF0YQQAAAAAgP9/";
    let mut bytes = [0u8; 64];
    let samples = core::hint::black_box([i16::MIN, i16::MAX]);
    let mut state = State::default();
    let Some(p) = budget::period(core::hint::black_box(1704067200), 1, 0) else {
        return false;
    };
    if p.month != 202401 || p.week != 1 || state.advance(p) != Stop::None {
        return false;
    }
    state.bill(true, 0.5, 0.25, 0.08);
    audio::sum_squares(&samples) == 2147418113
        && audio::encoded_len(2, true) == Some(64)
        && audio::write(&[0, 128, 255, 127], &mut bytes, true) == Some(64)
        && &bytes == expected
        && state.usd == 0.25
        && state.weekly == 8
        && state.monthly == 8
        && state.held == 0
        && state.check(400000, 1., true, 0.5) == Stop::None
        && state.check(400000, 1., true, 1.) == Stop::Dollars
}

fn decode(b: &[u8]) -> Result<State> {
    if b.len() != 32 {
        return Err("invalid_budget");
    }
    let word = |i: usize| u32::from_le_bytes(b[i..i + 4].try_into().unwrap());
    let state = State {
        usd: f64::from_le_bytes(b[..8].try_into().unwrap()),
        month: word(8),
        cycle: word(12),
        week: word(16),
        weekly: word(20),
        monthly: word(24),
        held: word(28),
    };
    state.valid().then_some(state).ok_or("invalid_budget")
}
fn encode(s: State) -> [u8; 32] {
    let mut bytes = [0; 32];
    bytes[..8].copy_from_slice(&s.usd.to_le_bytes());
    for (dst, n) in bytes[8..]
        .as_chunks_mut::<4>()
        .0
        .iter_mut()
        .zip([s.month, s.cycle, s.week, s.weekly, s.monthly, s.held])
    {
        dst.copy_from_slice(&n.to_le_bytes())
    }
    bytes
}
fn read(s: &impl Store) -> Result<State> {
    if let Some(data) = s.blob(KEY)? {
        return decode(&data);
    }
    let old = |key: &str, fallback: f64| -> Result<f64> {
        match s.blob(key)? {
            Some(b) => Ok(f64::from_le_bytes(
                b.try_into().map_err(|_| "invalid_budget")?,
            )),
            None => Ok(fallback),
        }
    };
    let counter = |key: &str| s.uint(key).map(|n| n.unwrap_or(0) as f64);
    let llm = old(
        "llm_usd",
        (counter("in_tok")? * 0.27 + counter("out_tok")? * 1.10) / 1e6,
    )?;
    let stt = old("stt_usd", counter("stt_ms")? * 0.006 / 60000.)?;
    let before = State {
        month: s.uint("month")?.unwrap_or(0),
        usd: llm + stt,
        ..State::default()
    };
    before.valid().then_some(before).ok_or("invalid_budget")
}
fn message(stop: Stop) -> &'static str {
    match stop {
        Stop::None => "",
        Stop::Clock => "時計を合わせるまでクラウドを休むね",
        Stop::Storage => "予算を保存できないのでクラウドを休むね",
        Stop::Dollars => "今月の予算が足りないのでクラウドを休むね",
        Stop::Week => "今週の残りが少ないので Abacus を休むね",
        Stop::Month => "今月の残りが少ないので Abacus を休むね",
    }
}
impl Ledger {
    pub fn load(s: &impl Store, plan: Plan) -> Self {
        let saved = read(s);
        let core_ok = check_core();
        Self {
            plan,
            core_ok,
            failed: !core_ok || saved.is_err(),
            saved: saved.unwrap_or_default(),
            serial: 0,
            pending: false,
        }
    }
    fn view(&self, now: i64, c: Charge) -> (State, Stop, u32) {
        let mut v = self.saved;
        if self.failed {
            return (v, Stop::Storage, 0);
        }
        let Some(p) = budget::period(now, self.plan.day, self.plan.minute) else {
            return (v, Stop::Clock, 0);
        };
        let mut stop = v.advance(p);
        if stop == Stop::None {
            stop = v.check(self.plan.weekly(), self.plan.dollars, c.abacus, c.dollars)
        }
        (v, stop, p.next_reset)
    }
    fn write(&mut self, s: &impl Store, next: State) -> Result<()> {
        if self.failed || !next.valid() || s.put(KEY, &encode(next)).is_err() {
            self.failed = true;
            return Err("budget_storage");
        }
        self.saved = next;
        Ok(())
    }
    pub fn reserve(&mut self, s: &impl Store, now: i64, charge: Charge) -> Result<Receipt> {
        if self.pending {
            return Err("budget_busy");
        }
        let (before, stop, _) = self.view(now, charge);
        if stop != Stop::None {
            return Err("budget_exceeded");
        }
        let mut held = before;
        held.bill(charge.abacus, charge.dollars, -1., -1.);
        self.write(s, held)?;
        self.serial = self.serial.wrapping_add(1);
        self.pending = true;
        Ok(Receipt {
            before,
            charge,
            serial: self.serial,
        })
    }
    pub fn settle(
        &mut self,
        s: &impl Store,
        r: Receipt,
        dollars: Option<f64>,
        credits: Option<f64>,
    ) -> Result<()> {
        if !self.pending || self.serial != r.serial {
            return Err("invalid_receipt");
        }
        self.pending = false;
        if dollars.is_none() && credits.is_none() {
            return Ok(());
        }
        let mut settled = r.before;
        settled.bill(
            r.charge.abacus,
            r.charge.dollars,
            dollars.unwrap_or(-1.),
            credits.unwrap_or(-1.),
        );
        self.write(s, settled)
    }
    pub fn json(&self, now: i64) -> Value {
        let p = self.plan;
        let (s, stop, reset) = self.view(
            now,
            Charge {
                abacus: p.abacus,
                dollars: 0.,
            },
        );
        let mut v = json!({"rust_ok":self.core_ok,"reason":message(stop),"monthly_usd":s.usd,"limit_usd":p.dollars});
        if p.abacus {
            let credit = |c: u32| c as f64 / 100.;
            let w = credit(p.weekly());
            v.as_object_mut().unwrap().extend(json!({"reserve":credit(HOLD),"week":s.week,"week_used":credit(s.weekly),"week_limit":w,
                    "month_used":credit(s.monthly),"month_limit":w*4.,"week_held":credit(s.held),"next_reset":reset,
                    "chat_model":p.chat,"stt_model":p.stt}).as_object().unwrap().clone())
        }
        v
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::test_store::Fake;
    const PLAN: Plan = Plan {
        credits: 20000,
        day: 1,
        minute: 828,
        dollars: 10.,
        chat: "DeepSeek",
        stt: "Flash Lite",
        abacus: true,
    };
    const TIME: i64 = 1798778880;
    const FEE: Charge = Charge {
        abacus: true,
        dollars: 0.02,
    };
    #[test]
    fn reboot_preserves_unknown_and_settles_known_once() {
        let s = Fake::default();
        let mut l = Ledger::load(&s, PLAN);
        assert!(l.reserve(&s, 0, FEE).is_err());
        let _unsettled = l.reserve(&s, TIME, FEE).unwrap();
        assert!(l.reserve(&s, TIME, FEE).is_err());
        let mut l = Ledger::load(&s, PLAN);
        assert_eq!(l.json(TIME)["week_held"], 40.);
        let r = l.reserve(&s, TIME, FEE).unwrap();
        l.settle(&s, r, Some(0.00001), Some(0.09)).unwrap();
        assert_eq!(decode(&s.blob(KEY).unwrap().unwrap()).unwrap().weekly, 4009);
        assert_eq!(l.json(TIME)["month_limit"], 16000.);
        assert_eq!(l.json(TIME + 604800)["week_used"], 0.);
        assert_eq!(l.json(TIME + 604800)["month_used"], 40.09);
    }
    #[test]
    fn no_free_reset_on_corruption_or_failed_commit() {
        let s = Fake::default();
        s.put(KEY, &[0; 31]).unwrap();
        assert!(Ledger::load(&s, PLAN).reserve(&s, TIME, FEE).is_err());
        let s = Fake::default();
        let mut l = Ledger::load(&s, PLAN);
        let r = l.reserve(&s, TIME, FEE).unwrap();
        s.fail.set(true);
        assert!(l.settle(&s, r, Some(0.), Some(0.1)).is_err());
        s.fail.set(false);
        assert!(l.reserve(&s, TIME, FEE).is_err());
        assert_eq!(Ledger::load(&s, PLAN).json(TIME)["week_used"], 40.);
    }
    #[test]
    fn four_caps_even_for_long_month() {
        let s = Fake::default();
        let mut l = Ledger::load(&s, PLAN);
        for week in 0..4 {
            let t = TIME + week * 604800;
            for _ in 0..100 {
                let r = l.reserve(&s, t, FEE).unwrap();
                l.settle(&s, r, None, None).unwrap()
            }
            assert!(l.reserve(&s, t, FEE).is_err());
        }
        assert!(l.reserve(&s, TIME + 30 * 86400, FEE).is_err());
        assert!(l.reserve(&s, TIME + 31 * 86400, FEE).is_ok());
    }
}
