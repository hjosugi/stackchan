//! Shared, authenticated command dispatcher. Only the short dispatch phase
//! runs on the HTTP task. BLE submits envelopes to a task, not the host stack.
use super::{
    app, cfg, epoch,
    flash::Flash,
    hardware,
    http::{self, ACCOUNTS},
    motor, ms, net,
    sensors::BANK,
    storage,
    sys::*,
    video, BYTE, EXTERNAL, HISTORY, MEMORY,
};
use crate::{
    listen::Trigger,
    number,
    render::Face,
    state::{Sound, Source, Work},
    wire, Result,
};
use alloc::{vec, vec::Vec};
use core::{
    ffi::{c_void, CStr},
    mem::zeroed,
    ptr,
};
use serde_json::{json, Value};

fn status(t: u32) -> Value {
    let mut v = motor::state().json();
    let sys = app(|a| {
        json!({
            "voice_agent":true,"version":cfg::FIRMWARE_VERSION,"build_id":cfg::BUILD_ID,
            "timer_rev":a.timer.revision,"plugins_mask":a.plugins,"microphone_running":a.mic.running,
            "hands_free":a.cfg.behavior.voice&2!=0,"wake_word":a.hearing(),"wake_hits":a.mic.hits,
            "loop_age_ms":crate::elapsed(t,a.beat),"loop_stage":if a.mic.ambient.recording {"record"}else{a.stage},"menu_open":a.menu(),
            "asleep":a.asleep,"speech_visible":!a.asleep&&a.ttl!=0,"wifi_connected":net::online(),"wifi_ip":net::address()
        })
    });
    v.as_object_mut()
        .unwrap()
        .append(&mut sys.as_object().unwrap().clone());
    v
}
fn diagnostics(t: u32) -> Value {
    let camera = video::ready();
    app(|a| {
        json!({"engine":"rust","ble":super::ble::ACTIVE.load(core::sync::atomic::Ordering::Acquire),"ram_free":unsafe{heap_caps_get_free_size(2048|BYTE)},
        "ram_block":unsafe{heap_caps_get_largest_free_block(2048|BYTE)},"psram_free":unsafe{heap_caps_get_free_size(EXTERNAL)},
        "clock":epoch()!=0,"camera":camera,"mount":a.mount,"frames":a.mic.frames,"frame_age":crate::elapsed(t,a.mic.last_frame),
        "rms":a.mic.rms,"noise":a.mic.noise,"peak":a.mic.peak,"threshold":a.mic.threshold,"stalled":a.mic.stalled,
        "mic_error":a.mic.reason,"read_errors":a.mic.errors,"last_error":a.last_error,"uptime_ms":t})
    })
}
fn dispatch(op: &str, v: &Value, id: u32) -> Result<Value> {
    let t = ms();
    let n = |field: &str| number(&v[field]).ok_or("invalid_argument");
    match op {
        "status" => Ok(status(t)),
        "diagnostics" => Ok(diagnostics(t)),
        "stacks" => Ok(super::rt::margins()),
        "stop" | "heartbeat" | "home" | "move" | "move_axis" => {
            if op != "heartbeat" {
                app(|a| {
                    a.paused = true;
                    if op != "stop" {
                        a.wake(t)
                    }
                })
            }
            motor::command(op, v)?;
            Ok(status(ms()))
        }
        "sleep" | "wake" | "autonomy_pause" | "autonomy_resume" => {
            app(|a| {
                match op {
                    "sleep" => {
                        if a.menu() {
                            return Err("menu_open");
                        }
                        if a.busy() {
                            return Err("busy");
                        }
                        a.sleep(t)
                    }
                    "wake" => a.wake(t),
                    "autonomy_pause" => a.paused = true,
                    _ => {
                        if !a.has(crate::AUTONOMY) || a.cfg.behavior.auto == 0 {
                            return Err("feature_not_installed");
                        }
                        a.wake(t);
                        a.paused = false
                    }
                }
                Ok(())
            })?;
            if op == "sleep" {
                motor::command("stop", v)?;
            }
            Ok(status(ms()))
        }
        "timer" => app(|a| a.timer.remote(v, t, a.mount)),
        "create_reminder" | "get_reminders" | "stop_reminder" => {
            app(|a| a.reminders.command(op, v, ms()))
        }
        "hardware" => {
            let mut snapshot = hardware::INFO.get().with(|s| s.json());
            snapshot["sd_io_error"] = super::card::failed().into();
            Ok(snapshot)
        }
        "sensors" | "sensor_test" => {
            if op == "sensor_test" {
                app(|a| {
                    if a.menu() {
                        Err("menu_open")
                    } else if a.busy() {
                        Err("busy")
                    } else {
                        Ok(())
                    }
                })?;
                BANK.get()
                    .with(|s| s.test(wire::text(v, "event", 16)?, t))?;
            }
            Ok(BANK.get().with(|s| s.json(t)))
        }
        "assistant_settings" | "assistant_config" | "speaker" | "screen_settings"
        | "screen_config" | "mic_settings" | "mic_config" | "mic_calibrate" | "mic_cancel"
        | "behavior_settings" | "behavior_config" => app(|a| a.configure(storage(), op, v, id, t)),
        "device_update" | "device_update_ack" => app(|a| a.plugin.command(v)),
        "usage" | "listening_stats" => ACCOUNTS
            .get()
            .with(|a| a.usage.json(net::now(), v, op == "listening_stats")),
        "budget" => Ok(ACCOUNTS.get().with(|a| a.ledger.json(net::now()))),
        "history" => {
            if cfg::PLUGINS & crate::HISTORY == 0 {
                return Err("feature_not_installed");
            }
            let i = n("index")?;
            if i >= 4 {
                return Err("invalid_history_index");
            }
            Ok(HISTORY.get().with(|h| h.history(i as usize)))
        }
        "memory" | "memory_delete" | "memory_summary" | "memory_organize" | "memory_config"
        | "brain" => {
            if cfg::PLUGINS & crate::MEMORY == 0 {
                return Err("feature_not_installed");
            }
            MEMORY.get().with(|a| {
                let mut removed = None;
                match op {
                    "memory_config" => {
                        let val = n("organize_mode")?;
                        if val > 1 {
                            return Err("invalid_organize_mode");
                        }
                        a.mode(storage(), val == 1)?;
                        return Ok(a.summary());
                    }
                    "memory_summary" => return Ok(a.summary()),
                    "brain" => return Ok(a.brain.json()),
                    "memory_delete" => a.forget(&Flash, n("entry_id")?)?,
                    "memory_organize" => removed = Some(a.organize(&Flash, epoch())?),
                    _ => {
                        if n("index")? as usize >= crate::memory::CAPACITY {
                            return Err("invalid_memory_index");
                        }
                    }
                }
                let mut view =
                    a.view(&Flash, number(&v["index"]).unwrap_or(0) as usize, epoch())?;
                if let Some(x) = removed {
                    view["removed"] = x.into()
                }
                Ok(view)
            })
        }
        "agent_reply" | "agent_take" => app(|a| a.agent(v, t)),
        "chat_reset" => {
            app(|a| a.reset())?;
            HISTORY.get().with(|h| h.reset(storage()))?;
            http::reset_session();
            Ok(app(|a| a.chat()))
        }
        "chat_status" => Ok(app(|a| a.chat())),
        "chat" | "chat_once" | "speak" | "listen" => app(|a| {
            if !a.has(crate::CHAT) {
                return Err("feature_not_installed");
            }
            if op == "listen" {
                a.listen(Trigger::Manual, Source::Transcribe, id, t)?
            } else {
                let speak = op == "speak";
                let text = wire::text(v, "text", if speak { 240 } else { 280 })?.into();
                if speak && (a.local || !http::CHAT.abacus()) {
                    return Err("tts_unavailable");
                }
                a.begin(if speak { Source::Read } else { Source::Remote }, id, t)?;
                a.queue(if speak {
                    Work::Speak(text)
                } else if op == "chat_once" {
                    Work::Once(text)
                } else {
                    Work::Text(text)
                })
            }
            Ok(a.chat())
        }),
        "set_led" | "sound" | "notify" | "set_face" => app(|a| {
            if a.menu() {
                return Err("menu_open");
            }
            match op {
                "set_led" => a.set_led(wire::text(v, "rgb", 6)?, t)?,
                "sound" => {
                    if a.busy() {
                        return Err("busy");
                    }
                    a.sound = Some(match wire::text(v, "sound", 16)? {
                        "blip" => Sound::Blip,
                        "arpeggio" => Sound::Arpeggio,
                        _ => return Err("invalid_sound"),
                    })
                }
                "notify" => a.say(t, wire::text(v, "text", 384)?, Face::Happy, 14000),
                _ => {
                    let face = Face::parse(wire::text(v, "face", 16)?).ok_or("invalid_face")?;
                    a.say(t, "", face, 6000)
                }
            }
            Ok(json!({}))
        }),
        _ => Err("unknown_operation"),
    }
}
pub fn command(b: &[u8]) -> (bool, Vec<u8>) {
    wire::handle(b, cfg::REMOTE_TOKEN, dispatch)
}

