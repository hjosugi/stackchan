//! Single owner of I2S. A recording belongs to one source and one settings
//! generation. Drop it on a disconnect, policy change or sensor fault.
use super::{
    app, delay, http,
    mic::{self, MicInput, Wake},
    ms,
};
use crate::{
    listen::{self, Detector, Event, Trigger, FRAME, RATE},
    render::Face,
    settings::Mic,
    state::{Sound, Source, Work},
    usage::Outcome,
    Result,
};
use alloc::{format, vec::Vec};

fn play(sound: Sound) -> Result<()> {
    let (rate, pcm) = match sound {
        Sound::Voice(hz, samples) => (hz, samples),
        s => {
            let notes: &[f32] = if matches!(s, Sound::Blip) {
                &[740.]
            } else {
                &[523., 659., 784., 1047.]
            };
            let mut samples = Vec::with_capacity(notes.len() * 1600);
            for freq in notes {
                for i in 0..1600 {
                    let env = (i as f32 / 96.).min(1.) * (1. - i as f32 / 1600.);
                    samples.push(
                        (10000.
                            * env
                            * libm::sinf(core::f32::consts::TAU * freq * i as f32 / RATE as f32))
                            as i16,
                    )
                }
            }
            (RATE as u32, samples)
        }
    };
    mic::play(&pcm, rate, 38, |level| app(|a| a.view.mouth = level))
}

fn calibrate(input: &mut MicInput, m: Mic, g: u32) -> Result<()> {
    let mut frame = [0; FRAME];
    let mut samples = Vec::new();
    samples
        .try_reserve_exact(5 * RATE)
        .map_err(|_| "mic_error")?;
    let mut room = 0;
    let mut peak = 0;
    app(|a| {
        a.stage = "mic_test";
        a.trial.stage = "preparing";
        a.say(ms(), "少し静かにしてね", Face::Neutral, 2000)
    });
    for block in 0..48 + (RATE * 5).div_ceil(FRAME) {
        if app(|a| a.trial.cancelled || g != a.mic_generation) {
            return Err("cancelled");
        }
        if block == 48 {
            room /= 32;
            app(|a| {
                a.trial.room = room;
                a.stage = "mic_record";
                a.trial.stage = "recording";
                let phrase = if a.trial.level_only {
                    "話してね".into()
                } else {
                    format!("{}、おはよう", a.cfg.name)
                };
                a.say(ms(), &phrase, Face::Happy, 5500)
            });
        }
        input.read(&mut frame, m.gain).map_err(|_| "mic_error")?;
        if block >= 16 && listen::flat_line(&frame) {
            return Err("mic_error");
        }
        let v = listen::level(&frame);
        app(|a| {
            a.mic.rms = v;
            a.mic.frames = a.mic.frames.wrapping_add(1);
            a.mic.last_frame = ms()
        });
        if (16..48).contains(&block) {
            room += v
        }
        if block >= 48 {
            peak = peak.max(v);
            samples.extend_from_slice(&frame[..FRAME.min(5 * RATE - samples.len())]);
        }
    }
    app(|a| a.trial.peak = peak);
    let (levels, candidate, range) = listen::compare(&samples, room, m)?;
    app(|a| {
        if a.trial.cancelled || g != a.mic_generation {
            return Err("cancelled");
        }
        a.trial.levels = levels;
        if a.trial.level_only {
            return Err("measured");
        }
        a.trial.stage = "recognizing";
        a.trial.candidate = candidate;
        samples.copy_within(range.clone(), 0);
        samples.truncate(range.len());
        a.queue(Work::Audio(samples, Trigger::Manual, g));
        Ok(())
    })
}

fn fail(reason: &'static str) {
    app(|a| {
        a.mic.running = false;
        a.mic.stalled = true;
        a.mic.ambient.recording = false;
        a.mic.reason = reason;
        a.mic.errors = a.mic.errors.saturating_add(1);
        if a.capture.is_some()
            || a.current == Some(Source::Calibration) && a.trial.stage != "recognizing"
        {
            if a.current == Some(Source::Calibration) {
                a.trial.stage = "mic_error"
            }
            a.finish(
                ms(),
                "マイクを確認してね",
                Default::default(),
                false,
                Some(reason),
            )
        }
    });
}

