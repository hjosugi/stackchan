//! Cooperative UI and conversation state. A single worker owns all requests.
//! Network waits never hold a reference to this state.
#![forbid(unsafe_code)]
use crate::{
    clip,
    dialog::Follow,
    listen::Trigger,
    number,
    render::{Face, View},
    settings::{label, Settings},
    timer::{Phase, Timer},
    usage::Count,
    wire, Result, Store,
};
use alloc::{string::String, vec::Vec};
use serde_json::{json, Value};

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Source {
    Remote,
    Speech,
    Transcribe,
    Read,
    Calibration,
    Face,
}
pub enum Work {
    Text(String),
    Once(String),
    Audio(Vec<i16>, Trigger, u32),
    Speak(String),
    FaceEnroll(String),
    FaceRemove(usize),
    FaceCheck,
}
pub enum Sound {
    Blip,
    Arpeggio,
    Voice(u32, Vec<i16>),
}
#[derive(Default)]
pub struct MicStatus {
    pub ambient: crate::listen::Report,
    pub running: bool,
    pub model: bool,
    pub hits: u32,
    pub rms: u32,
    pub noise: u32,
    pub peak: u32,
    pub threshold: u32,
    pub frames: u32,
    pub errors: u32,
    pub stalled: bool,
    pub reason: &'static str,
    pub last_frame: u32,
    pub detected: u32,
}
#[derive(Default)]
pub struct Trial {
    pub id: u32,
    pub stage: &'static str,
    pub level_only: bool,
    pub room: u32,
    pub peak: u32,
    pub levels: u32,
    pub candidate: u16,
    pub suggested: u16,
    pub elapsed: u32,
    pub cancelled: bool,
}
impl Trial {
    pub fn json(&self, name: &str) -> Value {
        if self.stage.is_empty() {
            return json!({"id":0,"state":"idle","name":name});
        }
        json!({"id":self.id,"state":self.stage,"name":name,
               "level_only":self.level_only,"room":self.room,"peak":self.peak,"levels":self.levels,"suggested":self.suggested,"stt_ms":self.elapsed})
    }
}
#[derive(Default)]
pub struct Plugin {
    pub pending: u32,
    pub mask: u16,
    pub state: usize,
}
impl Plugin {
    pub fn queue(&mut self, mask: u16, id: u32) -> Result<()> {
        let selects_chat = mask & (1 | 32 | 64 | 128 | 256 | 1024) != 0;
        if mask > 2047 || selects_chat && mask & 16 == 0 || mask & 1024 != 0 && mask & 1 == 0 {
            return Err("invalid_plugin");
        }
        if matches!(self.state, 1 | 2) {
            return Err("busy");
        }
        self.pending = id | 1;
        self.mask = mask;
        self.state = 1;
        Ok(())
    }
    pub fn command(&mut self, v: &Value) -> Result<Value> {
        if v["op"] == "device_update_ack" {
            if self.pending == 0
                || number(&v["request_id"]) != Some(self.pending)
                || !matches!(number(&v["state"]), Some(2 | 3))
            {
                return Err("invalid_update_request");
            }
            self.state = number(&v["state"]).unwrap() as usize;
        }
        Ok(
            json!({"request_id":self.pending,"mask":self.mask,"state":(["idle","queued","accepted","failed"][self.state])}),
        )
    }
}
#[derive(Default)]
struct Chat {
    id: u32,
    stage: usize,
    answer: String,
    count: Count,
    cached: bool,
}
struct Agent {
    id: u32,
    at: u32,
    question: String,
    taken: bool,
}
pub struct State {
    pub cfg: Settings,
    pub plugins: u16,
    pub timer: Timer,
    pub reminders: crate::reminder::Reminders,
    pub plugin: Plugin,
    pub mic: MicStatus,
    pub trial: Trial,
    pub asleep: bool,
    pub paused: bool,
    pub local: bool,
    pub stage: &'static str,
    pub beat: u32,
    pub last_activity: u32,
    pub view: View,
    pub ttl: u32,
    pub sound: Option<Sound>,
    pub playing: bool,
    pub led: Option<(u16, u32)>,
    pub capture: Option<Trigger>,
    pub current: Option<Source>,
    pub work: Option<Work>,
    pub follow: Follow,
    pub enrollment: String,
    pub speaker: String,
    pub seen: u32,
    pub mount: bool,
    pub suppress: u32,
    pub mic_generation: u32,
    pub last_charged: u32,
    pub cooldown: u32,
    pub last_error: &'static str,
    chat: Chat,
    agent: Option<Agent>,
    last_line: [Option<usize>; 3],
}
impl State {
    pub fn new(cfg: Settings, plugins: u16, local: bool, now: u32, seed: u32) -> Self {
        let view = View {
            face: Face::Neutral,
            caption: String::new(),
            style: cfg.screen,
            since: now,
            mouth: 0,
            gaze: 0.,
            nods: 0,
            menu: None,
        };
        Self {
            cfg,
            plugins,
            local,
            view,
            timer: Timer::new(seed),
            reminders: crate::reminder::Reminders::new(seed),
            plugin: Plugin::default(),
            mic: MicStatus::default(),
            trial: Trial::default(),
            asleep: false,
            paused: true,
            stage: "boot",
            beat: now,
            last_activity: now,
            ttl: 0,
            sound: None,
            playing: false,
            led: None,
            capture: None,
            current: None,
            work: None,
            follow: Follow::default(),
            enrollment: String::new(),
            speaker: String::new(),
            seen: 0,
            mount: false,
            suppress: 0,
            mic_generation: 0,
            last_charged: 0,
            cooldown: 0,
            last_error: "",
            chat: Chat::default(),
            agent: None,
            last_line: [None; 3],
        }
    }
    pub fn has(&self, flag: u16) -> bool {
        self.plugins & flag != 0
    }
    pub fn menu(&self) -> bool {
        self.view.menu.is_some()
    }
    pub fn busy(&self) -> bool {
        self.current.is_some() || self.playing || self.sound.is_some()
    }
    pub fn autonomy(&self) -> u16 {
        if !self.has(crate::AUTONOMY) || self.paused || self.menu() || self.asleep || self.busy() {
            0
        } else if !self.has(crate::MOTION) {
            self.cfg.behavior.auto.min(1)
        } else {
            self.cfg.behavior.auto
        }
    }
    pub fn wake(&mut self, t: u32) {
        self.last_activity = t;
        self.asleep = false;
        if self.view.face == Face::Sleepy {
            self.view.face = Face::Neutral
        }
    }
    pub fn sleep(&mut self, t: u32) {
        self.asleep = true;
        self.paused = true;
        self.view.face = Face::Sleepy;
        self.view.since = t;
        self.view.caption.clear();
        self.follow.clear();
        self.ttl = 0;
        self.view.menu = None;
        self.led = None;
    }
    pub fn say(&mut self, t: u32, text: &str, face: Face, ttl: u32) {
        self.wake(t);
        self.view.caption = clip(text, 600).into();
        self.view.face = face;
        self.view.since = t;
        self.view.nods = 0;
        self.ttl = ttl;
    }