unsafe fn response(r: *mut httpd_req_t, status: &CStr, kind: &CStr, body: &[u8]) -> i32 {
    unsafe {
        httpd_resp_set_status(r, status.as_ptr());
        httpd_resp_set_type(r, kind.as_ptr());
        httpd_resp_set_hdr(r, c"Cache-Control".as_ptr(), c"no-store".as_ptr());
        httpd_resp_send(r, body.as_ptr().cast(), body.len() as isize)
    }
}
unsafe extern "C" fn incoming(r: *mut httpd_req_t) -> i32 {
    unsafe {
        let n = (*r).content_len;
        if !(1..=wire::MAX).contains(&n) {
            response(
                r,
                c"400 Bad Request",
                c"application/json",
                &wire::reply(0, Err("invalid_json")),
            );
            return -1;
        }
        let mut b = vec![0u8; n];
        let mut pos = 0;
        while pos < n {
            let count = httpd_req_recv(r, b[pos..].as_mut_ptr().cast(), n - pos);
            if count <= 0 {
                return -1;
            }
            pos += count as usize;
        }
        let (_, out) = command(&b);
        response(r, c"200 OK", c"application/json", &out)
    }
}
unsafe extern "C" fn frame(r: *mut httpd_req_t) -> i32 {
    unsafe {
        let mut key = [0u8; 65];
        let header = c"X-Stackchan-Key".as_ptr();
        if httpd_req_get_hdr_value_len(r, header) != 64
            || httpd_req_get_hdr_value_str(r, header, key.as_mut_ptr().cast(), 65) != 0
            || !wire::authorized(&key[..64], cfg::REMOTE_TOKEN)
        {
            return response(r, c"403 Forbidden", c"text/plain", b"forbidden");
        }
        let image = if (*r).user_ctx.is_null() {
            video::screen()
        } else {
            video::capture(false)
        };
        match image {
            Ok(j) => response(r, c"200 OK", c"image/jpeg", &j),
            Err(_) => response(r, c"503 Service Unavailable", c"text/plain", b"unavailable"),
        }
    }
}
pub fn start(video: bool) -> Result<()> {
    unsafe {
        let mut h = ptr::null_mut();
        let mut cfg = SDK_HTTPD;
        cfg.task_caps = EXTERNAL | BYTE;
        cfg.stack_size = if video { 14336 } else { 24576 };
        cfg.lru_purge_enable = true;
        cfg.max_open_sockets = if video { 2 } else { 4 };
        cfg.recv_wait_timeout = 2;
        cfg.send_wait_timeout = 2;
        if video {
            cfg.server_port = 8081;
            cfg.ctrl_port = 32769
        }
        if httpd_start(&mut h, &cfg) != 0 {
            return Err("httpd");
        }
        let mut uri: httpd_uri_t = zeroed();
        if video {
            uri.method = HTTP_GET;
            uri.handler = Some(frame);
            uri.uri = c"/face.jpg".as_ptr();
            if httpd_register_uri_handler(h, &uri) != 0 {
                return Err("preview_http");
            }
            uri.uri = c"/camera.jpg".as_ptr();
            uri.user_ctx = ptr::dangling_mut::<c_void>();
        } else {
            uri.method = HTTP_POST;
            uri.handler = Some(incoming);
            uri.uri = c"/api/remote".as_ptr()
        }
        if httpd_register_uri_handler(h, &uri) == 0 {
            Ok(())
        } else {
            Err("register_http")
        }
    }
}
