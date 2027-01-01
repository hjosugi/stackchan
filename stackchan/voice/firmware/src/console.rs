//! The physical USB console accepts only the four existing microphone commands.
//! No generic command tunnel, Wi-Fi settings, raw audio or conversation output.
#![forbid(unsafe_code)]
use crate::{state::State, Result, Store};
use serde_json::{json, Value};

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Command {
    Status,
    Level,
    Pdm,
    Internal,
}

#[derive(Default)]
pub struct Parser {
    bytes: [u8; 24],
    len: usize,
}
impl Parser {
    pub fn feed(&mut self, b: u8) -> Option<Command> {
        if matches!(b, b'\r' | b'\n') {
            let n = core::mem::take(&mut self.len);
            return match self.bytes.get(..n)? {
                b"mic status" => Some(Command::Status),
                b"mic level" => Some(Command::Level),
                b"mic internal" => Some(Command::Internal),
                b"mic pdm_b" => Some(Command::Pdm),
                _ => None,
            };
        }
        if self.len < self.bytes.len() {
            self.bytes[self.len] = b;
        }
        self.len = (self.len + 1).min(self.bytes.len() + 1);
        None
    }
}
impl Command {
    pub fn run(self, a: &mut State, s: &impl Store, now: u32) -> Result<Value> {
        if self == Self::Status {
            let mut out = a.configure(s, "mic_settings", &Value::Null, 0, now)?;
            out.as_object_mut().unwrap().remove("calibration");
            out["test"] = if a.trial.stage.is_empty() {
                "idle"
            } else {
                a.trial.stage
            }
            .into();
            out["voice_mode"] = a.cfg.behavior.voice.into();
            out["wake_only"] = a.cfg.behavior.wake_only.into();
            out["microphone_running"] = a.mic.running.into();
            out["room"] = a.trial.room.into();
            out["peak"] = a.trial.peak.into();
            out["levels"] = a.trial.levels.into();
            out["plugins_mask"] = a.plugins.into();
            out["audio"] = json!({"chunks":a.mic.frames,"rms":a.mic.rms,"noise":a.mic.noise,
                "read_errors":a.mic.errors,"reason":a.mic.reason});
            return Ok(out);
        }
        if a.menu() || a.busy() {
            return Err("mic_busy");
        }
        if a.cfg.behavior.voice == 0 {
            return Err("voice_off");
        }
        if self != Self::Level {
            let mut update = a.cfg.mic.json();
            update["source"] = if self == Self::Pdm {
                "pdm_b"
            } else {
                "internal"
            }
            .into();
            a.configure(s, "mic_config", &update, 0, now)?;
        }
        a.configure(
            s,
            "mic_calibrate",
            &json!({"level_only":true}),
            now.max(1),
            now,
        )?;
        Ok(json!({"queued":true}))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{settings::Settings, test_store::Fake};
    #[test]
    fn fragmented_commands_cannot_expose_personal_data_or_start_stt() {
        let mut p = Parser::default();
        let mut parsed = alloc::vec::Vec::new();
        for &b in b"\nmic status\r\nwake dump\nmic level\nmic pdm_b\nmic internal\nmic status\0\n................................mic level\n" {
            if let Some(op)=p.feed(b){parsed.push(op)}
        }
        assert_eq!(
            parsed,
            [
                Command::Status,
                Command::Level,
                Command::Pdm,
                Command::Internal
            ]
        );
        let s = Fake::default();
        let mut a = State::new(Settings::load(&s).unwrap(), 1535, false, 0, 1);
        let gain = a.cfg.mic.gain;
        a.cfg.name = "private".into();
        assert_eq!(Command::Level.run(&mut a, &s, 41), Err("voice_off"));
        a.cfg.behavior.voice = 3;
        Command::Pdm.run(&mut a, &s, 42).unwrap();
        assert!(a.trial.level_only && a.cfg.mic.pdm);
        assert_eq!(a.cfg.mic.gain, gain);
        assert_eq!(Command::Internal.run(&mut a, &s, 43), Err("mic_busy"));
        let data = Command::Status.run(&mut a, &s, 45).unwrap();
        assert!(!data.to_string().contains("private"));
        assert_eq!(data["source"], "pdm_b");
    }
}
