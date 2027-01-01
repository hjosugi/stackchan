//! Fixed-duration 16 kHz frames. No audio leaves the detector until its
//! current input policy and signal both qualify, including after a restart.
#![forbid(unsafe_code)]
use crate::{
    audio,
    settings::{Behavior, Mic},
};
use alloc::{vec, vec::Vec};

pub const RATE: usize = 16000;
pub const FRAME: usize = 512;
pub const FRAME_MS: u32 = 32;
const PRE: usize = 12 * FRAME;

/// The PDM data line may be stuck at one level after unplugging. Check before
/// DC correction as well as after gain, since filtering a step mimics a voice.
pub fn flat_line(samples: &[i16]) -> bool {
    samples
        .first()
        .is_none_or(|x| samples.iter().all(|v| v == x))
        || samples.iter().all(|v| v.unsigned_abs() >= 32760)
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum FrameState {
    Invalid,
    Settling,
    Learn,
    Ready,
}

#[derive(Default)]
pub struct Signal {
    valid: u8,
    lost: u8,
    unstable: u8,
}
impl Signal {
    pub fn update(&mut self, buf: &[i16]) -> crate::Result<FrameState> {
        // Repeated brief glitches must not keep a capture armed forever
        // waiting for a future connection. Require 17 good frames in ~2 s.
        self.unstable = self.unstable.saturating_add(1);
        if self.unstable > 64 {
            *self = Self::default();
            return Err("no_signal");
        }
        if flat_line(buf) {
            self.lost = self.lost.saturating_add(1);
            self.valid = 0;
            return if self.lost >= 12 {
                Err("no_signal")
            } else {
                Ok(FrameState::Invalid)
            };
        }
        self.lost = 0;
        self.valid = self.valid.saturating_add(1);
        Ok(match self.valid {
            1..=6 => FrameState::Settling,
            7..=16 => FrameState::Learn,
            _ => {
                self.unstable = 0;
                FrameState::Ready
            }
        })
    }
}

/// Only *new* WakeNet frames may displace predictions left by a prior
/// recording. Wall time spent in a menu, calibration or playback doesn't count.
pub struct WakeFilter(usize);
impl WakeFilter {
    pub const fn restarting() -> Self {
        Self((2 * RATE).div_ceil(FRAME))
    }
    pub fn accept(&mut self, detected: bool) -> bool {
        let armed = self.0 == 0;
        self.0 = self.0.saturating_sub(1);
        armed && detected
    }
}
pub fn level(samples: &[i16]) -> u32 {
    if samples.is_empty() {
        return 0;
    }
    libm::sqrt(audio::sum_squares(samples) as f64 / samples.len() as f64) as u32
}
pub fn scaled(sample: i16, percent: u16) -> i16 {
    (i32::from(sample) * i32::from(percent) / 100).clamp(-32768, 32767) as i16
}
pub fn threshold(m: Mic, noise: f32) -> u32 {
    let ceiling = [1100, 800, 550, 350, 200][usize::from(m.sensitivity.clamp(1, 5) - 1)];
    let floor = if m.pdm && m.sensitivity == 5 {
        24
    } else {
        ceiling / 3
    };
    let factor = match m.sensitivity {
        5 => 2.5,
        4 => 3.,
        _ => 5.,
    };
    ((noise * factor) as u32)
        .clamp(floor, ceiling)
        .max((noise * 1.5) as u32)
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Trigger {
    Manual,
    Wake,
    Ambient,
    Follow,
}
impl Trigger {
    pub fn permitted(self, b: Behavior) -> bool {
        match self {
            Self::Manual => true,
            Self::Wake => b.voice & 2 != 0,
            Self::Ambient => b.ambient(),
            Self::Follow => b.ambient() && b.follow != 0,
        }
    }
}
#[derive(Default)]
struct Steady {
    n: u32,
    last: u32,
    peak: u32,
    sum: u32,
    delta: u32,
    dips: u32,
    dipped: bool,
    prior_end: usize,
}
impl Steady {
    fn note(&mut self, v: u32, end: usize, noise: &mut f32) -> bool {
        if v as f32 <= *noise {
            if self.n > 0 && !self.dipped && self.dips < 2 {
                self.dipped = true;
                self.dips += 1
            } else {
                *self = Self::default()
            }
            return false;
        }
        if self.dipped {
            self.dipped = false;
            if !(self.last * 4..=self.last * 6).contains(&(v * 5)) {
                *self = Self::default()
            }
        }
        if self.n == 0 {
            self.prior_end = end
        } else {
            self.delta += v.abs_diff(self.last)
        }
        self.last = v;
        self.peak = self.peak.max(v);
        self.n += 1;
        self.sum += v;
        if self.n < 40 {
            return false;
        }
        if self.sum as f32 >= 50.0 * *noise
            && (self.dips == 0 || self.peak * 80 <= 3 * self.sum)
            && self.delta * 200 <= self.sum * 39
        {
            *noise = self.sum as f32 / 40.;
            return true;
        }
        *self = Self::default();
        false
    }
}
#[derive(Debug, PartialEq, Eq)]
pub enum Event {
    Waiting,
    Started,
    Noise,
    Discarded,
    Ready,
}
/// A two-second level meter and the last decision. Never keeps a transcript
/// or raw samples. A calibration is a separate operation, never a wake hit.
#[derive(Default)]
pub struct Report {
    since: u32,
    peak: u32,
    previous: u32,
    threshold: u32,
    voiced: u32,
    last: Option<(u32, &'static str, u32)>,
    pub recording: bool,
}
impl Report {
    pub fn note(&mut self, t: u32, detector: &Detector, threshold: u32, event: &Event) {
        let elapsed = crate::elapsed(t, self.since);
        if elapsed >= 1000 {
            self.previous = if elapsed < 2000 { self.peak } else { 0 };
            self.peak = 0;
            self.since = t;
        }
        self.peak = self.peak.max(detector.rms);
        self.threshold = threshold;
        self.recording = detector.recording();
        match event {
            Event::Waiting => (),
            Event::Started => self.last = None,
            Event::Ready | Event::Noise | Event::Discarded => {
                self.voiced = detector.voiced as u32 * FRAME_MS;
                self.recording = false;
                if *event != Event::Ready {
                    self.finish(
                        t,
                        if *event == Event::Noise {
                            "noise"
                        } else {
                            "short"
                        },
                        0,
                    );
                }
            }
        }
    }
    pub fn finish(&mut self, t: u32, result: &'static str, stt_ms: u32) {
        self.last = Some((t, result, stt_ms));
        self.recording = false;
    }
    pub fn json(&self, t: u32) -> serde_json::Value {
        let mut v = serde_json::json!({});
        if self.threshold != 0 && crate::elapsed(t, self.since) < 2000 {
            v["peak"] = self.peak.max(self.previous).into();
            v["threshold"] = self.threshold.into();
        }
        if let Some((at, reason, duration)) = self.last {
            let age = crate::elapsed(t, at) / 1000;
            if age < 300 {
                v["result"] = reason.into();
                v["age_s"] = age.into();
                v["voiced_ms"] = self.voiced.into();
                v["stt_ms"] = duration.into();
            }
        }
        v
    }
}
pub struct Detector {
    pub noise: f32,
    pub rms: u32,
    pre: Vec<i16>,
    head: usize,
    filled: usize,
    window: u16,
    pcm: Vec<i16>,
    end: usize,
    confirmed: Option<usize>,
    silence: u32,
    voiced: usize,
    pub peak: u32,
    low: u32,
    steady: Steady,
}
impl Default for Detector {
    fn default() -> Self {
        Self {
            noise: 100.,
            rms: 0,
            pre: vec![0; PRE],
            head: 0,
            filled: 0,
            window: 0,
            pcm: Vec::new(),
            end: 0,
            confirmed: None,
            silence: 0,
            voiced: 0,
            peak: 0,
            low: 0,
            steady: Steady::default(),
        }
    }
}
impl Detector {
    pub fn clear(&mut self) {
        self.head = 0;
        self.filled = 0;
        self.window = 0;
        self.pcm.clear();
        self.end = 0;
        self.confirmed = None;
        self.silence = 0;
        self.voiced = 0;
        self.peak = 0;
        self.steady = Steady::default();
    }
    pub fn recording(&self) -> bool {
        self.end != 0
    }
    fn varied(&self) -> bool {
        self.peak * 2 >= self.low * 3
    }
    pub fn preview(&self) -> bool {
        self.confirmed.is_some() && self.varied()
    }
    pub fn samples(&self) -> usize {
        self.pcm.len()
    }
    fn ready(&self) -> bool {
        self.confirmed.is_some_and(|time| time <= self.end)
    }
    /// A policy change during capture also cancels the in-flight recording.
    pub fn finish(&mut self, trigger: Trigger, b: Behavior) -> Option<Vec<i16>> {
        let out = if trigger.permitted(b) && self.ready() {
            self.pcm.truncate(self.end + RATE * 3 / 10);
            Some(core::mem::take(&mut self.pcm))
        } else {
            None
        };
        self.clear();
        out
    }
    pub fn push(&mut self, input: &[i16; FRAME], config: Mic) -> Event {
        let v = level(input);
        self.rms = v;
        let start = threshold(config, self.noise);
        let voiced = v > if self.recording() {
            start.min((start / 2).max((self.noise * 1.75) as u32))
        } else {
            start
        };
        self.window = (self.window << 1) | u16::from(voiced);
        let limit = usize::from(config.max) * RATE / 1000;
        if !self.recording() {
            self.pre[self.head..self.head + FRAME].copy_from_slice(input);
            self.head = (self.head + FRAME) % PRE;
            self.filled = PRE.min(self.filled + FRAME);
            self.window &= 63;
            if !voiced {
                self.noise +=
                    (v as f32 - self.noise) / if (v as f32) < self.noise { 8. } else { 256. }
            }
            if self.window.count_ones() < 3 {
                return Event::Waiting;
            }
            if limit < PRE || self.pcm.try_reserve_exact(limit).is_err() {
                return Event::Discarded;
            }
            if self.filled == PRE {
                self.pcm.extend_from_slice(&self.pre[self.head..])
            }
            self.pcm.extend_from_slice(&self.pre[..self.head]);
            self.end = self.pcm.len();
            self.voiced = self.window.count_ones() as usize;
            self.low = v;
            self.peak = v;
            return Event::Started;
        }
        if self.samples() + FRAME <= limit {
            self.pcm.extend_from_slice(input);
            if self.steady.note(v, self.end, &mut self.noise) {
                self.end = self.steady.prior_end;
                return if self.ready() {
                    Event::Ready
                } else {
                    Event::Noise
                };
            }
            if voiced {
                self.end = self.samples();
                self.voiced += 1;
                self.silence = 0;
                self.peak = self.peak.max(v);
                self.low = self.low.min(v);
                let faint = config.sensitivity == 5 && config.pdm && self.peak <= 66;
                if self.window.count_ones() >= 6 && (!faint || self.varied()) {
                    self.confirmed.get_or_insert(self.end);
                }
            } else {
                self.silence += FRAME_MS;
            }
            if self.silence < u32::from(config.silence) && self.samples() + FRAME <= limit {
                return Event::Waiting;
            }
        }
        if self.ready() {
            Event::Ready
        } else {
            Event::Discarded
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn last_result_and_live_levels_expire_across_wrap() {
        let mut r = Report::default();
        let mut d = Detector {
            rms: 600,
            voiced: 5,
            ..Default::default()
        };
        r.note(u32::MAX - 900, &d, 120, &Event::Discarded);
        d.rms = 74;
        r.note(120, &d, 110, &Event::Waiting);
        let v = r.json(150);
        assert_eq!(v["peak"], 600);
        assert_eq!(v["result"], "short");
        assert_eq!(v["voiced_ms"], 160);
        assert_eq!(v["age_s"], 1);
        r.finish(200, "no_name", 2214);
        assert_eq!(r.json(5000)["stt_ms"], 2214);
        assert!(r.json(5000).get("peak").is_none());
        assert_eq!(r.json(300201), serde_json::json!({}));
    }
    #[test]
    fn pdm_unplug_never_arms_until_sixteen_new_frames() {
        let mut s = Signal::default();
        let valid = [-3i16, 2, -6, 1];
        for _ in 0..2 {
            for _ in 0..16 {
                assert_ne!(s.update(&valid), Ok(FrameState::Ready));
            }
            assert_eq!(s.update(&valid), Ok(FrameState::Ready));
            assert_eq!(s.update(&[23; FRAME]), Ok(FrameState::Invalid));
        }
        for _ in 1..11 {
            assert_eq!(s.update(&[i16::MAX, i16::MIN]), Ok(FrameState::Invalid));
        }
        assert_eq!(s.update(&[0; FRAME]), Err("no_signal"));
        assert_eq!(s.update(&valid), Ok(FrameState::Settling));
    }
    #[test]
    fn intermittent_connector_cannot_leave_an_open_recording_request() {
        let mut s = Signal::default();
        for _ in 0..32 {
            assert_eq!(s.update(&[1, 2]), Ok(FrameState::Settling));
            assert_eq!(s.update(&[0, 0]), Ok(FrameState::Invalid));
        }
        assert_eq!(s.update(&[1, 2]), Err("no_signal"));
        for _ in 0..16 {
            s.update(&[1, 2]).unwrap();
        }
        for _ in 0..200 {
            assert_eq!(s.update(&[1, 2]), Ok(FrameState::Ready));
        }
    }
    #[test]
    fn stale_wake_cannot_start_a_recording_after_resuming() {
        let mut filter = WakeFilter::restarting();
        for _ in 0..2 {
            for _ in 0..63 {
                assert!(!filter.accept(true));
            }
            assert!(!filter.accept(false));
            assert!(filter.accept(true));
            filter = WakeFilter::restarting();
        }
    }
    fn quiet() -> (Detector, Mic) {
        let m = Mic {
            pdm: true,
            sensitivity: 5,
            ..Mic::default()
        };
        let mut d = Detector::default();
        for _ in 0..80 {
            assert_eq!(d.push(&[6; FRAME], m), Event::Waiting)
        }
        assert_eq!(threshold(m, d.noise), 24);
        (d, m)
    }
    #[test]
    fn quiet_speech_and_privacy() {
        let b = Behavior {
            voice: 3,
            wake_only: true,
            ..Behavior::default()
        };
        for trigger in [Trigger::Manual, Trigger::Wake, Trigger::Ambient] {
            let (mut d, m) = quiet();
            for v in [26, 35, 30, 56, 30, 35, 45, 30] {
                d.push(&[v; FRAME], m);
            }
            assert!(d.preview());
            for _ in 0..32 {
                if d.push(&[2; FRAME], m) == Event::Ready {
                    break;
                }
            }
            let raw = d.finish(trigger, b);
            if trigger == Trigger::Ambient {
                assert_eq!(raw, None)
            } else {
                let raw = raw.unwrap();
                assert_eq!(raw.len(), 17 * FRAME + 4800);
                assert_eq!(raw[9 * FRAME], 26);
            }
        }
    }
    #[test]
    fn fan_and_impulses_discarded() {
        let (mut d, m) = quiet();
        for _ in 0..42 {
            d.push(&[43; FRAME], m);
        }
        assert_eq!(d.push(&[43; FRAME], m), Event::Noise);
        assert!(d.finish(Trigger::Manual, Behavior::default()).is_none());
        for _ in 0..300 {
            assert_eq!(d.push(&[43; FRAME], m), Event::Waiting)
        }
        assert_eq!(d.push(&[2000; FRAME], m), Event::Waiting);
        for _ in 0..20 {
            assert_eq!(d.push(&[20; FRAME], m), Event::Waiting)
        }
    }
    #[test]
    fn bounded_and_saturating() {
        let (mut d, m) = quiet();
        for i in 0..300 {
            if d.push(&[if i % 2 == 0 { 1100 } else { 400 }; FRAME], m) == Event::Ready {
                break;
            }
        }
        let raw = d.finish(Trigger::Manual, Behavior::default()).unwrap();
        assert_eq!(raw.len(), 8 * RATE);
        assert_eq!(level(&[i16::MIN; FRAME]), 32768);
        assert_eq!(scaled(i16::MIN, 300), i16::MIN);
        assert_eq!(scaled(i16::MAX, 300), i16::MAX);
    }
}

/// Compare five sensitivities against one recording. Only retain the range of the
/// strongest segment at each setting. The cloud never receives the quiet period.
pub fn compare(
    sound: &[i16],
    room: u32,
    mut cfg: Mic,
) -> crate::Result<(u32, u16, core::ops::Range<usize>)> {
    if sound.is_empty() {
        return Err("quiet");
    }
    if sound
        .iter()
        .filter(|&&v| v == i16::MIN || v == i16::MAX)
        .count()
        * 1000
        >= sound.len()
    {
        return Err("clipped");
    }
    let peak = sound.chunks(FRAME).map(level).max().unwrap_or_default();
    if room > 100 && peak < room * 2 {
        return Err("noisy");
    }
    let mut candidates = [(0, 0, 0); 5];
    let mut levels = 0;
    for (i, segment) in candidates.iter_mut().enumerate() {
        cfg.sensitivity = i as u16 + 1;
        if threshold(cfg, room as f32) * 2 <= room * 3 {
            if i == 0 {
                return Err("noisy");
            }
            continue;
        }
        let mut d = Detector {
            noise: room as f32,
            ..Default::default()
        };
        for (n, frame) in sound.as_chunks::<FRAME>().0.iter().enumerate() {
            let event = d.push(frame, cfg);
            let end = (n + 1) * FRAME;
            if (event == Event::Ready || end + FRAME > sound.len() && d.ready())
                && d.voiced > segment.0
            {
                *segment = (
                    d.voiced,
                    end - d.samples(),
                    d.samples().min(d.end + RATE * 3 / 10),
                );
                levels |= 1 << i;
            }
            if matches!(event, Event::Ready | Event::Discarded | Event::Noise) {
                d.clear()
            }
        }
    }
    let best = candidates.iter().map(|c| c.0).max().unwrap_or_default();
    if best == 0 {
        return Err("quiet");
    }
    let (i, &(_, start, len)) = candidates
        .iter()
        .enumerate()
        .find(|(_, c)| 100 * c.0 >= 85 * best)
        .ok_or("quiet")?;
    Ok((levels, i as u16 + 1, start..start + len))
}

#[cfg(test)]
mod comparison {
    use super::*;
    #[test]
    fn match_one_segment_and_reject_saturation() {
        let mut sound = vec![6; RATE * 5];
        let m = Mic {
            pdm: true,
            ..Default::default()
        };
        assert_eq!(compare(&sound, 6, m), Err("quiet"));
        for (i, frame) in sound[FRAME * 45..FRAME * 58].chunks_mut(FRAME).enumerate() {
            frame.fill(if i % 2 == 0 { 35 } else { 53 })
        }
        let (mask, sensitivity, range) = compare(&sound, 6, m).unwrap();
        assert_eq!((mask, sensitivity), (16, 5));
        assert!(
            range.start > 0
                && range.start < FRAME * 45
                && range.end >= FRAME * 58
                && range.end < sound.len()
        );
        sound[..80].fill(i16::MIN);
        assert_eq!(compare(&sound, 6, m), Err("clipped"));
    }
}