struct Receiver {
    generation: u32,
    input: MicInput,
    detector: Detector,
    signal: listen::Signal,
    started: Option<u32>,
}
impl Receiver {
    fn new(generation: u32, pdm: bool) -> Result<Self> {
        Ok(Self {
            generation,
            input: MicInput::open(pdm)?,
            detector: Detector::default(),
            signal: listen::Signal::default(),
            started: None,
        })
    }

    fn next(&mut self, m: Mic, model: &mut Option<Wake>) -> Result<()> {
        let mut buf = [0; FRAME];
        self.input.read(&mut buf, m.gain)?;
        let t = ms();
        let d = &mut self.detector;
        let rms = listen::level(&buf);
        let signal = self.signal.update(&buf)?;
        let (trigger, b, idle, g) = app(|a| {
            let b = a.cfg.behavior;
            a.mic.last_frame = t;
            a.mic.frames = a.mic.frames.wrapping_add(1);
            a.mic.rms = rms;
            a.mic.noise = d.noise as u32;
            a.mic.peak = d.peak;
            a.mic.threshold = listen::threshold(m, d.noise);
            if signal == listen::FrameState::Ready {
                a.mic.running = true;
                a.mic.stalled = false;
                a.mic.reason = "";
            } else {
                a.mic.running = false;
            }
            if !a.mic.running || a.capture.is_some() || a.busy() || a.menu() {
                a.mic.ambient.recording = false;
            }
            (
                a.capture,
                b,
                !a.busy() && !a.menu() && a.cooldown == 0,
                a.mic_generation,
            )
        });
        if g != self.generation {
            return Ok(());
        }
        // Avoid feeding a PDM unplug transient, or a recording already in
        // progress when another operation takes ownership, to the next turn.
        if signal != listen::FrameState::Ready {
            if signal == listen::FrameState::Invalid {
                d.clear();
                if let Some(w) = model {
                    w.reset();
                }
                if self.started.is_some() {
                    return Err("no_signal");
                }
            } else if signal == listen::FrameState::Learn {
                d.noise = (rms as f32 + d.noise) * 0.5
            }
            return Ok(());
        }
        if let Some(trigger) = trigger {
            let start = *self.started.get_or_insert_with(|| {
                d.clear();
                app(|a| {
                    if a.capture == Some(trigger) {
                        a.say(
                            t,
                            "どうぞ…",
                            Face::Happy,
                            u32::from(m.max) + u32::from(m.wait),
                        );
                    }
                });
                t
            });
            let event = d.push(&buf, m);
            if !d.recording() && t.wrapping_sub(start) >= u32::from(m.wait)
                || matches!(event, Event::Ready | Event::Noise | Event::Discarded)
            {
                let audio = if event == Event::Ready {
                    d.finish(trigger, b)
                } else {
                    None
                };
                let empty = audio.is_none();
                app(|a| {
                    if a.capture != Some(trigger) {
                        return;
                    }
                    a.capture = None;
                    if let Some(samples) =
                        audio.filter(|_| g == a.mic_generation && trigger.permitted(a.cfg.behavior))
                    {
                        a.queue(Work::Audio(samples, trigger, g));
                    } else {
                        a.finish(
                            t,
                            "聞こえなかったよ",
                            Default::default(),
                            false,
                            Some("no_voice"),
                        )
                    }
                });
                if empty {
                    http::note(if event == Event::Noise {
                        Outcome::Noise
                    } else {
                        Outcome::Short
                    })
                }
                self.started = None;
                d.clear();
                if let Some(w) = model {
                    w.reset()
                }
            }
            return Ok(());
        }
        self.started = None;
        if !idle {
            d.clear();
            return Ok(());
        }
        if model.as_mut().is_some_and(|w| w.hear(&buf)) {
            d.clear();
            app(|a| {
                if a.mic_generation == g && a.listen(Trigger::Wake, Source::Speech, 0, t).is_ok() {
                    a.mic.hits = a.mic.hits.saturating_add(1);
                    a.mic.detected = t;
                }
            });
            return Ok(());
        }
        if !b.ambient() {
            // Still track quiet-room levels for the first frame after a trigger.
            if rms < listen::threshold(m, d.noise) {
                d.noise += (rms as f32 - d.noise) / 16.
            }
            return Ok(());
        }
        let threshold = listen::threshold(m, d.noise);
        let event = d.push(&buf, m);
        app(|a| {
            if a.mic_generation == g && !a.busy() && !a.menu() {
                a.mic.ambient.note(t, d, threshold, &event);
            }
        });
        match event {
            Event::Ready => app(|a| {
                let trigger = if a.follow.valid(b, t) {
                    Trigger::Follow
                } else {
                    Trigger::Ambient
                };
                if let Some(samples) = d.finish(trigger, a.cfg.behavior) {
                    if a.mic_generation == g
                        && a.cooldown == 0
                        && a.begin(Source::Speech, 0, t).is_ok()
                    {
                        a.queue(Work::Audio(samples, trigger, g))
                    }
                }
            }),
            event @ (Event::Noise | Event::Discarded) => {
                http::note(if event == Event::Noise {
                    Outcome::Noise
                } else {
                    Outcome::Short
                });
                d.clear();
            }
            _ => {}
        }
        Ok(())
    }
}

