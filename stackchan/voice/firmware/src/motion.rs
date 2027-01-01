//! K151 SCS0009. No EEPROM writes, broadcasts, continuous rotation or arbitrary
//! register access from the wire. A single task owns the UART and power rail.
#![forbid(unsafe_code)]
use crate::Result;
use serde_json::{json, Value};

pub const MAX_ANGLE: u8 = 11;
pub const POSITION: u8 = 56;
const TORQUE: u8 = 40;
const GOAL: u8 = 42;

pub trait Bus {
    /// Return only a checksum-verified reply, with the expected axis ID.
    fn exchange(&mut self, tx: &[u8], rx: &mut [u8]) -> bool;
    fn off(&mut self);
}

fn checksum(data: &[u8]) -> u8 {
    !data.iter().fold(0u8, |n, b| n.wrapping_add(*b))
}
/// Read a contiguous register block or acknowledge a write. SCS packets
/// include five header/status bytes and one checksum byte.
fn exchange(bus: &mut impl Bus, id: u8, reg: u8, write: &[u8], rx: &mut [u8]) -> Option<()> {
    let read = write.is_empty();
    let mut tx = [0u8; 13];
    let n = if read { 1 } else { write.len() };
    let total = n + 7;
    tx[..6].copy_from_slice(&[0xff, 0xff, id, (3 + n) as u8, if read { 2 } else { 3 }, reg]);
    if read {
        tx[6] = (rx.len() - 6) as u8
    } else {
        tx[6..6 + n].copy_from_slice(write)
    }
    tx[total - 1] = checksum(&tx[2..total - 1]);
    let len = rx.len();
    if !bus.exchange(&tx[..total], rx)
        || rx[..5] != [0xff, 0xff, id, (len - 4) as u8, 0]
        || checksum(&rx[2..len - 1]) != rx[len - 1]
    {
        return None;
    }
    Some(())
}

fn send(bus: &mut impl Bus, id: u8, reg: u8, write: &[u8]) -> Option<u16> {
    let mut rx = [0u8; 8];
    let len = if write.is_empty() { 8 } else { 6 };
    exchange(bus, id, reg, write, &mut rx[..len])?;
    Some(if write.is_empty() {
        u16::from_be_bytes([rx[5], rx[6]])
    } else {
        0
    })
}

// K151 firmware/main/hal/hal_servo.cpp and FTServo SCSCL::FeedBack.
// Read registers 56..=70 AT ONCE so position, load and current correspond.
// Load and current use sign-magnitude (bits 10 and 15 respectively).
#[derive(Clone, Copy, Debug, Default, PartialEq)]
struct Feedback {
    raw: u16,
    load: u16,
    current: u16,
}
impl Feedback {
    fn pitch(bus: &mut impl Bus) -> Option<Self> {
        let mut rx = [0u8; 21];
        exchange(bus, 2, POSITION, &[], &mut rx)?;
        let word = |offset: usize| u16::from_be_bytes([rx[5 + offset], rx[6 + offset]]);
        let raw = word(0);
        let load = word(4) & !(1 << 10);
        (raw <= 1000 && load <= 1023).then(|| Self {
            raw,
            load,
            current: word(13) & 0x7fff,
        })
    }
}

#[derive(Clone, Copy, Default)]
struct PitchGuard {
    previous: Feedback,
    direction: i32,
    hits: u8,
}
impl PitchGuard {
    fn stalled(&mut self, target: u16, sample: Feedback) -> bool {
        let delta = i32::from(target) - i32::from(sample.raw);
        let direction = delta.signum();
        if delta.abs() < 8 {
            *self = Self::default();
            return false;
        }
        let previous = self.previous;
        if direction != self.direction || sample.raw.abs_diff(previous.raw) > 1 {
            self.hits = 0;
        } else if sample.current >= 350
            || sample.current.saturating_sub(previous.current) >= 80
            || sample.load >= 650
            || sample.load.saturating_sub(previous.load) >= 150
        {
            self.hits = self.hits.saturating_add(1);
        }
        self.direction = direction;
        self.previous = sample;
        self.hits >= 2
    }
}

