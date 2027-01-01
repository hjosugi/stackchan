//! A regular file as STACKCHAN_HOME keeps normal tests offline even when
//! paired. The ignored live test also requires the explicit Taskfile opt-in.
use serde_json::{Value, json};
use std::{
    collections::BTreeSet,
    io::{BufRead, BufReader, Write},
    process::{Child, Command, Stdio},
    sync::mpsc::{self, Receiver},
    thread,
    time::{Duration, Instant},
};

fn command() -> Command {
    let mut cmd = Command::new(env!("CARGO_BIN_EXE_stackchan-mcp"));
    cmd.env(
        "STACKCHAN_HOME",
        concat!(env!("CARGO_MANIFEST_DIR"), "/Cargo.toml"),
    );
    cmd
}

struct Client {
    child: Child,
    responses: Receiver<String>,
    next_id: u32,
}

impl Drop for Client {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}
impl Client {
    fn open(args: &[&str]) -> Self {
        Self::launch(command().args(args))
    }
    fn launch(cmd: &mut Command) -> Self {
        let mut child = cmd
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()
            .unwrap();
        let stream = child.stdout.take().unwrap();
        let (tx, responses) = mpsc::sync_channel(2);
        thread::spawn(move || {
            for line in BufReader::new(stream).lines() {
                if tx.send(line.unwrap()).is_err() {
                    break;
                }
            }
        });
        let mut client = Self {
            child,
            responses,
            next_id: 0,
        };
        let init = client.request(
            "initialize",
            json!({
                "protocolVersion":"2025-11-25", "capabilities":{},
                "clientInfo":{"name":"akfw-stdio-test","version":"1"}
            }),
        );
        let cfg = &init["result"];
        assert_eq!(cfg["serverInfo"]["name"], "stackchan-mcp");
        assert_eq!(cfg["serverInfo"]["version"], env!("CARGO_PKG_VERSION"));
        assert!(cfg["capabilities"]["tools"].is_object());
        client.send(json!({"jsonrpc":"2.0","method":"notifications/initialized"}));
        client
    }
    fn send(&mut self, message: Value) {
        let stream = self.child.stdin.as_mut().unwrap();
        writeln!(stream, "{message}").unwrap();
        stream.flush().unwrap();
    }
    fn request(&mut self, method: &str, params: Value) -> Value {
        self.next_id += 1;
        self.send(json!({"jsonrpc":"2.0","method":method,"id":self.next_id,"params":params}));
        // A live read may spend up to four seconds each on mDNS and HTTP.
        let line = self
            .responses
            .recv_timeout(Duration::from_secs(10))
            .unwrap();
        let msg: Value = serde_json::from_str(&line).expect("only JSON-RPC goes to stdout");
        assert_eq!(msg["jsonrpc"], "2.0");
        assert_eq!(msg["id"], self.next_id);
        msg
    }
    fn call(&mut self, name: &str, arguments: Value) -> Value {
        self.request("tools/call", json!({"name":name,"arguments":arguments}))
    }
    fn list(&mut self) -> Vec<Value> {
        let response = self.request("tools/list", json!({}));
        let tools = response["result"]["tools"].as_array().unwrap();
        let mut names = BTreeSet::new();
        for tool in tools {
            assert!(names.insert(tool["name"].as_str().unwrap()));
            let schema = &tool["inputSchema"];
            assert_eq!(schema["type"], "object");
            assert_eq!(schema["additionalProperties"], false);
            for key in schema["required"].as_array().unwrap() {
                assert!(schema["properties"].get(key.as_str().unwrap()).is_some());
            }
            for name in ["token", "op", "host", "url", "api_key"] {
                assert!(schema["properties"].get(name).is_none());
            }
            // Only the official reminder ID is public. The envelope's
            // sequence number is always allocated internally.
            assert_eq!(
                schema["properties"].get("id").is_some(),
                tool["name"] == "self.robot.stop_reminder"
            );
        }
        tools.clone()
    }
    fn close(mut self) {
        drop(self.child.stdin.take());
        for _ in 0..200 {
            if let Some(exit) = self.child.try_wait().unwrap() {
                assert!(exit.success());
                return;
            }
            thread::sleep(Duration::from_millis(10));
        }
        panic!("stdin EOF must stop the server");
    }
}

fn counter(data: &Value, key: &str) -> u32 {
    u32::try_from(data[key].as_u64().expect("Missing counter")).expect("Invalid counter")
}

// Compare adjacent samples, including across the 49-day ESP millisecond wrap.
fn progressing(previous: u32, current: u32, wall: Duration) -> bool {
    let delta = current.wrapping_sub(previous);
    delta != 0 && u128::from(delta).abs_diff(wall.as_millis()) < 2_000
}

