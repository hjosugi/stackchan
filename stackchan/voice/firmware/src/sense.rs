//! Debouncing and reconnection policy shared by local and remote actions.
#![forbid(unsafe_code)]
use crate::{settings::Behavior, Result};
use alloc::collections::VecDeque;
use core::sync::atomic::{AtomicI32, Ordering};
use serde_json::{json, Value};

pub const HEAD: u8 = 0x68;
pub const IMU: u8 = 0x69;
pub const LIGHT: u8 = 0x23;
const ADDRESSES: [u8; 3] = [HEAD, IMU, LIGHT];

/// Keep the last failed transaction per sensor until the next USB heartbeat.
/// Each code stands alone. Sampling never waits for the console or a lock.
#[derive(Default)]
pub struct BusFaults([AtomicI32; ADDRESSES.len()]);
impl BusFaults {
    pub const fn new() -> Self {
        Self([const { AtomicI32::new(0) }; ADDRESSES.len()])
    }

    pub fn record(&self, addr: u8, code: i32) {
        if code != 0 {
            if let Some(i) = ADDRESSES.iter().position(|&a| a == addr) {
                self.0[i].store(code, Ordering::Relaxed);
            }
        }
    }

    pub fn drain(&self, mut emit: impl FnMut(u8, i32)) {
        for (addr, slot) in ADDRESSES.into_iter().zip(&self.0) {
            let code = slot.swap(0, Ordering::Relaxed);
            if code != 0 {
                emit(addr, code);
            }
        }
    }
}

#[derive(Default, Clone, Copy)]
enum Link {
    #[default]
    Offline,
    Online,
    Recheck,
}

/// Report a lost sample immediately so no stale gesture survives. For an
/// established sensor, check its configuration once on the next normal tick
/// before falling back to infrequent full initialization.
#[derive(Default)]
pub struct Probe {
    link: Link,
    last: Option<u32>,
}
impl Probe {
    pub fn poll<T>(
        &mut self,
        now: u32,
        interval: u32,
        init: impl FnOnce() -> crate::Result<()>,
        configured: impl FnOnce() -> bool,
        read: impl FnOnce() -> crate::Result<T>,
    ) -> Option<Option<T>> {
        let wait = if matches!(self.link, Link::Offline) {
            5000
        } else {
            interval
        };
        if self.last.is_some_and(|at| elapsed(now, at) < wait) {
            return None;
        }
        self.last = Some(now);
        let ready = match self.link {
            Link::Offline => init().is_ok(),
            Link::Online => true,
            Link::Recheck => configured(),
        };
        let data = ready.then(read).and_then(Result::ok);
        self.link = match (data.is_some(), self.link) {
            (true, _) => Link::Online,
            (false, Link::Online) => Link::Recheck,
            (false, _) => Link::Offline,
        };
        Some(data)
    }
}

pub const KEYS: [&str; 7] = [
    "head_tap",
    "head_stroke",
    "head_hold",
    "shake",
    "hand_over",
    "room_dark",
    "room_bright",
];
pub const LABELS: [&str; 7] = [
    "頭をタッチ",
    "頭をなでる",
    "頭を長くさわる",
    "ゆらす",
    "顔に手をかざす",
    "部屋が暗くなる",
    "部屋が明るくなる",
];
pub const ACTIONS: [&str; 7] = [
    "なにもしない",
    "起きて聞く",
    "起きる",
    "よろこぶ",
    "おどろく",
    "眠る",
    "ことばで返す",
];
fn group(i: usize) -> usize {
    match i {
        0..=2 => 0,
        3 => 1,
        _ => 2,
    }
}
fn elapsed(t: u32, then: u32) -> u32 {
    crate::elapsed(t, then)
}

/// A touchscreen that came up pressed has no trustworthy start point. A
/// dropped I2C read in the middle of a tap also requires a fresh release.
#[derive(Default)]
pub struct TouchGate(bool);
impl TouchGate {
    pub fn read(&mut self, sample: Result<Option<(u16, u16)>>) -> Result<Option<(u16, u16)>> {
        match sample {
            Ok(None) => {
                self.0 = true;
                Ok(None)
            }
            Ok(Some(point @ (0..=319, 0..=239))) if self.0 => Ok(Some(point)),
            _ => {
                self.0 = false;
                Err("touch_unavailable")
            }
        }
    }
}