fn pair(bus: &mut impl Bus) -> Option<[u16; 2]> {
    for _ in 0..2 {
        if let (Some(y @ 0..=1000), Some(p @ 0..=1000)) =
            (send(bus, 1, POSITION, &[]), send(bus, 2, POSITION, &[]))
        {
            return Some([y, p]);
        }
    }
    None
}
fn torque(bus: &mut impl Bus, axes: [bool; 2], on: bool) -> bool {
    // Always try both on shutdown, even if the first one failed.
    let a = !axes[0] || send(bus, 1, TORQUE, &[on as u8]).is_some();
    let b = !axes[1] || send(bus, 2, TORQUE, &[on as u8]).is_some();
    a && b
}
#[derive(Clone, Copy)]
pub struct Motion {
    pub ready: bool,
    pub active: bool,
    pub reason: &'static str,
    pub measured: [f32; 2],
    goal: [f32; 2],
    axes: [bool; 2],
    current: [f32; 2],
    speed: f32,
    zero: [i32; 2],
    touched: u32,
    read_time: u32,
    pitch_guard: PitchGuard,
    // A stopped servo still has holding torque. Keep its last acknowledged
    // target independently of a later command to just the yaw axis.
    held_pitch: Option<u16>,
    started: u32,
    autonomous: bool,
    tracking: bool,
    stop: bool,
}
impl Motion {
    pub fn new() -> Self {
        Self {
            ready: false,
            active: false,
            reason: "not_installed",
            measured: [0.; 2],
            goal: [0.; 2],
            axes: [true; 2],
            current: [0.; 2],
            speed: 25.,
            zero: [0; 2],
            touched: 0,
            read_time: 0,
            pitch_guard: PitchGuard::default(),
            held_pitch: None,
            started: 0,
            autonomous: false,
            tracking: false,
            stop: false,
        }
    }
    fn fail(&mut self, b: &mut impl Bus, reason: &'static str) {
        self.ready = false;
        self.active = false;
        self.tracking = false;
        self.held_pitch = None;
        self.reason = reason;
        b.off();
    }
    pub fn init(&mut self, b: &mut impl Bus, zero: [i32; 2], mut wait: impl FnMut()) {
        if !(192..=808).contains(&zero[0]) || !(0..=760).contains(&zero[1]) {
            return self.fail(b, "servo_calibration_invalid");
        }
        self.zero = zero;
        if !torque(b, [true; 2], false) {
            return self.fail(b, "servo_torque_failed");
        }
        if !(0..8).any(|i| {
            if i > 0 {
                wait()
            };
            self.read(b)
        }) {
            return self.fail(b, "servo_feedback_unavailable");
        }
        if !(1..=2).all(|id| matches!(send(b, id, MAX_ANGLE, &[]), Some(1..=1023))) {
            return self.fail(b, "servo_position_mode_required");
        }
        self.ready = true;
        self.reason = "idle";
    }
    fn read(&mut self, b: &mut impl Bus) -> bool {
        if let Some(raw) = pair(b) {
            self.measured =
                core::array::from_fn(|i| (i32::from(raw[i]) - self.zero[i]) as f32 * 0.3125);
            return true;
        }
        false
    }
    fn raw(&self, i: usize, angle: f32) -> u16 {
        (libm::roundf(angle * 3.2 + self.zero[i] as f32) as i32).clamp(0, 1000) as u16
    }
    fn near_home(&self) -> bool {
        (-12.0..=12.0).contains(&self.measured[0]) && (-3.0..=10.0).contains(&self.measured[1])
    }

