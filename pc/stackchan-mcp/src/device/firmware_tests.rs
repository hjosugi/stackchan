//! Cross the real AKFW wire boundary on a host. No credentials, radio or actuators.
use super::*;
use crate::catalog;
use akfw::{motion::Motion, sense, settings::Settings, state::State, wire};
use std::future::ready;

struct Board {
    state: State,
    neck: Motion,
    seq: u32,
}

impl Board {
    fn new() -> Self {
        let settings = Settings {
            name: "stack".into(),
            mic: Default::default(),
            screen: Default::default(),
            behavior: Default::default(),
            revision: [1; 3],
        };
        let mut state = State::new(settings, 1535, false, 0, 8);
        state.mount = true;
        let mut neck = Motion::new();
        neck.ready = true;
        Self {
            state,
            neck,
            seq: 999_999_999,
        }
    }

    fn send(&mut self, cmd: Value) -> Result<Value> {
        // Use an ephemeral fixture. The transport id and the reminder id
        // deliberately belong to very different number ranges.
        let key = "0".repeat(64);
        self.seq += 1;
        let data = encode(cmd, self.seq, &key)?;
        let (authorized, reply) = wire::handle(&data, &key, |op, v, id| {
            assert_eq!(id, self.seq);
            assert!(v.get("token").is_none());
            match op {
                "status" => Ok(self.neck.json()),
                "move_axis" | "move" | "home" | "stop" => {
                    self.neck.request(op, v, 1, false)?;
                    Ok(self.neck.json())
                }
                "timer" => self.state.timer.remote(v, 1, true),
                "set_led" => {
                    self.state.set_led(wire::text(v, "rgb", 6)?, 1)?;
                    Ok(json!({}))
                }
                _ => self.state.reminders.command(op, v, 1),
            }
        });
        assert!(authorized && reply.len() <= wire::MAX);
        decode(&reply, self.seq, &key)
    }
    async fn robot(&mut self, op: &str, args: Value) -> Result<Value> {
        let full = format!("self.robot.{op}");
        let e = catalog::select(&["--robot".into()])
            .unwrap()
            .into_iter()
            .find(|e| e.name == full)
            .unwrap();
        let mut r = self.send(Value::Object(
            e.validate(args.as_object().unwrap().clone())?,
        ))?;
        if e.op == "get_reminders" {
            r = Device::reminders(r, |q| ready(self.send(q))).await?;
        }
        Ok(robot_result(e.op, r)?.structured_content.unwrap())
    }
}

fn packet(name: &str, args: Value) -> Value {
    let flags = ["--desk", "--settings", "--control", "--chat", "--voice"].map(String::from);
    let entry = catalog::select(&flags)
        .unwrap()
        .into_iter()
        .find(|e| e.name == name)
        .unwrap();
    Value::Object(entry.validate(args.as_object().unwrap().clone()).unwrap())
}

#[test]
fn desk_controls_keep_timer_and_motion_independent() {
    let mut b = Board::new();
    let status = b.send(packet("timer_status", json!({}))).unwrap();
    let revision = &status["revision"];
    let start = b
        .send(packet(
            "timer_start",
            json!({"revision":revision,"seconds":86400,"label":"朝".repeat(24)}),
        ))
        .unwrap();
    assert_eq!(start["duration_ms"], 86_400_000);
    let change = |rev: &Value| packet("timer_change", json!({"action":"cancel","revision":rev}));
    assert!(b.send(change(revision)).is_err());
    let movement = packet("move_head", json!({"yaw":-60,"pitch":75,"speed":5}));
    assert_eq!(b.send(movement).unwrap()["active"], true);
    assert_eq!(b.send(packet("stop", json!({}))).unwrap()["active"], false);
    assert_eq!(
        b.send(packet("timer_status", json!({}))).unwrap()["state"],
        "running"
    );
    assert_eq!(b.send(change(&start["revision"])).unwrap()["state"], "idle");
}

