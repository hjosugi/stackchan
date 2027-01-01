//! Local spend guard. Credit amounts are hundredths of a credit.
#![forbid(unsafe_code)]

const DAY: u32 = 86_400;
const WEEK: u32 = 7 * DAY;
const JST: u32 = 9 * 3600;
pub const HOLD: u32 = 40 * 100;

#[derive(Clone, Copy, Default)]
#[repr(C)]
pub struct Period {
    pub month: u32,
    pub cycle: u32,
    pub week: u32,
    pub next_reset: u32,
}

fn days_in_month(year: u32, month: u32) -> u32 {
    match month {
        2 if year.is_multiple_of(4) && (!year.is_multiple_of(100) || year.is_multiple_of(400)) => {
            29
        }
        2 => 28,
        4 | 6 | 9 | 11 => 30,
        _ => 31,
    }
}

pub fn period(now: i64, day: u32, minute: u32) -> Option<Period> {
    // 2024-01-01 UTC through the end of 2099 JST. A missing NTP clock must not grant a new allowance.
    const EPOCH: u32 = 1_704_067_200;
    if !(i64::from(EPOCH)..i64::from(4_102_444_800u32 - JST)).contains(&now)
        || !(1..=31).contains(&day)
        || minute >= 1440
    {
        return None;
    }
    let now = now as u32;
    let mut first = EPOCH - JST;
    let mut year = 2024;
    let mut month = 1;
    loop {
        let next = first + days_in_month(year, month) * DAY;
        if now < next {
            break;
        }
        first = next;
        (year, month) = if month == 12 {
            (year + 1, 1)
        } else {
            (year, month + 1)
        };
    }
    let renewal = |start: u32, y, m| start + (day.min(days_in_month(y, m)) - 1) * DAY + minute * 60;
    let current = renewal(first, year, month);
    let (cycle, start, end) = if now < current {
        let (y, m) = if month == 1 {
            (year - 1, 12)
        } else {
            (year, month - 1)
        };
        (
            y * 100 + m,
            renewal(first - days_in_month(y, m) * DAY, y, m),
            current,
        )
    } else {
        let (y, m) = if month == 12 {
            (year + 1, 1)
        } else {
            (year, month + 1)
        };
        (
            year * 100 + month,
            current,
            renewal(first + days_in_month(year, month) * DAY, y, m),
        )
    };
    // No fifth allowance for days 29–31. The last window runs up to renewal.
    let week = ((now - start) / WEEK + 1).min(4);
    Some(Period {
        month: year * 100 + month,
        cycle,
        week,
        next_reset: if week < 4 { start + week * WEEK } else { end },
    })
}

#[repr(u8)]
#[derive(Debug, PartialEq)]
pub enum Stop {
    None,
    Clock,
    Storage,
    Dollars,
    Week,
    Month,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct State {
    pub usd: f64,
    pub month: u32,
    pub cycle: u32,
    pub week: u32,
    pub weekly: u32,
    pub monthly: u32,
    pub held: u32,
}

fn month_valid(ym: u32) -> bool {
    (2020..=2099).contains(&(ym / 100)) && (1..=12).contains(&(ym % 100))
}

pub fn centi_credits(credits: f64) -> u32 {
    if !credits.is_finite() || credits < 0.0 {
        return HOLD;
    }
    // Round up fractional hundredths, allowing only conversion noise on decimal input.
    let scaled = credits * 100.0;
    let whole = scaled as u32;
    whole
        .saturating_add(u32::from(scaled > f64::from(whole) + 1e-8))
        .max(1)
}

impl State {
    pub fn valid(&self) -> bool {
        self.usd.is_finite()
            && self.usd >= 0.0
            && (self.month == 0 || month_valid(self.month))
            && self.held <= self.weekly
            && self.weekly <= self.monthly
            && if self.cycle == 0 {
                self.week == 0 && self.monthly == 0
            } else {
                month_valid(self.cycle) && self.cycle <= self.month && (1..=4).contains(&self.week)
            }
    }

    pub fn advance(&mut self, p: Period) -> Stop {
        if !self.valid() {
            return Stop::Storage;
        }
        if !month_valid(p.month)
            || !month_valid(p.cycle)
            || !(1..=4).contains(&p.week)
            || p.cycle > p.month
            || p.month < self.month
            || p.cycle < self.cycle
            || (p.cycle == self.cycle && p.week < self.week)
        {
            return Stop::Clock;
        }
        if self.month != p.month {
            self.usd = 0.0;
        }
        if self.cycle != p.cycle {
            self.monthly = 0;
        }
        if self.cycle != p.cycle || self.week != p.week {
            self.weekly = 0;
            self.held = 0;
        }
        self.month = p.month;
        self.cycle = p.cycle;
        self.week = p.week;
        Stop::None
    }

    pub fn check(&self, weekly: u32, monthly_usd: f64, abacus: bool, usd_hold: f64) -> Stop {
        if !self.valid() {
            return Stop::Storage;
        }
        if !usd_hold.is_finite()
            || usd_hold < 0.0
            || !monthly_usd.is_finite()
            || self.usd >= monthly_usd
            || self.usd + usd_hold > monthly_usd
        {
            return Stop::Dollars;
        }
        if abacus {
            if weekly.saturating_mul(4).saturating_sub(self.monthly) < HOLD {
                return Stop::Month;
            }
            if weekly.saturating_sub(self.weekly) < HOLD {
                return Stop::Week;
            }
        }
        Stop::None
    }

    // Both the pre-send hold and the final settlement start at the same snapshot.
    pub fn bill(&mut self, abacus: bool, usd_hold: f64, usd: f64, credits: f64) {
        self.usd += if usd.is_finite() && usd >= 0.0 {
            usd
        } else {
            usd_hold
        };
        if abacus {
            let amount = centi_credits(credits);
            self.weekly = self.weekly.saturating_add(amount);
            self.monthly = self.monthly.saturating_add(amount);
            if !credits.is_finite() || credits < 0.0 {
                self.held = self.held.saturating_add(amount);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fractional_and_unavailable_prices() {
        assert_eq!(centi_credits(f64::NAN), HOLD);
        assert_eq!(centi_credits(-1.0), HOLD);
        assert_eq!(centi_credits(f64::INFINITY), HOLD);
        assert_eq!(centi_credits(0.0), 1);
        assert_eq!(centi_credits(0.0001), 1);
        assert_eq!(centi_credits(1.11), 111);
        assert_eq!(centi_credits(1.111), 112);
        assert_eq!(centi_credits(1e20), u32::MAX);
        let mut s = State::default();
        s.bill(true, 0.0, 0.0, 1e20);
        s.bill(true, 0.0, 0.0, 1.0);
        assert_eq!(s.monthly, u32::MAX);
        assert!(!s.valid()); // Corrupt blob with usage and no cycle.
    }
}