#[test]
fn uptime_accepts_rollover_and_rejects_stalls_and_reboots() {
    let minute = Duration::from_secs(60);
    assert!(progressing(u32::MAX - 49_999, 10_000, minute));
    assert!(!progressing(3_600_000, 5_000, minute));
    assert!(!progressing(500, 1_200, minute));
    assert!(!progressing(50, 50, Duration::from_secs(1)));
}

fn listening(s: &Value) -> bool {
    s["microphone_running"] == true
        && s["menu_open"] == false
        && matches!(
            s["wake_word"].as_str(),
            Some("trigger" | "device" | "transcription")
        )
}

fn report_sensors(sensors: &Value) {
    for name in ["head", "imu", "light"] {
        let ready = sensors[format!("{name}_ready")]
            .as_bool()
            .expect("Sensor state missing");
        print!("{name}_ready={ready} ");
        if let Some(errors) = sensors[format!("{name}_errors")].as_u64() {
            print!("{name}_errors={errors} ");
        }
    }
    println!("head_reads={}", counter(sensors, "head_reads"));
}

#[test]
#[ignore = "paired hardware only, use task stackchan:mcp:verify"]
fn paired_read_only() {
    let duration = std::env::var_os("AKFW_VERIFY_SECONDS").map_or(Duration::ZERO, |v| {
        let seconds: u64 = v
            .to_str()
            .unwrap()
            .parse()
            .expect("Expected a duration in seconds");
        assert!((1..=86400).contains(&seconds), "Choose 1 to 86400 seconds");
        Duration::from_secs(seconds)
    });
    let home = std::path::PathBuf::from(
        std::env::var_os("AKFW_VERIFY_HOME").expect("Use task stackchan:mcp:verify"),
    );
    let receipt: Value = serde_json::from_slice(
        &std::fs::read(home.join("packages/stackchan-voice.json"))
            .expect("No local installation record"),
    )
    .expect("Invalid installation record");
    assert_eq!(receipt["runtime"], "rust");
    let mut c = Client::launch(command().env("STACKCHAN_HOME", home));
    let tools = c.list();
    // Never call a dynamically advertised tool. Check its annotations too.
    let mut read = |name: &str| {
        let tool = tools
            .iter()
            .find(|t| t["name"] == name)
            .expect("Tool missing");
        assert_eq!(tool["annotations"]["readOnlyHint"], true, "{name}");
        let mut result = c.call(name, json!({}));
        let data = result["result"]["structuredContent"].take();
        assert!(data["ok"] == true, "Device read failed for {name}");
        data
    };
    let status = read("status");
    assert!(
        status["build_id"].is_string() && status["build_id"] == receipt["source_id"],
        "Device does not match installed build"
    );
    assert!(status["version"].is_string() && status["version"] == receipt["version"]);
    let mut was_listening = listening(&status);
    let mut start = read("diagnostics");
    let began = Instant::now();
    let mut previous = began;
    assert_eq!(start["engine"], "rust");
    report_sensors(&read("sensors"));
    let budget = read("budget");
    assert!(budget["rust_ok"] == true, "Budget self-test failed");
    if let Some(week) = budget["week_limit"].as_f64() {
        assert!(week > 0. && budget["month_limit"].as_f64() == Some(4. * week));
        println!("week={week} cycle={}", 4. * week);
    }
    for name in [
        "hardware",
        "mic_settings",
        "screen_settings",
        "behavior_settings",
        "usage",
        "listening_stats",
        "timer_status",
    ] {
        read(name);
    }
    loop {
        let margins = read("stacks");
        let minimum = margins
            .as_object()
            .unwrap()
            .iter()
            .filter(|(key, _)| key.as_str() != "id")
            .filter_map(|(_, n)| n.as_u64())
            .min()
            .expect("Missing stack margins");
        assert!(minimum > 0, "Task stack exhausted");
        let end = read("diagnostics");
        let now = Instant::now();
        let uptime = counter(&end, "uptime_ms");
        assert!(
            progressing(counter(&start, "uptime_ms"), uptime, now - previous),
            "Device restarted or stopped during check"
        );
        let active = listening(&read("status"));
        let frames = counter(&end, "frames");
        if was_listening && active {
            assert!(
                end["stalled"] == false && frames != counter(&start, "frames"),
                "Wake input stalled"
            );
        }
        println!(
            "uptime_ms={uptime} frames={frames} read_errors={} min_stack={minimum} memory_free={} listening={active}",
            counter(&end, "read_errors"),
            counter(&end, "ram_free")
        );
        let left = duration.saturating_sub(now - began);
        if left.is_zero() {
            break;
        }
        previous = now;
        start = end;
        was_listening = active;
        thread::sleep(left.min(Duration::from_secs(60)));
        report_sensors(&read("sensors"));
    }
    c.close();
}