#[test]
fn saved_pdm_settings_and_japanese_text_fit_the_wire() {
    let mut cfg = Board::new().state.cfg;
    cfg.mic.pdm = true;
    cfg.mic.gain = 225;
    cfg.mic.sensitivity = 5;
    cfg.behavior.voice = 3;
    cfg.behavior.wake_only = true;
    let key = "a".repeat(64);
    for (name, args) in [
        ("mic_config", cfg.mic.json()),
        ("screen_config", cfg.screen.json()),
        ("behavior_config", cfg.behavior.json()),
        ("notify", json!({"text":"桜".repeat(128)})),
        ("chat_once", json!({"text":"桜".repeat(80)})),
        ("speak", json!({"text":"桜".repeat(80)})),
    ] {
        let command = packet(name, args);
        let data = encode(command.clone(), u32::MAX, &key).unwrap();
        let (authorized, reply) = wire::handle(&data, &key, |op, v, id| {
            assert_eq!(op, name);
            assert_eq!(id, u32::MAX);
            let mut expected = command;
            expected["id"] = id.into();
            assert_eq!(v, &expected);
            Ok(json!({}))
        });
        assert!(authorized && decode(&reply, u32::MAX, &key).is_ok());
    }
}

#[test]
fn sensor_test_requires_the_right_sensor_even_when_the_client_is_connected() {
    let mut s = sense::Sensors::default();
    let mut b = Board::new().state.cfg.behavior;
    b.actions = [1; 7];
    b.wake_only = true;
    for key in sense::KEYS {
        let cmd = packet("sensor_test", json!({"event":key}));
        assert_eq!(
            s.test(wire::text(&cmd, "event", 16).unwrap(), 0),
            Err("sensor_unavailable")
        );
    }
    for now in [10, 1010] {
        s.head(Some(0), now);
        s.accel(Some(1.), now);
        s.light(Some((1, 100.)), now);
    }
    for (i, key) in sense::KEYS.into_iter().enumerate() {
        s.test(key, 1100).unwrap();
        // Only a deliberate head gesture may ask to record in wake-only mode.
        assert_eq!(
            s.next(b, 1100, false, false),
            Some((i, if i < 3 { 1 } else { 2 }))
        );
    }
    s.test("head_tap", 1200).unwrap();
    s.head(None, 1201);
    assert_eq!(s.next(b, 1202, false, false), None);
    assert!(s.test("head_tap", 1202).is_err());
    assert!(s.test("shake", 1202).is_ok());
}

#[tokio::test]
async fn two_maximum_size_messages_can_be_listed_and_individually_cancelled() {
    let mut board = Board::new();
    let quote = "\"\\".repeat(60);
    let jp = "時".repeat(40);
    let mut a = 0;
    for (i, msg) in [&quote, &jp].into_iter().enumerate() {
        let v = board
            .robot("create_reminder", json!({"message":msg,"repeat":i==0}))
            .await
            .unwrap();
        if i == 0 {
            a = v["id"].as_u64().unwrap()
        }
    }
    let all = board.robot("get_reminders", json!({})).await.unwrap();
    let items = all["reminders"].as_array().unwrap();
    assert_eq!(items.len(), 2);
    assert_eq!(items[0]["message"], quote);
    assert_eq!(items[1]["message"], jp);
    let old = board.send(json!({"op":"get_reminders"})).unwrap();
    assert_eq!(
        board.robot("stop_reminder", json!({"id":a})).await.unwrap(),
        json!({"ok":true})
    );
    assert!(
        Device::reminders(old, |q| ready(board.send(q)))
            .await
            .is_err()
    );
    assert!(board.robot("stop_reminder", json!({"id":a})).await.is_err());
    board.state.tick(60001);
    assert_eq!(board.state.view.caption, jp);
    assert_eq!(
        board.robot("get_reminders", json!({})).await.unwrap(),
        json!({"reminders":[]})
    );
    assert!(board.state.work.is_none());
}

#[tokio::test]
async fn factory_tools_use_real_device_bounds_and_keep_the_desk_timer() {
    let mut b = Board::new();
    let rev = b.state.timer.revision;
    b.send(json!({"op":"timer","action":"start","seconds":60,"label":"","revision":rev}))
        .unwrap();
    b.robot("set_led_color", json!({"blue":168})).await.unwrap();
    assert_eq!(b.state.light(20), (3, 6));
    assert_eq!(
        b.robot("get_head_angles", json!({})).await.unwrap(),
        json!({"yaw":0,"pitch":0})
    );
    assert!(
        b.robot("set_head_angles", json!({"pitch":90}))
            .await
            .is_err()
    );
    assert!(!b.neck.active);
    b.robot("set_head_angles", json!({"pitch":40}))
        .await
        .unwrap();
    assert!(b.neck.active);
    assert_eq!(b.state.timer.revision, rev + 1);
}
