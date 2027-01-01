//! Decode each AKFW NVS version explicitly, independent of Rust struct layout.
#![forbid(unsafe_code)]
use crate::{number, Result, Store};
use alloc::{string::String, vec::Vec};
use serde_json::{json, Value};

pub fn label(s: &str) -> bool {
    !s.trim().is_empty()
        && s.len() <= 64
        && s.chars()
            .all(|c| !c.is_control() && (!c.is_ascii() || c.is_alphanumeric() || " -_".contains(c)))
}

fn encode(values: &[u16]) -> Vec<u8> {
    values.iter().flat_map(|n| n.to_le_bytes()).collect()
}
fn words<const N: usize>(b: &[u8], mut defaults: [u16; N]) -> [u16; N] {
    for (dst, src) in defaults.iter_mut().zip(b.as_chunks::<2>().0) {
        *dst = u16::from_le_bytes([src[0], src[1]])
    }
    defaults
}
fn value(v: &Value, k: &str) -> Result<u16> {
    number(&v[k])
        .and_then(|n| u16::try_from(n).ok())
        .ok_or("invalid_settings")
}
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Mic {
    pub gain: u16,
    pub sensitivity: u16,
    pub silence: u16,
    pub wait: u16,
    pub max: u16,
    pub pdm: bool,
}
impl Default for Mic {
    fn default() -> Self {
        Self {
            gain: 100,
            sensitivity: 3,
            silence: 1000,
            wait: 4000,
            max: 8000,
            pdm: false,
        }
    }
}
impl Mic {
    fn words(self) -> [u16; 6] {
        [
            self.gain,
            self.sensitivity,
            self.silence,
            self.wait,
            self.max,
            self.pdm as u16,
        ]
    }
    fn valid(self) -> bool {
        [
            (self.gain, 50, 300, 25),
            (self.sensitivity, 1, 5, 1),
            (self.silence, 500, 5000, 250),
            (self.wait, 1000, 10000, 1000),
            (self.max, 4000, 20000, 1000),
        ]
        .iter()
        .all(|(v, low, high, step)| (*low..=*high).contains(v) && v % step == 0)
    }
    fn load(s: &impl Store) -> Result<Self> {
        for (key, size) in [("mic_v3", 12), ("mic_v2", 10), ("mic_v1", 6)] {
            if let Some(b) = s.blob(key)? {
                if b.len() != size {
                    continue;
                }
                let [gain, sensitivity, silence, wait, max, pdm] =
                    words(&b, Self::default().words());
                let m = Self {
                    gain,
                    sensitivity,
                    silence,
                    wait,
                    max,
                    pdm: pdm == 1,
                };
                if m.valid() {
                    return Ok(m);
                }
            }
        }
        Ok(Self::default())
    }
    fn updated(self, v: &Value) -> Result<Self> {
        let m = Self {
            gain: value(v, "gain")?,
            sensitivity: value(v, "sensitivity")?,
            silence: value(v, "silence_ms")?,
            wait: value(v, "wait_start_ms")?,
            max: value(v, "max_record_ms")?,
            pdm: match v.get("source") {
                None => self.pdm,
                Some(k) if k == "pdm_b" => true,
                Some(k) if k == "internal" => false,
                _ => return Err("invalid_source"),
            },
        };
        m.valid().then_some(m).ok_or("invalid_mic_settings")
    }
    pub fn json(self) -> Value {
        json!({"gain":self.gain,"sensitivity":self.sensitivity,"silence_ms":self.silence,"wait_start_ms":self.wait,"max_record_ms":self.max,"source":if self.pdm{"pdm_b"}else{"internal"}})
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Screen {
    pub font: u16,
    pub width: u16,
    pub speed: u16,
}
impl Default for Screen {
    fn default() -> Self {
        Self {
            font: 12,
            width: 160,
            speed: 38,
        }
    }
}
impl Screen {
    fn words(self) -> [u16; 3] {
        [self.font, self.width, self.speed]
    }
    fn valid(self) -> bool {
        matches!(self.font, 12 | 16 | 20 | 24)
            && matches!(self.width, 160 | 220 | 280)
            && matches!(self.speed, 20 | 38 | 60)
    }
    fn load(s: &impl Store) -> Result<Self> {
        if let Some(b) = s.blob("screen_v1")? {
            let [font, width, speed] = words(&b, Self::default().words());
            let screen = Self { font, width, speed };
            if b.len() == 6 && screen.valid() {
                return Ok(screen);
            }
        }
        Ok(Self::default())
    }
    pub fn json(self) -> Value {
        json!({"font_size":self.font,"bubble_width":self.width,"scroll_speed":self.speed})
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Behavior {
    pub sleep: bool,
    pub after: u16,
    pub dim: u16,
    pub history: u16,
    pub voice: u16,
    pub auto: u16,
    pub interval: u16,
    pub follow: u16,
    pub minutes: u16,
    pub actions: [u16; 7],
    pub wake_only: bool,
    pub lights: bool,
}
impl Default for Behavior {
    fn default() -> Self {
        Self {
            sleep: true,
            after: 180,
            dim: 10,
            history: 2,
            voice: 0,
            auto: 0,
            interval: 60,
            follow: 1,
            minutes: 3,
            actions: [1, 3, 3, 4, 2, 0, 0],
            wake_only: false,
            lights: true,
        }
    }
}
impl Behavior {
    fn words(self) -> [u16; 18] {
        let mut w = [
            self.sleep as u16,
            self.after,
            self.dim,
            self.history,
            self.voice,
            self.auto,
            self.interval,
            self.follow,
            self.minutes,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            self.wake_only as u16,
            self.lights as u16,
        ];
        w[9..16].copy_from_slice(&self.actions);
        w
    }
    fn valid(self) -> bool {
        matches!(self.after, 30 | 60 | 180 | 300 | 600)
            && matches!(self.dim, 5 | 10 | 20 | 30)
            && self.history <= 2
            && self.voice <= 3
            && self.auto <= 2
            && matches!(self.interval, 15 | 30 | 60 | 180 | 300)
            && self.follow <= 2
            && matches!(self.minutes, 1 | 3 | 5 | 10)
            && self.actions.iter().all(|a| *a <= 6)
    }
    fn load(store: &impl Store) -> Result<Self> {
        for (key, len) in [
            ("behavior_v4", 36),
            ("behavior_v3", 32),
            ("behavior_v2", 18),
            ("behavior_v1", 14),
            ("behavior_v1", 18),
        ] {
            let Some(bytes) = store.blob(key)? else {
                continue;
            };
            if bytes.len() != len {
                continue;
            }
            let w = words(&bytes, Self::default().words());
            if w[0] > 1 || w[16] > 1 || w[17] > 1 {
                return Err("invalid_settings");
            }
            let mut b = Self {
                sleep: w[0] != 0,
                after: w[1],
                dim: w[2],
                history: w[3],
                voice: w[4],
                auto: w[5],
                interval: w[6],
                follow: w[7],
                minutes: w[8],
                actions: w[9..16].try_into().unwrap(),
                wake_only: w[16] != 0,
                lights: w[17] != 0,
            };
            if key == "behavior_v1" && !matches!(b.minutes, 1 | 3 | 5 | 10) {
                b.minutes = if b.minutes > 10 { 10 } else { 3 }
            }
            if b.voice == 2 && key == "behavior_v1" && store.byte("voice_bits")?.unwrap_or(0) == 0 {
                b.voice = 3
            }
            return b.valid().then_some(b).ok_or("invalid_settings");
        }
        Ok(Self::default())
    }
    pub fn ambient(self) -> bool {
        self.voice & 2 != 0 && !self.wake_only
    }
    pub fn action(self, index: usize) -> u16 {
        match self.actions.get(index).copied().unwrap_or(0) {
            1 if self.wake_only && index > 2 => 2,
            a => a,
        }
    }
    pub fn json(self) -> Value {
        json!({"sleep_enabled":self.sleep,"sleep_after_s":self.after,"dim_percent":self.dim,"history_mode":self.history,
            "voice_mode":self.voice,"autonomy_mode":self.auto,"autonomy_interval_s":self.interval,
            "follow_mode":self.follow,"follow_minutes":self.minutes,"sensor_actions":self.actions,
            "wake_only":self.wake_only as u8,"voice_lights":self.lights as u8})
    }
    fn updated(self, v: &Value) -> Result<Self> {
        let optional = |k: &str, d| {
            if v.get(k).is_none() {
                Ok(d)
            } else {
                value(v, k)
            }
        };
        let bit = |k: &str, d: bool| match optional(k, d as u16)? {
            0 => Ok(false),
            1 => Ok(true),
            _ => Err("invalid_settings"),
        };
        let mut b = Self {
            sleep: v["sleep_enabled"].as_bool().ok_or("invalid_settings")?,
            after: value(v, "sleep_after_s")?,
            dim: value(v, "dim_percent")?,
            history: value(v, "history_mode")?,
            voice: value(v, "voice_mode")?,
            auto: value(v, "autonomy_mode")?,
            interval: value(v, "autonomy_interval_s")?,
            follow: optional("follow_mode", self.follow)?,
            minutes: optional("follow_minutes", self.minutes)?,
            actions: self.actions,
            wake_only: bit("wake_only", self.wake_only)?,
            lights: bit("voice_lights", self.lights)?,
        };
        if let Some(list) = v.get("sensor_actions") {
            b.actions = serde_json::from_value(list.clone()).map_err(|_| "invalid_settings")?;
        }
        b.valid().then_some(b).ok_or("invalid_settings")
    }
}

pub struct Settings {
    pub name: String,
    pub mic: Mic,
    pub screen: Screen,
    pub behavior: Behavior,
    pub revision: [u32; 3],
}
impl Settings {
    pub fn load(s: &impl Store) -> Result<Self> {
        let name = s
            .text("robot_name")?
            .filter(|v| label(v))
            .unwrap_or_else(|| "スタックちゃん".into());
        Ok(Self {
            name,
            mic: Mic::load(s)?,
            screen: Screen::load(s)?,
            behavior: Behavior::load(s)?,
            revision: [0; 3],
        })
    }
    pub fn update(&mut self, s: &impl Store, op: &str, v: &Value, mask: u16) -> Result<()> {
        let slot = match op {
            "assistant_config" => {
                let name = v["name"]
                    .as_str()
                    .filter(|n| label(n))
                    .ok_or("invalid_name")?;
                if name != self.name {
                    s.put_text("robot_name", name)?;
                    self.name = name.into()
                }
                return Ok(());
            }
            "mic_config" => {
                let m = self.mic.updated(v)?;
                if m == self.mic {
                    return Ok(());
                }
                s.put("mic_v3", &encode(&m.words()))?;
                self.mic = m;
                0
            }
            "screen_config" => {
                let d = Screen {
                    font: value(v, "font_size")?,
                    width: value(v, "bubble_width")?,
                    speed: value(v, "scroll_speed")?,
                };
                if !d.valid() {
                    return Err("invalid_screen_settings");
                }
                if d == self.screen {
                    return Ok(());
                }
                s.put("screen_v1", &encode(&d.words()))?;
                self.screen = d;
                1
            }
            "behavior_config" => {
                let b = self.behavior.updated(v)?;
                if (b.voice != self.behavior.voice
                    && b.voice != 0
                    && (mask & crate::MIC == 0
                        || (b.voice & 2 != 0 && mask & crate::LIVE_VOICE == 0)))
                    || (b.auto != self.behavior.auto
                        && b.auto != 0
                        && (mask & crate::AUTONOMY == 0
                            || b.auto == 2 && mask & crate::MOTION == 0))
                {
                    return Err("feature_not_installed");
                }
                if b == self.behavior {
                    return Ok(());
                }
                s.put("behavior_v4", &encode(&b.words()))?;
                self.behavior = b;
                2
            }
            _ => return Err("unknown_operation"),
        };
        self.revision[slot] = self.revision[slot].wrapping_add(1);
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::test_store::Fake;
    #[test]
    fn preserve_recorded_0718_bytes_and_older_formats() {
        let s = Fake::default();
        let mic = encode(&[225, 5, 1500, 4000, 8000, 1]);
        s.put("mic_v3", &mic).unwrap();
        let behavior = encode(&[1, 180, 10, 2, 3, 0, 60, 1, 3, 2, 3, 3, 4, 2, 0, 0, 1, 1]);
        s.put("behavior_v4", &behavior).unwrap();
        s.put("screen_v1", &encode(&[12, 220, 38])).unwrap();
        let mut cfg = Settings::load(&s).unwrap();
        assert!(cfg.mic.pdm && cfg.behavior.wake_only && !cfg.behavior.ambient());
        assert_eq!(cfg.screen.width, 220);
        assert_eq!(encode(&cfg.behavior.words()), behavior);
        assert_eq!(encode(&cfg.mic.words()), mic);
        let mut patch = cfg.mic.json();
        patch.as_object_mut().unwrap().remove("source");
        patch["gain"] = json!(200);
        s.fail.set(true);
        assert!(cfg.update(&s, "mic_config", &patch, 1535).is_err());
        assert_eq!(cfg.mic.gain, 225);
        s.fail.set(false);
        cfg.update(&s, "mic_config", &patch, 1535).unwrap();
        assert!(Settings::load(&s).unwrap().mic.pdm);
        let old = Fake::default();
        old.put("behavior_v1", &encode(&[1, 30, 5, 1, 2, 0, 15, 1, 30]))
            .unwrap();
        old.put("mic_v1", &encode(&[125, 2, 500])).unwrap();
        let cfg = Settings::load(&old).unwrap();
        assert_eq!(
            (cfg.behavior.minutes, cfg.behavior.voice, cfg.mic.wait),
            (10, 3, 4000)
        );
        assert!(!cfg.mic.pdm);
    }
    #[test]
    fn stale_or_malformed_settings_are_rejected() {
        let s = Fake::default();
        let mut cfg = Settings::load(&s).unwrap();
        let mut input = cfg.behavior.json();
        input["voice_mode"] = json!(65539);
        assert!(cfg.update(&s, "behavior_config", &input, 1535).is_err());
        input["voice_mode"] = json!(3);
        input["wake_only"] = json!(2);
        assert!(cfg.update(&s, "behavior_config", &input, 1535).is_err());
        assert_eq!(cfg.behavior, Behavior::default());
        assert!(s.blob("behavior_v4").unwrap().is_none());
    }
}