#[derive(Default)]
struct Head {
    start: Option<u32>,
    touch: u32,
    on: [bool; 3],
    seen: [Option<u32>; 3],
    held: bool,
    stroked: bool,
    last_stroke: Option<u32>,
    armed: bool,
}
impl Head {
    fn update(&mut self, z: [u8; 3], now: u32) -> Option<usize> {
        if z == [0; 3] {
            self.armed = true;
            if let Some(start) = self.start {
                if elapsed(now, self.touch) >= 80 {
                    self.start = None;
                    if !self.held && !self.stroked && elapsed(self.touch, start) >= 10 {
                        return Some(0);
                    }
                }
            }
            self.on = [false; 3];
            return None;
        }
        // A sensor plugged in while already pressed must first see release.
        if !self.armed {
            return None;
        }
        if self.start.is_none() {
            self.start = Some(now);
            self.held = false;
            self.stroked = false;
            self.seen = [None; 3];
        }
        self.touch = now;
        let mut event = None;
        for (i, zone) in z.iter().enumerate() {
            let on = *zone != 0;
            if on && !self.on[i] {
                if i != 1 {
                    if let (Some(other), Some(mid)) = (self.seen[2 - i], self.seen[1]) {
                        let span = elapsed(now, other);
                        if (100..=1000).contains(&span)
                            && (1..=span).contains(&elapsed(now, mid))
                            && self
                                .last_stroke
                                .is_none_or(|last| elapsed(now, last) >= 600)
                        {
                            self.last_stroke = Some(now);
                            self.stroked = true;
                            event = Some(1)
                        }
                    }
                }
                self.seen[i] = Some(now)
            }
            self.on[i] = on
        }
        if !self.held && !self.stroked && elapsed(now, self.start.unwrap()) >= 1500 {
            self.held = true;
            return Some(2);
        }
        event
    }
}

#[derive(Default)]
struct Shake {
    high: bool,
    peaks: u8,
    first: u32,
    last: Option<u32>,
}
impl Shake {
    fn update(&mut self, g: f32, t: u32) -> bool {
        let delta = (g - 1.).abs();
        if self.high {
            self.high = delta > 0.35;
            return false;
        }
        if delta < 0.7 {
            return false;
        }
        self.high = true;
        if self.peaks == 0 || elapsed(t, self.first) > 1500 {
            self.peaks = 0;
            self.first = t
        }
        self.peaks += 1;
        if self.peaks < 3 {
            return false;
        }
        self.peaks = 0;
        if self.last.is_some_and(|last| elapsed(t, last) < 3000) {
            return false;
        }
        self.last = Some(t);
        true
    }
}

pub fn lux(ch0: u16, ch1: u16) -> f32 {
    let (a, b) = (f32::from(ch0), f32::from(ch1));
    if a + b == 0. {
        return 0.;
    }
    let r = b / (a + b);
    (if r < 0.45 {
        1.7743 * a + 1.1059 * b
    } else if r < 0.64 {
        (4.2785 * a - 1.9548 * b).max(0.)
    } else if r < 0.85 {
        0.5926 * a + 0.1185 * b
    } else {
        0.
    }) / 8.
}
#[derive(Default)]
struct Light {
    base: f32,
    near: Option<u32>,
    rising: bool,
    last: Option<u32>,
    bright: Option<bool>,
    candidate: Option<u32>,
}
impl Light {
    fn update(&mut self, raw: u16, lux: f32, t: u32) -> (bool, Option<usize>) {
        let mut hand = false;
        let v = f32::from(raw);
        let Some(bright) = self.bright else {
            self.base = v;
            self.bright = Some(lux >= 2.);
            return (false, None);
        };
        if let Some(since) = self.near {
            if v <= self.base + 40. {
                self.near = None
            } else if elapsed(t, since) >= 10000 {
                self.near = None;
                self.base = v
            }
        } else if v >= self.base + 80. {
            if self.rising {
                self.rising = false;
                self.near = Some(t);
                if self.last.is_none_or(|last| elapsed(t, last) >= 2000) {
                    hand = true;
                    self.last = Some(t)
                }
            } else {
                self.rising = true
            }
        } else {
            self.rising = false;
            self.base += (v - self.base) * 0.05
        }
        if (bright && lux <= 1.) || (!bright && lux >= 3.) {
            let start = *self.candidate.get_or_insert(t);
            if elapsed(t, start) >= if bright { 10000 } else { 3000 } {
                self.bright = Some(!bright);
                self.candidate = None;
                return (hand, Some(if bright { 5 } else { 6 }));
            }
        } else {
            self.candidate = None
        }
        (hand, None)
    }
}

