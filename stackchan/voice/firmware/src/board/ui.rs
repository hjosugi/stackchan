//! K151 touchscreen, face, backlight and sensor dispatch. Never wait for an
//! HTTP response here. SD presence and power are sampled on a separate task.
use super::{
    app, bus, cfg, delay, epoch, faces,
    flash::Flash,
    hardware,
    http::{self, ACCOUNTS},
    lcd::Lcd,
    motor, ms, net,
    sensors::{self, BANK},
    storage,
    sys::esp_random,
    video, MEMORY,
};
use crate::{
    listen::Trigger,
    menu::{Data, Effect, Menu, Page},
    render::{Face, Renderer},
    state::Source,
    timer::{Action, Phase},
    usage, Result,
};
use core::sync::atomic::{AtomicBool, Ordering};
use serde_json::json;

static SPI: AtomicBool = AtomicBool::new(false);
fn data(m: &Menu) -> Data {
    let hw = hardware::INFO.get().with(|s| *s);
    let mut d = Data {
        ready: BANK
            .get()
            .with(|s| core::array::from_fn(|i| s.available(i))),
        power: hw.percent(),
        mv: hw.mv,
        sd_present: hw.sd_present,
        sd: hw.total,
        free: hw.free,
        version: cfg::FIRMWARE_VERSION,
        ip: net::address(),
        face_on: faces::enabled(),
        ..Default::default()
    };
    match m.page {
        Page::Usage => {
            let now = net::now();
            ACCOUNTS.get().with(|a| {
                d.budget = a.ledger.json(now);
                d.totals = a
                    .usage
                    .json(now, &json!({"from":usage::period(now,m.period)}), false)
                    .unwrap_or_default();
            });
        }
        Page::Memory | Page::Entries | Page::Delete | Page::Organize => MEMORY.get().with(|a| {
            d.summary = a.summary();
            if matches!(m.page, Page::Entries | Page::Delete) {
                d.item = a.view(&Flash, m.entry, epoch()).unwrap_or_default()
            }
        }),
        Page::Faces | Page::Confirm => d.faces = faces::names().unwrap_or_default(),
        _ => {}
    }
    d
}
fn press(m: &mut Menu, xy: (u16, u16), t: u32) -> Result<()> {
    let d = data(m);
    let e = app(|a| m.press(a, &d, storage(), xy, t, unsafe { esp_random() }))?;
    match e {
        Effect::None => Ok(()),
        Effect::Forget(id) => MEMORY.get().with(|a| a.forget(&Flash, id)),
        Effect::Organize => MEMORY
            .get()
            .with(|a| a.organize(&Flash, epoch()).map(|_| ())),
        Effect::Toggle(ask) => MEMORY.get().with(|a| a.mode(storage(), ask)),
    }
}

#[derive(Default)]
struct Touch {
    gate: crate::sense::TouchGate,
    at: Option<(u32, (u16, u16))>,
    held: bool,
    menu: Menu,
    last: u32,
    refreshed: u32,
}
impl Touch {
    fn tick(&mut self, t: u32) {
        let mut refresh = false;
        let menu = app(|a| a.menu());
        match self.gate.read(sensors::touch()) {
            Ok(Some(xy)) if self.at.is_none() => {
                self.at = Some((t, xy));
                self.held = t.wrapping_sub(self.last) < 130 || app(|a| a.busy());
            }
            Ok(Some(_))
                if !self.held
                    && !menu
                    && self.at.is_some_and(|(at, _)| t.wrapping_sub(at) >= 700) =>
            {
                self.held = true;
                let _ = motor::command("stop", &json!({}));
                app(|a| self.menu.open(a, t));
                refresh = true;
            }
            Ok(None) => {
                if let Some((_, xy)) = self.at.take() {
                    self.last = t;
                    if !self.held {
                        if menu {
                            if let Err(e) = press(&mut self.menu, xy, t) {
                                app(|a| a.last_error = e)
                            }
                            refresh = true;
                        } else {
                            app(|a| {
                                if a.busy() {
                                    return;
                                }
                                a.wake(t);
                                if a.timer.phase == Phase::Done {
                                    let _ = a.timer.change(Action::Cancel, t);
                                    a.say(t, "", Face::Happy, 1000)
                                } else if a.has(crate::MIC) && a.cfg.behavior.voice & 1 != 0 {
                                    let _ = a.listen(Trigger::Manual, Source::Speech, 0, t);
                                } else {
                                    a.say(t, "", Face::Happy, 1500)
                                }
                            })
                        }
                    }
                }
            }
            Err(_) => {
                // A disappearing controller is not a tap or a confirmation.
                self.at = None;
                self.held = true;
            }
            _ => {}
        }
        if (refresh || t.wrapping_sub(self.refreshed) > 900) && app(|a| a.menu()) {
            let d = data(&self.menu);
            app(|a| {
                if a.menu() {
                    a.view.menu = Some(self.menu.panel(a, &d, t))
                }
            });
            self.refreshed = t;
        }
    }
}