    /// Recheck after releasing the sensor lock. Only an explicit listen action
    /// can arm the mic. Gestures animate the display and never power the neck.
    pub fn react(&mut self, i: usize, choice: u16, t: u32, seed: u32) {
        if i >= 7
            || self.menu()
            || self.cfg.behavior.action(i) != choice
            || (self.busy() && choice != 2)
        {
            return;
        }
        match choice {
            1 => {
                self.wake(t);
                if self.listen(Trigger::Manual, Source::Speech, 0, t).is_err() {
                    self.say(t, "", Face::Happy, 1800);
                }
            }
            2 if self.busy() => self.wake(t),
            2 | 3 => {
                let (idx, lines): (usize, &[&str]) = if choice == 3 {
                    (2, &["えへへ", "うれしいな", "ふふっ"])
                } else if self.asleep {
                    (
                        1,
                        &[
                            "おはよう！",
                            "ふあぁ…おはよう",
                            "おきたよ！",
                            "んん…よんだ？",
                            "あ、おはよう！",
                        ],
                    )
                } else {
                    (
                        0,
                        &["なに？", "ん？", "どうしたの？", "よんだ？", "はーい！"],
                    )
                };
                let next = match self.last_line[idx] {
                    Some(prev) => (prev + 1 + seed as usize % (lines.len() - 1)) % lines.len(),
                    None => seed as usize % lines.len(),
                };
                self.last_line[idx] = Some(next);
                self.say(
                    t,
                    lines[next],
                    if idx == 0 { Face::Neutral } else { Face::Happy },
                    3000,
                );
                if choice == 3 {
                    self.view.nods = 2;
                }
            }
            4 => self.say(t, "わっ！", Face::Surprise, 2500),
            5 => self.sleep(t),
            6 => {
                let label = [
                    "なあに？",
                    "えへへ",
                    "くすぐったいよ",
                    "ゆれたね！",
                    "やっほー",
                    "暗くなったね",
                    "明るくなったね",
                ][i];
                self.say(t, label, Face::Happy, 3000);
            }
            _ => {}
        }
    }
    pub fn brightness(&self) -> u8 {
        if self.asleep {
            (255 * self.cfg.behavior.dim / 100) as u8
        } else {
            180
        }
    }
    pub fn hearing(&self) -> &'static str {
        if !self.has(crate::LIVE_VOICE) || self.cfg.behavior.voice & 2 == 0 {
            return "none";
        }
        match (self.cfg.behavior.wake_only, self.mic.model) {
            (true, true) => "trigger",
            (true, false) => "no_trigger",
            (false, true) => "device",
            (false, false) => "transcription",
        }
    }
    pub fn chat(&self) -> Value {
        let r = &self.chat;
        json!({"chat_id":r.id,"chat_state":(["idle","pending","working","done","error"][r.stage]),
            "answer":r.answer,"input_tokens":r.count.input,"cached_input_tokens":r.count.cached,"output_tokens":r.count.output,"answer_cached":r.cached})
    }
    fn remote(&self) -> bool {
        matches!(
            self.current,
            Some(Source::Remote | Source::Transcribe | Source::Read)
        )
    }
    pub fn begin(&mut self, src: Source, id: u32, t: u32) -> Result<()> {
        if self.busy() {
            return Err("chat_busy");
        }
        if self.menu() {
            return Err("menu_open");
        }
        self.current = Some(src);
        if self.remote() {
            self.chat = Chat {
                id,
                stage: 1,
                ..Chat::default()
            }
        }
        self.wake(t);
        self.paused = true;
        Ok(())
    }
    pub fn queue(&mut self, w: Work) {
        self.work = Some(w);
        self.stage = "queued"
    }
    pub fn take(&mut self) -> Option<(Source, Work)> {
        let w = self.work.take()?;
        if self.remote() {
            self.chat.stage = 2
        }
        self.stage = "working";
        Some((self.current?, w))
    }
    pub fn listen(&mut self, trigger: Trigger, src: Source, id: u32, t: u32) -> Result<()> {
        if !self.has(crate::MIC) || self.cfg.behavior.voice == 0 {
            return Err("voice_off");
        }
        if !trigger.permitted(self.cfg.behavior) {
            return Err("voice_off");
        }
        self.begin(src, id, t)?;
        self.capture = Some(trigger);
        self.stage = "recording";
        self.say(
            t,
            if self.mic.running {
                "どうぞ…"
            } else {
                "マイクの準備中…"
            },
            Face::Happy,
            10000,
        );
        Ok(())
    }
    pub fn finish(
        &mut self,
        t: u32,
        text: &str,
        c: Count,
        cached: bool,
        err: Option<&'static str>,
    ) {
        if self.remote() {
            self.chat.stage = if err.is_some() { 4 } else { 3 };
            self.chat.answer = clip(text, 600).into();
            self.chat.count = c;
            self.chat.cached = cached;
        }
        if self.current == Some(Source::Calibration)
            && self.trial.stage == "recognizing"
            && err.is_some()
        {
            self.trial.stage = "stt_error"
        }
        self.last_error = err.unwrap_or("");
        self.capture = None;
        self.current = None;
        self.work = None;
        self.agent = None;
        self.stage = "idle";
        if !self.menu() && !self.asleep {
            if text.is_empty() {
                self.view.caption.clear();
                self.view.face = Face::Neutral;
                self.ttl = 0
            } else {
                self.say(
                    t,
                    text,
                    if err.is_some() {
                        Face::Sad
                    } else {
                        Face::Happy
                    },
                    (text.chars().count() as u32 * 190 + 3000).clamp(4000, 45000),
                )
            }
        }
    }
    pub fn reset(&mut self) -> Result<()> {
        if self.busy() {
            return Err("chat_busy");
        }
        self.chat = Chat::default();
        self.follow.clear();
        self.speaker.clear();
        Ok(())
    }
    pub fn queue_agent(&mut self, t: u32, id: u32, q: &str) {
        self.stage = "agent";
        self.agent = Some(Agent {
            id: id | 1,
            at: t,
            question: q.into(),
            taken: false,
        });
        self.say(t, "パソコンにきいているよ", Face::Thinking, 105000);
    }
    pub fn agent(&mut self, v: &Value, t: u32) -> Result<Value> {
        if v["op"] == "agent_take" {
            if let Some(a) = self.agent.as_mut().filter(|a| !a.taken) {
                a.taken = true;
                return Ok(json!({"job":a.id,"question":a.question}));
            }
            return Ok(json!({"job":0}));
        }
        let a = self
            .agent
            .as_ref()
            .filter(|a| a.taken)
            .ok_or("invalid_job")?;
        let answer = wire::text(v, "answer", 240)?;
        if number(&v["job"]) != Some(a.id)
            || !matches!(v["action"].as_str(), Some("sleep" | "wake" | "none"))
        {
            return Err("invalid_job");
        }
        self.finish(t, answer, Count::default(), false, None);
        if v["action"] == "sleep" {
            self.sleep(t)
        }
        Ok(json!({}))
    }
    pub fn configure(
        &mut self,
        s: &impl Store,
        op: &str,
        v: &Value,
        id: u32,
        t: u32,
    ) -> Result<Value> {
        if op.starts_with("mic_") && !self.has(crate::MIC) {
            return Err("feature_not_installed");
        }
        if op == "speaker" {
            let name = v["name"].as_str().ok_or("invalid_name")?;
            if !name.is_empty() && !label(name) {
                return Err("invalid_name");
            }
            self.speaker = name.into();
            self.seen = t;
        }
        if op.ends_with("_config") {
            if op == "mic_config" && self.busy() {
                return Err("mic_busy");
            }
            let (old, mic, name) = (self.cfg.behavior, self.cfg.mic, self.cfg.name.clone());
            self.cfg.update(s, op, v, self.plugins)?;
            self.view.style = self.cfg.screen;
            if mic != self.cfg.mic
                || old.voice != self.cfg.behavior.voice
                || old.wake_only != self.cfg.behavior.wake_only
                || self.cfg.name != name
            {
                self.mic_generation = self.mic_generation.wrapping_add(1);
                self.mic.ambient = Default::default();
                self.follow.clear();
                if self.current == Some(Source::Calibration) {
                    self.trial.cancelled = true
                }
            }
            if old.auto != self.cfg.behavior.auto {
                // Saving a preference is not consent to start moving.
                self.paused = true
            }
            if !self.cfg.behavior.sleep && old.sleep {
                self.wake(t)
            }
        }
        if op == "mic_calibrate" {
            if self.cfg.behavior.voice == 0 {
                return Err("voice_off");
            }
            let level_only = v["level_only"].as_bool().ok_or("invalid_microphone")?;
            self.begin(Source::Calibration, id, t)?;
            self.trial = Trial {
                id: id.max(1),
                stage: "queued",
                level_only,
                ..Default::default()
            };
        }
        if op == "mic_cancel" {
            if self.current != Some(Source::Calibration)
                || self.trial.stage == "recognizing"
                || number(&v["trial_id"]) != Some(self.trial.id)
            {
                return Err("trial_ended");
            }
            self.trial.cancelled = true;
            self.trial.stage = "stopping";
        }
        let (index, mut out) = match op {
            "assistant_config" | "assistant_settings" | "speaker" => {
                return Ok(json!({"name":self.cfg.name,"save_state":"saved"}))
            }
            "mic_settings" | "mic_config" | "mic_calibrate" | "mic_cancel" => {
                let mut out = self.cfg.mic.json();
                out["calibration"] = self.trial.json(&self.cfg.name);
                if op == "mic_settings"
                    && self.has(crate::LIVE_VOICE)
                    && self.cfg.behavior.ambient()
                    && self.current != Some(Source::Calibration)
                {
                    out["listening"] = self.mic.ambient.json(t);
                }
                (0, out)
            }
            "screen_settings" | "screen_config" => (1, self.cfg.screen.json()),
            "behavior_settings" | "behavior_config" => {
                let mut out = self.cfg.behavior.json();
                out["autonomy_paused"] = self.paused.into();
                out["asleep"] = self.asleep.into();
                out["brightness"] = self.brightness().into();
                (2, out)
            }
            _ => return Err("unknown_operation"),
        };
        out["revision"] = self.cfg.revision[index].into();
        out["save_state"] = "saved".into();
        Ok(out)
    }
    pub fn tick(&mut self, t: u32) {
        self.beat = t;
        if self
            .agent
            .as_ref()
            .is_some_and(|a| crate::elapsed(t, a.at) > 105000)
        {
            self.finish(
                t,
                "パソコンから返事がなかったよ",
                Count::default(),
                false,
                Some("agent_timeout"),
            );
        }
        if self.ttl > 0 && crate::elapsed(t, self.view.since) > self.ttl {
            self.view.caption.clear();
            self.ttl = 0;
            if !self.asleep {
                self.view.face = Face::Neutral
            }
        }
        if self.timer.tick(t) {
            self.say(t, &self.timer.message(t), Face::Happy, 30000);
            if !self.busy() {
                self.sound = Some(Sound::Arpeggio)
            }
        }
        // Do not interrupt voice capture, a confirmation, or another alert.
        // Reminders never enter the conversation worker, history or cloud.
        if !self.busy() && !self.menu() && self.ttl == 0 && self.timer.phase != Phase::Done {
            if let Some(message) = self.reminders.due(t) {
                self.say(t, &message, Face::Happy, 8000);
                self.sound = Some(Sound::Blip);
            }
        }
        if !self.busy()
            && !self.menu()
            && !self.asleep
            && self.cfg.behavior.sleep
            && crate::elapsed(t, self.last_activity) >= u32::from(self.cfg.behavior.after) * 1000
        {
            self.sleep(t)
        }
        if crate::elapsed(t, self.seen) > 60000 {
            self.speaker.clear()
        }
        if self
            .led
            .is_some_and(|(_, at)| crate::elapsed(t, at) >= 30000)
        {
            self.led = None
        }
        if self.cooldown > 0 && crate::elapsed(t, self.last_charged) >= self.cooldown {
            self.cooldown = 0
        }
    }
    pub fn set_led(&mut self, rgb: &str, t: u32) -> Result<()> {
        if !self.mount {
            return Err("led_unavailable");
        }
        if rgb.len() != 6 || !rgb.bytes().all(|v| v.is_ascii_hexdigit()) {
            return Err("invalid_color");
        }
        let c = u32::from_str_radix(rgb, 16).map_err(|_| "invalid_color")?;
        // Limit white to about 10% on the RGB565 rings. Round non-zero
        // channels up so blue and red below 128 are not silently turned off.
        let low = |n: u32, max: u32| ((n & 255) * max).div_ceil(255) as u16;
        self.led = Some((low(c >> 16, 3) << 11 | low(c >> 8, 6) << 5 | low(c, 3), t));
        Ok(())
    }
    pub fn light(&self, t: u32) -> (u16, u8) {
        if self.timer.phase == Phase::Done {
            return if t % 1200 < 600 { (0x2100, 6) } else { (0, 0) };
        }
        if self.cfg.behavior.lights
            && (self.capture.is_some() || self.mic.ambient.recording || self.stage == "mic_record")
        {
            return (0x0203, 6);
        }
        if let Some((color, _)) = self.led {
            return (color, 6);
        }
        if self.asleep {
            return (0, 0);
        }
        if self.timer.phase != Phase::Idle {
            return (0x1880, self.timer.lights(t));
        }
        (0, 0)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::test_store::Fake;
    #[test]
    fn changing_autonomy_mode_requires_resume_and_preserves_preferences() {
        let store = Fake::default();
        let mut a = State::new(
            Settings::load(&store).unwrap(),
            crate::AUTONOMY | crate::MOTION,
            false,
            0,
            1,
        );
        let mut b = a.cfg.behavior;
        b.auto = 1;
        a.configure(&store, "behavior_config", &b.json(), 0, 1)
            .unwrap();
        assert_eq!(a.autonomy(), 0);
        a.paused = false;
        assert_eq!(a.autonomy(), 1);
        b.auto = 2;
        a.configure(&store, "behavior_config", &b.json(), 0, 2)
            .unwrap();
        assert_eq!(a.autonomy(), 0);
        a.paused = false;
        assert_eq!(a.autonomy(), 2);
        a.sleep(3);
        a.wake(4);
        assert_eq!(a.autonomy(), 0);
        let mut reboot = State::new(
            Settings::load(&store).unwrap(),
            crate::AUTONOMY,
            false,
            5,
            1,
        );
        assert_eq!(reboot.cfg.behavior.auto, 2);
        assert_eq!(reboot.autonomy(), 0);
        reboot.paused = false;
        assert_eq!(reboot.autonomy(), 1);
        reboot.plugins = 0;
        assert_eq!(reboot.autonomy(), 0);
    }
    #[test]
    fn reminders_wait_for_conversation_and_keep_the_desk_timer() {
        let mut a = State::new(Settings::load(&Fake::default()).unwrap(), 1535, false, 0, 1);
        a.timer
            .change(crate::timer::Action::Start(10, "timer"), 0)
            .unwrap();
        a.reminders
            .command(
                "create_reminder",
                &json!({"message":"本","duration_seconds":1}),
                0,
            )
            .unwrap();
        a.playing = true;
        a.tick(1001);
        assert!(a.view.caption.is_empty() && a.sound.is_none());
        a.playing = false;
        a.tick(1100);
        assert_eq!(a.view.caption, "本");
        assert!(matches!(a.sound, Some(Sound::Blip)));
        assert!(a.work.is_none() && a.capture.is_none());
        assert_eq!(a.timer.phase, Phase::Running);
    }
    #[test]
    fn low_led_values_still_light_the_correct_ring_channels() {
        let mut a = State::new(Settings::load(&Fake::default()).unwrap(), 1535, false, 0, 1);
        assert!(a.set_led("FFFFFF", 0).is_err());
        a.mount = true;
        a.sleep(0);
        for (s, expected) in [
            ("000001", 1),
            ("010000", 0x800),
            ("000100", 0x20),
            ("FfFfFf", 0x18c3),
            ("000000", 0),
        ] {
            a.set_led(s, 1).unwrap();
            assert_eq!(a.light(2), (expected, 6));
        }
        assert!(a.set_led("+abcde", 1).is_err());
        a.tick(30001);
        assert_eq!(a.light(30001), (0, 0));
        assert!(a.asleep);
    }
    #[test]
    fn sensor_wake_is_local_and_keeps_the_current_turn() {
        let mut s = State::new(Settings::load(&Fake::default()).unwrap(), 1535, false, 0, 1);
        s.cfg.behavior.actions = [2, 3, 3, 4, 2, 0, 6];
        s.sleep(20);
        s.react(0, 2, 100, 5);
        assert!(!s.asleep && !s.busy());
        assert!(!s.view.caption.is_empty());
        let last = s.view.caption.clone();
        s.sleep(200);
        s.react(0, 2, 400, 5);
        assert_ne!(last, s.view.caption);
        s.react(1, 3, 900, 0);
        assert_eq!(s.view.nods, 2);
        s.react(3, 4, 1000, 5);
        assert_eq!(s.view.face, Face::Surprise);
        s.react(6, 6, 1300, 5);
        assert!(s.work.is_none());
        s.react(0, 1, 1500, 5);
        assert!(s.capture.is_none());
        s.begin(Source::Remote, 5, 1600).unwrap();
        s.queue(Work::Once("hello".into()));
        let last = s.view.caption.clone();
        s.react(0, 2, 1700, 1);
        assert_eq!(last, s.view.caption);
        assert!(s.capture.is_none());
        assert!(s.take().is_some());
    }
}