pub fn run() -> ! {
    let mut rx: Option<Receiver> = None;
    let mut wake = None;
    let mut load_at = None;
    loop {
        let (sound, active, calibration, g, m, live) = app(|a| {
            let sound = a.sound.take();
            if sound.is_some() {
                a.playing = true
            }
            let live = a.has(crate::LIVE_VOICE) && a.cfg.behavior.voice & 2 != 0;
            let trial = a.current == Some(Source::Calibration) && a.trial.stage != "recognizing";
            let active = trial || a.capture.is_some() || (!a.busy() && !a.menu() && live);
            (sound, active, trial, a.mic_generation, a.cfg.mic, live)
        });
        if rx
            .as_ref()
            .is_some_and(|r| !active || g != r.generation || sound.is_some())
        {
            if app(|a| {
                a.mic.running = false;
                a.mic.ambient.recording = false;
                a.capture.is_some()
                    && rx
                        .as_ref()
                        .is_some_and(|r| r.generation != a.mic_generation)
            }) {
                app(|a| a.finish(ms(), "", Default::default(), false, Some("voice_changed")))
            }
            rx = None;
            if let Some(w) = &mut wake {
                Wake::reset(w)
            }
        }
        if let Some(s) = sound {
            let result = play(s);
            delay(220);
            app(|a| {
                a.view.mouth = 0;
                a.playing = false;
                if let Err(e) = result {
                    a.last_error = e
                }
            });
            continue;
        }
        if !active {
            delay(25);
            continue;
        }
        if live && wake.is_none() && load_at.is_none_or(|t| ms().wrapping_sub(t) > 30000) {
            load_at = Some(ms());
            wake = Wake::open();
            app(|a| a.mic.model = wake.is_some());
        }
        if rx.is_none() {
            match Receiver::new(g, m.pdm) {
                Ok(r) => rx = Some(r),
                Err(reason) => {
                    fail(reason);
                    delay(1500);
                    continue;
                }
            }
        }
        let r = rx.as_mut().unwrap();
        if calibration {
            if let Err(stage) = calibrate(&mut r.input, m, g) {
                app(|a| {
                    a.trial.stage = if a.trial.cancelled {
                        "cancelled"
                    } else {
                        stage
                    };
                    a.finish(ms(), "テスト終了", Default::default(), false, None)
                });
            }
            rx = None;
            app(|a| a.mic.running = false);
            if let Some(w) = &mut wake {
                w.reset()
            }
        } else if let Err(reason) = r.next(m, &mut wake) {
            rx = None;
            if let Some(w) = &mut wake {
                w.reset()
            }
            fail(reason);
            delay(1500);
        }
    }
}