    /// The previous K151 policy allows small glances only from near center.
    /// Never use a background gesture to drive the neck home.
    pub fn glance(&mut self, seed: u32, now: u32) -> Result<()> {
        let yaw = (seed % 17) as i32 - 8;
        let pitch = (seed / 17) % 7;
        self.request(
            "move",
            &json!({"yaw":yaw,"pitch":pitch,"speed":8}),
            now,
            true,
        )
    }
    fn write(&mut self, b: &mut impl Bus, pos: [f32; 2]) -> bool {
        for (i, angle) in pos.into_iter().enumerate() {
            if !self.axes[i] {
                continue;
            }
            let raw = self.raw(i, angle);
            let [hi, lo] = raw.to_be_bytes();
            if send(b, i as u8 + 1, GOAL, &[hi, lo, 0, 40, 0, 0]).is_none() {
                return false;
            }
            if i == 1 {
                self.held_pitch = Some(raw);
            }
        }
        true
    }
    pub fn request(&mut self, op: &str, data: &Value, now: u32, autonomous: bool) -> Result<()> {
        match op {
            "stop" => {
                self.stop |= self.active;
                self.active = false;
                if self.ready {
                    self.reason = "stopped"
                }
            }
            "heartbeat" => {
                if self.active && !self.autonomous {
                    self.touched = now
                }
            }
            "home" | "move" | "move_axis" => {
                if !self.ready {
                    return Err("servo_unavailable");
                }
                let get = |field: &str, lo: f64, hi: f64| {
                    data[field]
                        .as_f64()
                        .filter(|v| (lo..=hi).contains(v))
                        .map(|v| v as f32)
                        .ok_or("invalid_pose")
                };
                let speed = if data.get("speed").is_none() {
                    25.
                } else {
                    get("speed", 5., 45.)?
                };
                // Keep the existing API. The factory pitch range starts at 3°.
                let mut axes = [true; 2];
                let mut goal = [0., 3.];
                if op != "home" {
                    if op == "move_axis" {
                        axes = ["yaw", "pitch"].map(|key| data.get(key).is_some());
                        if !axes[0] && !axes[1] {
                            return Err("invalid_pose");
                        }
                    }
                    if axes[0] {
                        goal[0] = get("yaw", -60., 60.)?;
                    }
                    if axes[1] {
                        goal[1] = get("pitch", 0., 75.)?.max(3.);
                    }
                }
                if autonomous
                    && (self.active
                        || !self.near_home()
                        || goal[0].abs() > 8.
                        || goal[1] > 6.
                        || speed > 8.)
                {
                    return Err("autonomy_paused");
                }
                if self.stop || (self.active && self.axes != axes) {
                    return Err("busy");
                }
                self.axes = axes;
                self.speed = speed;
                self.goal = goal;
                // Repeated move commands cannot postpone the absolute cutoff.
                if !self.active {
                    self.started = now;
                }
                self.touched = now;
                self.active = true;
                self.stop = false;
                self.autonomous = autonomous;
                self.reason = if autonomous { "autonomous" } else { "moving" };
            }
            _ => return Err("unknown_operation"),
        }
        Ok(())
    }
    pub fn tick(&mut self, b: &mut impl Bus, now: u32, auto_allowed: bool) {
        if !self.ready {
            return;
        }
        if self.active
            && if self.autonomous {
                !auto_allowed || now.wrapping_sub(self.touched) >= 2500
            } else {
                now.wrapping_sub(self.touched) > 900
            }
        {
            self.stop = true;
            self.active = false;
            self.reason = if self.autonomous {
                "autonomy_paused"
            } else {
                "connection_timeout"
            };
        }
        if self.active && now.wrapping_sub(self.started) > 27000 {
            self.active = false;
            self.stop = true;
            self.reason = "motion_timeout"
        }
        let period = if self.active && self.axes[1] { 50 } else { 100 };
        let sample = now.wrapping_sub(self.read_time) >= period
            || self.stop
            || (self.active && !self.tracking);
        if let Some(target) = self.held_pitch.filter(|_| sample) {
            self.read_time = now;
            let Some((yaw, pitch)) = (0..2).find_map(|_| {
                let yaw = send(b, 1, POSITION, &[]).filter(|v| *v <= 1000)?;
                Some((yaw, Feedback::pitch(b)?))
            }) else {
                return self.fail(b, "servo_feedback_lost");
            };
            self.measured = core::array::from_fn(|i| {
                (i32::from([yaw, pitch.raw][i]) - self.zero[i]) as f32 * 0.3125
            });
            if self.pitch_guard.stalled(target, pitch) {
                // A hardware obstruction requires inspection before re-arming.
                // No command, even a queued one, may restart the stalled axis.
                let _ = torque(b, [true; 2], false);
                return self.fail(b, "servo_stalled");
            }
        } else if sample {
            self.read_time = now;
            if !self.read(b) {
                return self.fail(b, "servo_feedback_lost");
            }
        }
        if self.stop {
            self.stop = false;
            if self.tracking && !self.write(b, self.measured) {
                return self.fail(b, "servo_write_failed");
            }
            self.tracking = false;
        }
        if !self.active {
            return;
        }
        if !self.tracking {
            // The user may have moved the unpowered neck since the request.
            if self.autonomous && !self.near_home() {
                self.active = false;
                self.reason = "autonomy_paused";
                return;
            }
            if self.axes[1] {
                self.pitch_guard = PitchGuard::default();
            }
            self.current = self.measured;
            // Preload the current position, never an old goal, before energizing.
            if !self.write(b, self.current) || !torque(b, self.axes, true) {
                return self.fail(b, "servo_write_failed");
            }
            self.tracking = true;
        }
        let step = self.speed * 0.02;
        for i in 0..2 {
            if !self.axes[i] {
                continue;
            }
            let d = self.goal[i] - self.current[i];
            self.current[i] = if d.abs() <= step {
                self.goal[i]
            } else {
                self.current[i] + d.clamp(-step, step)
            };
        }
        if !self.write(b, self.current) {
            return self.fail(b, "servo_write_failed");
        }
        if (0..2).filter(|&i| self.axes[i]).all(|i| {
            self.current[i] == self.goal[i]
                && self
                    .raw(i, self.goal[i])
                    .abs_diff(self.raw(i, self.measured[i]))
                    < 8
        }) {
            self.active = false;
            self.tracking = false;
            self.reason = "at_target"
        }
    }
    pub fn json(self) -> Value {
        json!({"servo_ready":self.ready,"active":self.active,"yaw":self.measured[0],"pitch":self.measured[1],"reason":self.reason})
    }
}
impl Default for Motion {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[derive(Default)]
    struct Fake {
        fault: bool,
        off: bool,
        packets: Vec<Vec<u8>>,
        wheel: bool,
        position: Option<[u16; 2]>,
        blocked: bool,
        drop_block_reply: bool,
    }
    impl Bus for Fake {
        fn off(&mut self) {
            self.off = true
        }
        fn exchange(&mut self, t: &[u8], r: &mut [u8]) -> bool {
            self.packets.push(t.into());
            assert_eq!(checksum(&t[2..t.len() - 1]), t[t.len() - 1]);
            let len = r.len();
            r[..5].copy_from_slice(&[255, 255, t[2], (len - 4) as u8, 0]);
            if t[4] == 2 {
                assert_eq!(usize::from(t[6]), len - 6);
                if len == 21 {
                    assert_eq!((t[2], t[5]), (2, POSITION));
                    if self.drop_block_reply {
                        return false;
                    }
                    if self.blocked {
                        r[9..11].copy_from_slice(&(650u16 | (1 << 10)).to_be_bytes());
                        r[18..20].copy_from_slice(&(356u16 | (1 << 15)).to_be_bytes());
                    }
                }
                let raw: u16 = if t[5] == MAX_ANGLE {
                    if self.wheel {
                        0
                    } else {
                        1000
                    }
                } else {
                    self.position.unwrap_or([460, 620])[usize::from(t[2] - 1)]
                };
                r[5..7].copy_from_slice(&raw.to_be_bytes())
            }
            r[r.len() - 1] = checksum(&r[2..r.len() - 1]) ^ u8::from(self.fault && t[2] == 2);
            true
        }
    }
    #[test]
    fn start_is_stationary_and_no_unbounded_writes() {
        let mut m = Motion::new();
        let mut b = Fake::default();
        m.init(&mut b, [460, 620], || {});
        assert_eq!(m.measured, [0., 0.]);
        assert!(m.ready);
        assert!(!b.packets.iter().any(|p| p[5] == GOAL));
        for v in [
            json!({"yaw":61,"pitch":0}),
            json!({"yaw":1,"pitch":-1}),
            json!({"yaw":1,"pitch":0,"speed":46}),
            json!({"yaw":false,"pitch":0}),
        ] {
            assert!(m.request("move", &v, 0, false).is_err())
        }
        m.request(
            "move",
            &json!({"yaw":60,"pitch":75,"speed":25}),
            u32::MAX - 50,
            false,
        )
        .unwrap();
        m.tick(&mut b, 0, false);
        assert_eq!(m.current, [0.5, 0.5]);
        let goal = b
            .packets
            .iter()
            .rev()
            .find(|p| p[2] == 1 && p[5] == 42)
            .unwrap();
        assert_eq!(&goal[6..12], &[1, 206, 0, 40, 0, 0]);
        m.tick(&mut b, 850, false);
        assert_eq!(m.reason, "connection_timeout");
        b.fault = true;
        m.tick(&mut b, 1000, false);
        assert!(b.off && !m.ready);
    }
    #[test]
    fn glances_stay_near_home_and_never_supersede_manual_input() {
        let mut b = Fake {
            position: Some([460, 630]),
            ..Default::default()
        };
        let mut m = Motion::new();
        m.init(&mut b, [460, 620], || {});
        for seed in 0..(17 * 7) {
            let mut next = m;
            next.glance(seed, 0).unwrap();
            assert!(next.goal[0].abs() <= 8. && (3.0..=6.0).contains(&next.goal[1]));
            assert_eq!(next.speed, 8.);
        }
        let mut manual = m;
        manual.request("home", &json!({}), 10, false).unwrap();
        assert!(manual.glance(20, 30).is_err());
        assert!(manual.active && !manual.autonomous);
        m.glance(0, 1).unwrap();
        b.position = Some([627, 587]);
        m.tick(&mut b, 20, true);
        assert!(!m.active && m.ready);
        assert!(m.glance(4, 40).is_err());
        assert!(b
            .packets
            .iter()
            .all(|p| p[5] != GOAL && !(p[5] == TORQUE && p[6] == 1)));
        m.measured = [12., -3.];
        m.glance(u32::MAX, 60).unwrap();
        m.tick(&mut b, 80, false);
        assert!(!m.active && m.ready && m.held_pitch.is_none());
    }
    #[test]
    fn resting_below_pitch_limit_preloads_the_actual_position_then_approaches_home() {
        let mut b = Fake {
            position: Some([460, 587]),
            ..Default::default()
        };
        let mut m = Motion::new();
        m.init(&mut b, [460, 620], || {});
        assert!(b.packets.iter().all(|p| p[5] != GOAL));
        assert_eq!(m.measured[1], -10.3125);
        assert_eq!(m.held_pitch, None);
        m.request("home", &json!({}), 0, false).unwrap();
        for tick in (0..800).step_by(20) {
            m.tick(&mut b, tick, false);
            b.position = Some([460, m.held_pitch.unwrap()]);
        }
        let raw: Vec<_> = b
            .packets
            .iter()
            .filter(|p| p[2] == 2 && p[5] == GOAL)
            .map(|p| u16::from_be_bytes([p[6], p[7]]))
            .collect();
        assert_eq!(raw[0], 587);
        assert!(raw.windows(2).all(|v| v[1] >= v[0] && v[1] - v[0] <= 2));
        assert_eq!(raw.last(), Some(&630));
        assert!(!m.active && m.ready && !b.off);
    }
    #[test]
    fn overload_protection_continues_while_holding_and_during_yaw_only_moves() {
        for yaw in [false, true] {
            let mut b = Fake {
                position: Some([460, 630]),
                ..Default::default()
            };
            let mut m = Motion::new();
            m.init(&mut b, [460, 620], || {});
            m.request("home", &json!({}), 0, false).unwrap();
            m.tick(&mut b, 20, false);
            assert_eq!(m.reason, "at_target");
            assert_eq!(m.held_pitch, Some(630));
            b.blocked = true;
            b.position = Some([460, 610]);
            if yaw {
                m.request("move_axis", &json!({"yaw":30}), 40, false)
                    .unwrap();
            }
            for tick in (40..=360).step_by(20) {
                m.tick(&mut b, tick, false);
            }
            assert!(b.off && !m.ready && !m.active);
            assert_eq!(m.reason, "servo_stalled");
        }
    }
    #[test]
    fn omitted_axis_is_neither_targeted_nor_energized() {
        for (id, target) in [(1, json!({"yaw":15})), (2, json!({"pitch":20}))] {
            let mut m = Motion::new();
            let mut b = Fake::default();
            m.init(&mut b, [460, 620], || {});
            b.packets.clear();
            assert_eq!(m.request("move", &target, 1, false), Err("invalid_pose"));
            assert_eq!(
                m.request("move_axis", &json!({}), 1, false),
                Err("invalid_pose")
            );
            m.request("move_axis", &target, 1, false).unwrap();
            m.tick(&mut b, 20, false);
            assert_eq!(m.request("home", &json!({}), 21, false), Err("busy"));
            m.request("stop", &json!({}), 22, false).unwrap();
            m.tick(&mut b, 40, false);
            assert!(b.packets.iter().any(|p| p[5] == GOAL));
            assert!(b.packets.iter().filter(|p| p[4] == 3).all(|p| p[2] == id));
        }
    }
    #[test]
    fn pitch_feedback_rejects_bad_checksum_and_decodes_sign_magnitude() {
        let mut b = Fake {
            blocked: true,
            ..Default::default()
        };
        assert_eq!(
            Feedback::pitch(&mut b),
            Some(Feedback {
                raw: 620,
                load: 650,
                current: 356
            })
        );
        b.fault = true;
        assert_eq!(Feedback::pitch(&mut b), None);
    }
    #[test]
    fn stall_requires_two_same_direction_samples_without_progress() {
        let mut guard = PitchGuard::default();
        let mut v = Feedback {
            raw: 400,
            load: 650,
            current: 0,
        };
        assert!(!guard.stalled(415, v));
        assert!(!guard.stalled(415, v));
        v.raw += 2;
        assert!(!guard.stalled(415, v)); // progress
        assert!(!guard.stalled(415, v));
        assert!(!guard.stalled(409, v)); // 7 raw units left
        assert!(!guard.stalled(415, v));
        assert!(!guard.stalled(415, v));
        v.load = 0;
        assert!(!guard.stalled(380, v)); // direction changed
        v.current += 80;
        assert!(!guard.stalled(380, v));
        v.load += 150;
        assert!(guard.stalled(380, v));
    }
    #[test]
    fn blocked_pitch_and_unconfirmed_feedback_cut_vm_and_lock_out_restarts() {
        for missing in [false, true] {
            let mut b = Fake {
                blocked: true,
                drop_block_reply: missing,
                ..Default::default()
            };
            let mut m = Motion::new();
            m.init(&mut b, [460, 620], || {});
            let v = json!({"yaw":1,"pitch":60,"speed":45});
            m.request("move", &v, 0, false).unwrap();
            for tick in (0..300).step_by(20) {
                m.tick(&mut b, tick, false);
            }
            assert!(b.off && !m.ready && !m.active);
            assert_eq!(
                m.reason,
                if missing {
                    "servo_feedback_lost"
                } else {
                    "servo_stalled"
                }
            );
            assert_eq!(
                m.request("home", &json!({}), 400, false),
                Err("servo_unavailable")
            );
            if !missing {
                for p in b.packets.iter().rev().take(2) {
                    assert_eq!(&p[5..7], &[TORQUE, 0]);
                }
            }
        }
    }
    #[test]
    fn retargeting_does_not_reset_hard_cutoff_and_home_respects_pitch_floor() {
        let mut b = Fake::default();
        let mut m = Motion::new();
        m.init(&mut b, [460, 620], || {});
        m.request("home", &json!({}), 0, false).unwrap();
        assert_eq!(m.goal, [0., 3.]);
        m.request("move", &json!({"yaw":40,"pitch":0}), 27_005, false)
            .unwrap();
        assert_eq!(m.goal, [40., 3.]);
        m.tick(&mut b, 27_006, false);
        assert!(!m.active);
        assert_eq!(m.reason, "motion_timeout");
        assert!(!b.packets.iter().any(|p| p[5] == GOAL));
    }
    #[test]
    fn wheel_mode_or_invalid_zero_cuts_power() {
        let mut b = Fake {
            wheel: true,
            ..Default::default()
        };
        let mut m = Motion::new();
        m.init(&mut b, [460, 620], || {});
        assert!(b.off && !m.ready);
        assert_eq!(m.reason, "servo_position_mode_required");
        let mut b = Fake::default();
        m.init(&mut b, [809, 620], || {});
        assert!(b.off && b.packets.is_empty())
    }
}