fn events(t: u32) {
    let (b, menu, busy) = app(|a| (a.cfg.behavior, a.menu(), a.busy()));
    let Some((i, choice)) = BANK.get().with(|s| s.next(b, t, menu, busy)) else {
        return;
    };
    app(|a| a.react(i, choice, t, unsafe { esp_random() }))
}

fn autonomy(t: u32, last: &mut u32) {
    let move_head = app(|a| {
        let b = a.cfg.behavior;
        let mode = a.autonomy();
        if mode == 0 {
            *last = t;
            return false;
        }
        if a.ttl != 0 || t.wrapping_sub(*last) < u32::from(b.interval) * 1000 {
            return false;
        }
        *last = t;
        a.view.face = if unsafe { esp_random() } & 1 == 0 {
            Face::Happy
        } else {
            Face::Thinking
        };
        a.view.since = t;
        a.ttl = 2500;
        mode == 2
    });
    if move_head {
        motor::glance(unsafe { esp_random() });
    }
}
pub fn maintenance() -> ! {
    let mut card = hardware::Card::new();
    loop {
        card.poll(SPI.load(Ordering::Acquire));
        http::clock();
        delay(3000)
    }
}
pub fn run(lcd: Option<Lcd>, mut sta: Option<net::Station>) -> ! {
    SPI.store(lcd.is_some(), Ordering::Release);
    let mut renderer = Renderer::default();
    let mut touch = Touch::default();
    let mut usb = super::console::Usb::open();
    let (mut light, mut brightness, mut painted, mut auto) = (None, 0, 0, ms());
    let mut reported = 0;
    loop {
        let t = ms();
        app(|a| a.tick(t));
        if let Some(s) = &mut sta {
            s.poll()
        }
        touch.tick(t);
        usb.tick();
        events(t);
        autonomy(t, &mut auto);
        let (led, n, period) = app(|a| {
            (
                a.mount.then(|| a.light(t)),
                a.brightness(),
                if a.asleep {
                    500
                } else if a.menu() {
                    140
                } else {
                    65
                },
            )
        });
        if brightness != n && bus::brightness(n).is_ok() {
            brightness = n
        }
        if let Some((color, count)) = led.filter(|_| led != light) {
            if bus::leds(color, count).is_ok() {
                light = led
            }
        }
        if t.wrapping_sub(painted) >= period {
            painted = t;
            let mut view = app(|a| a.view.clone());
            if let Some((_, (x, _))) = touch.at {
                view.gaze = (160. - f32::from(x)) * 0.00375
            }
            renderer.render(t, &view);
            if let Some(panel) = &lcd {
                if let Err(e) = panel.flush(&renderer.frame.0) {
                    app(|a| a.last_error = e)
                }
            }
            video::present(&mut renderer.frame);
        }
        if t.wrapping_sub(reported) >= 10000 {
            reported = t;
            super::report(if net::online() { "online" } else { "offline" });
        }
        delay(20u32.saturating_sub(ms().wrapping_sub(t)).max(2))
    }
}