#[derive(Default)]
pub struct Readings {
    pub ready: [bool; 3],
    head: u8,
    reads: u32,
    errors: [u32; 3],
    g: f32,
    prox: u16,
    lux: f32,
}
#[derive(Clone, Copy)]
struct Event {
    index: usize,
    at: u32,
    test: bool,
}
#[derive(Default)]
pub struct Sensors {
    pub values: Readings,
    head: Head,
    shake: Shake,
    light: Light,
    attach: [Option<u32>; 3],
    queue: VecDeque<Event>,
    counts: [u32; 7],
    last: Option<(usize, u16, u32, u32)>,
    fired: [Option<u32>; 7],
    action: [Option<u32>; 7],
}
impl Sensors {
    fn zones(&self) -> [u8; 3] {
        let b = self.values.head;
        [(b >> 4) & 3, (b >> 2) & 3, b & 3]
    }
    pub fn available(&self, i: usize) -> bool {
        i < 7 && self.values.ready[group(i)]
    }
    fn armed(&mut self, idx: usize, ok: bool, t: u32) -> bool {
        self.values.ready[idx] = ok;
        if !ok {
            self.values.errors[idx] = self.values.errors[idx].saturating_add(1);
            self.attach[idx] = None;
            self.queue.retain(|item| group(item.index) != idx);
            return false;
        }
        elapsed(t, *self.attach[idx].get_or_insert(t)) >= 1000
    }
    fn emit(&mut self, i: usize, t: u32) {
        if i >= 5 {
            // Only the current lighting state matters after a long reply.
            self.queue.retain(|event| event.index < 5);
        }
        if self.queue.len() < 8 {
            self.queue.push_back(Event {
                index: i,
                at: t,
                test: false,
            })
        }
    }
    pub fn head(&mut self, v: Option<u8>, t: u32) {
        self.values.head = v.unwrap_or_default();
        if v.is_some() {
            self.values.reads = self.values.reads.saturating_add(1)
        }
        if !self.armed(0, v.is_some(), t) {
            self.head = Head::default();
            return;
        }
        if let Some(i) = self.head.update(self.zones(), t) {
            self.emit(i, t)
        }
    }
    pub fn accel(&mut self, v: Option<f32>, t: u32) {
        self.values.g = v.unwrap_or_default();
        if !self.armed(1, v.is_some(), t) {
            self.shake = Shake::default();
            return;
        }
        if self.shake.update(self.values.g, t) {
            self.emit(3, t)
        }
    }
    pub fn light(&mut self, v: Option<(u16, f32)>, t: u32) {
        (self.values.prox, self.values.lux) = v.unwrap_or_default();
        if !self.armed(2, v.is_some(), t) {
            self.light = Light::default();
            return;
        }
        let (near, change) = self.light.update(self.values.prox, self.values.lux, t);
        if near {
            self.emit(4, t)
        }
        if let Some(i) = change {
            self.emit(i, t)
        }
    }
    pub fn test(&mut self, key: &str, t: u32) -> Result<()> {
        let i = KEYS.iter().position(|&k| k == key).ok_or("invalid_event")?;
        if !self.available(i) {
            return Err("sensor_unavailable");
        }
        if self.queue.len() >= 8 {
            return Err("busy");
        }
        self.queue.push_back(Event {
            index: i,
            at: t,
            test: true,
        });
        Ok(())
    }
    pub fn next(&mut self, b: Behavior, t: u32, menu: bool, busy: bool) -> Option<(usize, u16)> {
        if menu {
            self.queue.clear();
            // A press that started in a menu cannot start a recording once
            // the menu is closed. Ignore a held finger until release.
            self.head = Head::default();
            self.shake = Shake::default();
            return None;
        }
        // Purge the entire queue, including events behind a delayed gesture.
        // Otherwise it could start a recording once that gesture is handled.
        if busy {
            self.queue.retain(|e| b.action(e.index) != 1);
        }
        while let Some(e) = self.queue.front().copied() {
            let i = e.index;
            let a = b.action(i);
            if !self.available(i) || ((i < 5 || e.test || a == 1) && elapsed(t, e.at) > 5000) {
                self.queue.pop_front();
                continue;
            }
            if busy && !(i <= 2 && a == 2) {
                return None;
            }
            self.queue.pop_front();
            let gap = if a == 6 { 15000 } else { 1500 };
            if !e.test
                && [self.fired[i], self.action[a as usize]]
                    .into_iter()
                    .flatten()
                    .any(|last| elapsed(t, last) < gap)
            {
                continue;
            }
            self.counts[i] = self.counts[i].saturating_add(1);
            self.last = Some((i, a, t, elapsed(t, e.at)));
            if a == 0 {
                continue;
            }
            self.fired[i] = Some(t);
            self.action[a as usize] = Some(t);
            return Some((i, a));
        }
        None
    }
    pub fn json(&self, t: u32) -> Value {
        let v = &self.values;
        let (key, a, age, delay) = self
            .last
            .map(|(i, a, at, d)| (KEYS[i], a, elapsed(t, at), d))
            .unwrap_or_default();
        json!({"head_ready":v.ready[0],"imu_ready":v.ready[1],"light_ready":v.ready[2],"head":self.zones(),
          "head_raw":v.head,"head_reads":v.reads,"head_errors":v.errors[0],"imu_errors":v.errors[1],"light_errors":v.errors[2],
          "accel_g":libm::roundf(v.g*100.) as f64/100.,
          "proximity":v.prox,"lux":libm::roundf(v.lux*10.) as f64/10.,"last_event":key,"last_action":a,
          "last_event_age_ms":age,"last_delay_ms":delay,"event_counts":self.counts})
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn bus_faults_stay_independent_and_are_reported_once() {
        let faults = BusFaults::new();
        faults.record(HEAD, -1);
        faults.record(IMU, -1);
        faults.record(0x34, 42);
        faults.record(HEAD, 263);
        faults.record(HEAD, 0);
        let mut out = alloc::vec::Vec::new();
        faults.drain(|addr, code| {
            out.push((addr, code));
            if addr == HEAD {
                faults.record(HEAD, 259);
            }
        });
        assert_eq!(out, [(HEAD, 263), (IMU, -1)]);
        out.clear();
        faults.record(LIGHT, 258);
        faults.drain(|addr, code| out.push((addr, code)));
        assert_eq!(out, [(HEAD, 259), (LIGHT, 258)]);
        faults.drain(|_, _| panic!("duplicate bus fault"));
    }

    #[test]
    fn recovering_touch_controller_cannot_confirm_a_pending_action() {
        let mut gate = TouchGate::default();
        let press = Ok(Some((100, 110)));
        for bad in [Err("no_ack"), Ok(Some((320, 3))), Ok(Some((10, 240)))] {
            assert!(gate.read(press).is_err());
            assert_eq!(gate.read(Ok(None)), Ok(None));
            assert_eq!(gate.read(press), press);
            assert!(gate.read(bad).is_err());
        }
        assert!(gate.read(press).is_err());
    }
    #[test]
    fn menu_held_touch_and_delayed_light_cannot_record() {
        let mut s = Sensors::default();
        let mut b = Behavior::default();
        b.actions[2] = 1;
        b.actions[5] = 1;
        for (t, v) in [(0, 0), (1000, 0), (1050, 1)] {
            s.head(Some(v), t);
        }
        s.next(b, 1100, true, false);
        for (t, v) in [(2700, 1), (2900, 0)] {
            s.head(Some(v), t);
        }
        assert!(s.next(b, 2910, false, false).is_none());
        s.light(Some((100, 12.)), 3000);
        s.emit(5, 4000);
        assert!(s.next(b, 9200, false, false).is_none());
        b.actions[5] = 5;
        b.actions[6] = 2;
        s.emit(5, 10000);
        s.emit(6, 14000);
        assert_eq!(s.next(b, 14010, false, false), Some((6, 2)));
        assert!(s.next(b, 14020, false, false).is_none());
    }
    #[test]
    fn absent_sensor_retries_are_isolated_across_time_wrap() {
        let mut head = Probe::default();
        let mut accel = Probe::default();
        let start = u32::MAX - 1200;
        assert_eq!(
            head.poll(start, 20, || Err("offline"), || panic!(), || panic!()),
            Some(None::<u8>)
        );
        assert_eq!(
            accel.poll(start, 20, || Ok(()), || panic!(), || Ok(9)),
            Some(Some(9))
        );
        for delta in (20..5000).step_by(20) {
            let t = start.wrapping_add(delta);
            assert_eq!(
                head.poll(t, 20, || panic!(), || panic!(), || panic!()),
                None::<Option<u8>>
            );
            assert_eq!(
                accel.poll(t, 20, || panic!(), || panic!(), || Ok(9)),
                Some(Some(9))
            );
        }
        assert_eq!(
            head.poll(
                start.wrapping_add(5000),
                20,
                || Ok(()),
                || panic!(),
                || Ok(1)
            ),
            Some(Some(1))
        );
        assert_eq!(
            head.poll(
                start.wrapping_add(5020),
                20,
                || panic!(),
                || panic!(),
                || Err("nack")
            ),
            Some(None::<u8>)
        );
        assert_eq!(
            head.poll(
                start.wrapping_add(5040),
                20,
                || panic!(),
                || false,
                || panic!()
            ),
            Some(None::<u8>)
        );
        assert_eq!(
            head.poll(
                start.wrapping_add(10039),
                20,
                || panic!(),
                || panic!(),
                || panic!()
            ),
            None::<Option<u8>>
        );
        assert_eq!(
            head.poll(
                start.wrapping_add(10040),
                20,
                || Ok(()),
                || panic!(),
                || Ok(1)
            ),
            Some(Some(1))
        );
    }
    #[test]
    fn single_bus_error_recovers_without_reinitializing_or_replaying_a_touch() {
        let mut sensor = Sensors::default();
        let mut probe = Probe::default();
        let mut b = Behavior::default();
        b.actions[0] = 1;
        for t in (0..=3600).step_by(20) {
            let level = if (1200..=2400).contains(&t) { 16 } else { 0 };
            let sample = probe
                .poll(
                    t,
                    20,
                    || {
                        assert_eq!(t, 0);
                        Ok(())
                    },
                    || {
                        assert_eq!(t, 1320);
                        true
                    },
                    || if t == 1300 { Err("nack") } else { Ok(level) },
                )
                .unwrap();
            sensor.head(sample, t);
            assert_eq!(sensor.available(0), t != 1300);
            assert!(sensor.next(b, t, false, false).is_none());
        }
        assert_eq!(sensor.values.errors, [1, 0, 0]);
        for (t, level) in [(3620, 16), (3640, 16), (3660, 0), (3760, 0)] {
            sensor.head(Some(level), t);
        }
        assert_eq!(sensor.next(b, 3760, false, false), Some((0, 1)));
    }
    #[test]
    fn diagnostic_counters_fit_a_single_ble_read_even_after_saturation() {
        let mut sensors = Sensors::default();
        sensors.head(None, 10);
        sensors.accel(None, 10);
        sensors.light(None, 10);
        assert_eq!(sensors.values.errors, [1, 1, 1]);
        sensors.values.errors = [u32::MAX; 3];
        sensors.values.reads = u32::MAX;
        sensors.counts = [u32::MAX; 7];
        sensors.last = Some((6, 6, 0, u32::MAX));
        sensors.values.g = 6.93;
        sensors.values.prox = 2047;
        sensors.values.lux = 123456.7;
        sensors.values.head = 255;
        let packet = crate::wire::reply(u32::MAX, Ok(sensors.json(u32::MAX)));
        let v: Value = serde_json::from_slice(&packet).unwrap();
        assert_eq!(v["ok"], true);
        for field in ["head_errors", "imu_errors", "light_errors"] {
            assert_eq!(v[field], u32::MAX);
        }
        assert_eq!(v["event_counts"].as_array().unwrap().len(), 7);
        assert!(packet.len() <= crate::wire::MAX);
    }

    #[test]
    fn disconnect_clears_half_a_shake_and_pending_recordings() {
        let mut s = Sensors::default();
        let b = Behavior::default();
        for t in [0, 1100, 1200] {
            s.accel(Some(2.), t);
            s.accel(Some(1.), t + 20);
        }
        s.accel(None, 1300);
        s.accel(Some(1.), 1320);
        s.accel(Some(2.), 2350);
        assert!(s.next(b, 2360, false, false).is_none());
        s.head(Some(0), 2400);
        s.head(Some(0), 3410);
        s.test("shake", 3500).unwrap();
        s.test("head_tap", 3501).unwrap();
        assert!(s.next(b, 3510, false, true).is_none());
        assert_eq!(s.next(b, 3520, false, false), Some((3, 4)));
        assert!(s.next(b, 3540, false, false).is_none());
        s.test("head_tap", 3600).unwrap();
        s.head(None, 3610);
        s.head(Some(0), 3620);
        assert!(s.next(b, 3630, false, false).is_none());
    }
    #[test]
    fn attach_pressed_disconnect_mid_touch_and_replug() {
        let mut s = Sensors::default();
        let b = Behavior::default();
        for t in [0, 1100, 3100] {
            s.head(Some(1), t)
        }
        s.head(Some(0), 3200);
        assert_eq!(s.next(b, 3300, false, false), None);
        s.head(Some(1), 3400);
        s.head(Some(1), 3460);
        s.head(None, 3480);
        assert!(s.test("head_tap", 3500).is_err());
        for t in [3600, 4700] {
            s.head(Some(0), t)
        }
        assert_eq!(s.next(b, 4800, false, false), None);
        for (t, v) in [(5000, 16), (5020, 16), (5120, 0)] {
            s.head(Some(v), t)
        }
        assert_eq!(s.next(b, 5121, false, false), Some((0, 1)));
    }
    #[test]
    fn gestures_and_debounce() {
        let mut s = Sensors::default();
        let b = Behavior::default();
        for (t, v) in [
            (0, 0),
            (1000, 0),
            (1100, 1),
            (1200, 4),
            (1300, 16),
            (1390, 0),
        ] {
            s.head(Some(v), t)
        }
        assert_eq!(s.next(b, 1400, false, false), Some((1, 3)));
        assert_eq!(s.next(b, 1410, false, false), None);
        s.head(Some(1), 2000);
        s.head(Some(1), 3500);
        assert_eq!(s.next(b, 3500, false, false), Some((2, 3)));
        for t in [0, 1100, 1200, 1300] {
            s.accel(Some(2.), t);
            s.accel(Some(1.), t + 20)
        }
        assert_eq!(s.next(b, 1301, false, false), Some((3, 4)));
    }
    #[test]
    fn light_needs_stable_baseline_and_edges() {
        let mut s = Sensors::default();
        let mut b = Behavior::default();
        b.actions[5] = 5;
        b.actions[6] = 2;
        s.light(Some((10, 5.)), 0);
        s.light(Some((10, 5.)), 1100);
        s.light(Some((100, 5.)), 1200);
        s.light(None, 1300);
        for t in [1400, 2500, 2600, 2700] {
            s.light(Some((120, 0.)), t)
        }
        assert_eq!(s.next(b, 2700, false, false), None);
        for t in [3000, 5999] {
            s.light(Some((120, 4.)), t);
            assert_eq!(s.next(b, t, false, false), None)
        }
        s.light(Some((120, 4.)), 6000);
        assert_eq!(s.next(b, 6000, false, false), Some((6, 2)));
        for t in [8200, 8300] {
            s.light(Some((240, 0.)), t)
        }
        assert_eq!(s.next(b, 8300, false, false), Some((4, 2)));
        s.light(Some((240, 0.)), 18200);
        assert_eq!(s.next(b, 18200, false, false), Some((5, 5)));
    }
    #[test]
    fn menu_and_timeout_block_stale_actions() {
        let mut s = Sensors::default();
        for t in [u32::MAX - 1200, u32::MAX - 120] {
            s.head(Some(0), t)
        }
        for (t, v) in [(20, 1), (40, 1), (130, 0)] {
            s.head(Some(v), t)
        }
        let b = Behavior::default();
        assert!(s.next(b, 180, false, true).is_none());
        assert!(s.next(b, 220, false, false).is_none());
        assert!(s.next(b, 5300, false, false).is_none());
        s.test("head_tap", 5500).unwrap();
        assert_eq!(s.next(b, 5500, true, false), None);
        assert_eq!(s.next(b, 5550, false, false), None);
    }
}