#[test]
fn default_reader_rejects_unavailable_operations_and_recovers_after_errors() {
    let mut c = Client::open(&[]);
    let tools = c.list();
    assert_eq!(tools.len(), 12);
    for t in tools {
        assert_eq!(t["annotations"]["readOnlyHint"], true);
        assert_eq!(t["annotations"]["destructiveHint"], false);
        assert_eq!(t["annotations"]["openWorldHint"], false);
    }
    for (name, v) in [
        ("listen", json!({})),
        ("chat_once", json!({"text":"test"})),
        ("status", json!({"token":"not-a-credential"})),
        ("usage", json!({"from":20270229})),
        ("listening_stats", json!({"from":20270101,"to":20261231})),
        ("usage", json!({"to":20260230})),
    ] {
        let response = c.call(name, v);
        assert_eq!(response["error"]["code"], -32602, "{name}");
        assert!(!response.to_string().contains("not-a-credential"));
    }
    for (name, args) in [("status", json!({})), ("usage", json!({"from":20280229}))] {
        let failure = c.call(name, args);
        assert_eq!(failure["result"]["isError"], true);
        assert!(!failure.to_string().contains(env!("CARGO_MANIFEST_DIR")));
    }
    c.close();
}

#[test]
fn capabilities_compose_and_types_are_checked_before_device_access() {
    let mut c = Client::open(&["--control", "--settings"]);
    assert!(
        !c.list()
            .iter()
            .any(|t| t["name"] == "behavior_config" || t["name"] == "sensor_test")
    );
    c.close();
    let mut c = Client::open(&[
        "--settings",
        "--voice",
        "--control",
        "--desk",
        "--camera",
        "--personal",
        "--chat",
        "--voice",
    ]);
    let tools = c.list();
    assert_eq!(tools.len(), 45);
    for name in [
        "listen",
        "speak",
        "chat",
        "chat_once",
        "sensor_test",
        "behavior_config",
        "take_photo",
    ] {
        let entry = tools.iter().find(|e| e["name"] == name).unwrap();
        assert_eq!(entry["annotations"]["openWorldHint"], true);
    }
    for (name, args) in [
        ("move_head", json!({"yaw":0,"pitch":-2})),
        ("mic_level", json!({"level_only":false})),
        ("speaker", json!({"name":"A"})),
        ("assistant_config", json!({"name":"A/B"})),
        ("chat_once", json!({"text":""})),
        ("timer_start", json!({"seconds":10})),
        ("sensor_test", json!({"event":"unknown"})),
        ("speak", json!({"text":"声".repeat(81)})),
    ] {
        assert_eq!(c.call(name, args)["error"]["code"], -32602, "{name}");
    }
    c.close();
}

#[test]
fn robot_is_a_separate_six_tool_profile() {
    let mut c = Client::open(&["--robot"]);
    let list = c.list();
    assert_eq!(list.len(), 6);
    for name in [
        "get_head_angles",
        "set_head_angles",
        "set_led_color",
        "create_reminder",
        "get_reminders",
        "stop_reminder",
    ] {
        let full = format!("self.robot.{name}");
        let t = list.iter().find(|t| t["name"] == full).unwrap();
        assert_eq!(t["annotations"]["readOnlyHint"], name.starts_with("get"));
        assert_eq!(t["annotations"]["openWorldHint"], false);
    }
    for (name, args) in [
        ("set_head_angles", json!({})),
        ("set_head_angles", json!({"yaw":-70})),
        ("set_head_angles", json!({"pitch":10,"speed":1001})),
        ("set_led_color", json!({"red":169})),
        ("create_reminder", json!({"repeat":1})),
        ("create_reminder", json!({"duration_seconds":0})),
        ("create_reminder", json!({"message":"本".repeat(41)})),
        ("stop_reminder", json!({"id":0})),
        ("stop_reminder", json!({"reminder_id":2})),
        ("get_reminders", json!({"offset":0})),
    ] {
        assert_eq!(
            c.call(&format!("self.robot.{name}"), args)["error"]["code"],
            -32602,
            "{name}"
        );
    }
    for name in ["listen", "speak", "status", "take_photo", "timer_change"] {
        assert_eq!(c.call(name, json!({}))["error"]["code"], -32602, "{name}");
    }
    c.close();
    let out = command().args(["--robot", "--voice"]).output().unwrap();
    assert!(!out.status.success());
}
#[test]
fn unknown_flags_do_not_silently_grant_capabilities() {
    for (arg, ok) in [("--all", false), ("--help", true)] {
        let out = command().arg(arg).output().unwrap();
        assert_eq!(out.status.success(), ok);
        assert!(out.stdout.is_empty());
        assert!(String::from_utf8(out.stderr).unwrap().contains("--desk"));
    }
}
