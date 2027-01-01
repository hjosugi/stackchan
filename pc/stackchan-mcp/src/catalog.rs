//! One registry drives both tool discovery and dispatch. No generic remote command.
use rmcp::model::{JsonObject, Tool, ToolAnnotations};
use serde_json::{Value, json};

pub const USAGE: &str = "stackchan-mcp [--desk] [--control] [--chat] [--voice] [--camera] [--personal] [--settings]\nstackchan-mcp --robot （公式名の6操作のみ。首・LED・リマインダーの変更を含む）\n標準は読み取り専用。接続先は管理アプリの Wi-Fi 設定、鍵は .local/stackchan-remote-token を使います。\n実行ファイルを移動した場合は STACKCHAN_HOME に .local の絶対パスを指定します。";
#[derive(Clone, Copy)]
enum Field {
    Bool,
    Actions,
    Text(usize, usize),
    Int(i64, i64, i64),
    Number(f64, f64),
    Choice(&'static [&'static str]),
    Led,
    ReminderText,
    Options(&'static [u16]),
}

impl Field {
    fn schema(self) -> Value {
        match self {
            Self::Bool => json!({"type":"boolean"}),
            Self::Actions => {
                json!({"type":"array","items":{"type":"integer","minimum":0,"maximum":6},
                "minItems":7,"maxItems":7,"description":"タッチ、なでる、長押し、揺れ、手かざし、暗転、明転の順。0 無反応、1 録音、2 起床、3 喜ぶ、4 驚く、5 睡眠、6 一言"})
            }
            Self::Text(chars, bytes) => {
                json!({"type":"string","minLength":1,"maxLength":chars,"description":format!("UTF-8 で {bytes} バイトまで")})
            }
            Self::Int(min, max, step) => {
                json!({"type":"integer","minimum":min,"maximum":max,"multipleOf":step})
            }
            Self::Number(min, max) => json!({"type":"number","minimum":min,"maximum":max}),
            Self::Choice(values) => json!({"type":"string","enum":values}),
            Self::Led => json!({"type":"string","pattern":"^[0-9A-Fa-f]{6}$"}),
            Self::ReminderText => {
                json!({"type":"string","maxLength":120,"description":"UTF-8で120バイトまで。空なら Time's up!"})
            }
            Self::Options(values) => json!({"type":"integer","enum":values}),
        }
    }
    fn accepts(self, v: &Value) -> bool {
        match self {
            Self::Bool => v.is_boolean(),
            Self::ReminderText => v
                .as_str()
                .is_some_and(|s| s.len() <= 120 && !s.chars().any(char::is_control)),
            Self::Actions => v.as_array().is_some_and(|a| {
                a.len() == 7 && a.iter().all(|x| x.as_u64().is_some_and(|n| n <= 6))
            }),
            Self::Text(chars, bytes) => v.as_str().is_some_and(|s| {
                !s.trim().is_empty()
                    && s.len() <= bytes
                    && s.chars().count() <= chars
                    && !s.chars().any(char::is_control)
            }),
            Self::Int(min, max, step) => v
                .as_i64()
                .is_some_and(|n| (min..=max).contains(&n) && n % step == 0),
            Self::Number(min, max) => v.as_f64().is_some_and(|n| (min..=max).contains(&n)),
            Self::Choice(values) => v.as_str().is_some_and(|s| values.contains(&s)),
            Self::Led => v
                .as_str()
                .is_some_and(|s| s.len() == 6 && s.bytes().all(|b| b.is_ascii_hexdigit())),
            Self::Options(values) => v
                .as_u64()
                .and_then(|n| u16::try_from(n).ok())
                .is_some_and(|n| values.contains(&n)),
        }
    }
}

// Date fields are range-checked first. The supported years are 2020–2099.
fn calendar_day(n: u64) -> bool {
    let days = match n / 100 % 100 {
        2 if (n / 10000).is_multiple_of(4) => 29,
        2 => 28,
        4 | 6 | 9 | 11 => 30,
        1 | 3 | 5 | 7 | 8 | 10 | 12 => 31,
        _ => return false,
    };
    (1..=days).contains(&(n % 100))
}

pub struct Entry {
    pub name: &'static str,
    pub op: &'static str,
    description: &'static str,
    fields: &'static [(&'static str, Field)],
    optional: &'static [&'static str],
    read: bool,
}

impl Entry {
    fn new(name: &'static str, description: &'static str) -> Self {
        Self {
            name,
            description,
            op: name,
            fields: &[],
            optional: &[],
            read: true,
        }
    }
    fn write(mut self) -> Self {
        self.read = false;
        self
    }
    fn remote(mut self, op: &'static str) -> Self {
        self.op = op;
        self
    }
    fn args(
        mut self,
        fields: &'static [(&'static str, Field)],
        optional: &'static [&'static str],
    ) -> Self {
        self.fields = fields;
        self.optional = optional;
        self
    }

    pub fn tool(&self) -> Tool {
        let mut properties = JsonObject::new();
        let mut required = vec![];
        for &(key, field) in self.fields {
            properties.insert(key.to_owned(), field.schema());
            if !self.optional.contains(&key) {
                required.push(key);
            }
        }
        let schema = json!({"type":"object","properties":properties,"required":required,"additionalProperties":false});
        Tool::new(
            self.name,
            self.description,
            schema.as_object().unwrap().clone(),
        )
        .with_annotations(
            ToolAnnotations::new()
                .read_only(self.read)
                .destructive(
                    !self.read
                        && matches!(
                            self.op,
                            "timer"
                                | "mic_config"
                                | "screen_config"
                                | "assistant_config"
                                | "behavior_config"
                                | "move"
                                | "move_axis"
                                | "stop_reminder"
                                | "home"
                                | "chat_reset"
                        ),
                )
                .open_world(matches!(
                    self.op,
                    "chat"
                        | "chat_once"
                        | "listen"
                        | "speak"
                        | "camera.jpg"
                        | "sensor_test"
                        | "behavior_config"
                )),
        )
    }

    pub fn validate(&self, mut args: JsonObject) -> Result<JsonObject, &'static str> {
        if args
            .keys()
            .any(|key| !self.fields.iter().any(|(k, _)| k == key))
        {
            return Err("未定義の引数があります。");
        }
        for &(key, field) in self.fields {
            match args.get(key) {
                None if self.optional.contains(&key) => (),
                Some(value) if field.accepts(value) => (),
                _ => return Err(key),
            }
        }
        match self.name {
            "self.robot.set_head_angles" => {
                if !args.contains_key("yaw") && !args.contains_key("pitch") {
                    return Err("yaw または pitch を指定してください。");
                }
                // The factory speed controls a spring animation. AKFW instead
                // drives a bounded trajectory, in degrees per second.
                let speed = args.get("speed").and_then(Value::as_u64).unwrap_or(150);
                args.insert("speed".into(), json!((speed as f64 / 10.).min(45.)));
            }
            "self.robot.set_led_color" => {
                let [r, g, b] = ["red", "green", "blue"]
                    .map(|key| args.remove(key).and_then(|v| v.as_u64()).unwrap_or(0) * 255 / 168);
                args.insert("rgb".into(), json!(format!("{r:02X}{g:02X}{b:02X}")));
            }
            "self.robot.stop_reminder" => {
                // "id" is reserved for authentication envelope correlation.
                let id = args.remove("id").ok_or("id")?;
                args.insert("reminder_id".into(), id);
            }
            "usage" | "listening_stats" => {
                let from = args.get("from").and_then(Value::as_u64);
                let to = args.get("to").and_then(Value::as_u64);
                if from.is_some_and(|date| !calendar_day(date))
                    || to.is_some_and(|date| !calendar_day(date))
                    || from.zip(to).is_some_and(|(start, end)| start > end)
                {
                    return Err("集計期間を YYYYMMDD で古い順に指定してください。");
                }
            }
            "assistant_config" => {
                if args["name"].as_str().is_none_or(|s| {
                    s.chars()
                        .any(|c| c.is_ascii() && !c.is_ascii_alphanumeric() && !" -_".contains(c))
                }) {
                    return Err("呼び名に使える半角の記号は空白、ハイフン、下線です。");
                }
            }
            "timer_status" => {
                args.insert("action".to_owned(), json!("status"));
            }
            "timer_start" => {
                args.insert("action".to_owned(), json!("start"));
                args.entry("label").or_insert(json!(""));
            }
            "mic_level" => {
                args.insert("level_only".to_owned(), json!(true));
            }
            _ => (),
        }
        args.insert("op".to_owned(), json!(self.op));
        Ok(args)
    }
}

/// The six names in M5Stack/StackChan firmware/main/hal/hal_mcp.cpp.
/// This deliberately small profile is opt-in and cannot be combined with
/// other profiles. These tools can move hardware but never record or use AI.
fn robot() -> Vec<Entry> {
    use Field::*;
    const CHANNEL: Field = Int(0, 168, 1);
    vec![
        Entry::new(
            "self.robot.get_head_angles",
            "首の左右・上下の実測角度を度数で取得",
        )
        .remote("status"),
        Entry::new(
            "self.robot.set_head_angles",
            "指定軸だけ動かす。少なくとも一軸を指定。上下は最低3度、速度は毎秒45度まで",
        )
        .remote("move_axis")
        .write()
        .args(
            &[
                ("yaw", Int(-60, 60, 1)),
                ("pitch", Int(0, 75, 1)),
                ("speed", Int(100, 1000, 1)),
            ],
            &["yaw", "pitch", "speed"],
        ),
        Entry::new(
            "self.robot.set_led_color",
            "本体のライトを30秒間低輝度で点灯。全色0で消灯",
        )
        .remote("set_led")
        .write()
        .args(
            &[("red", CHANNEL), ("green", CHANNEL), ("blue", CHANNEL)],
            &["red", "green", "blue"],
        ),
        Entry::new(
            "self.robot.create_reminder",
            "本体に通知を追加。標準は60秒後に1回。再起動で消去",
        )
        .remote("create_reminder")
        .write()
        .args(
            &[
                ("duration_seconds", Int(1, 86400, 1)),
                ("message", ReminderText),
                ("repeat", Bool),
            ],
            &["duration_seconds", "message", "repeat"],
        ),
        Entry::new(
            "self.robot.get_reminders",
            "通知のID、間隔、文章、繰り返しを取得",
        )
        .remote("get_reminders"),
        Entry::new("self.robot.stop_reminder", "指定IDの通知を取り消す")
            .remote("stop_reminder")
            .write()
            .args(&[("id", Int(1, i32::MAX as i64, 1))], &[]),
    ]
}
pub fn select(flags: &[String]) -> Result<Vec<Entry>, ()> {
    use Field::*;
    if flags == ["--robot"] {
        return Ok(robot());
    }
    const LABEL: &[(&str, Field)] = &[("text", Text(128, 384))];
    const REVISION: Field = Int(0, u32::MAX as i64, 1);
    const RANGE: &[(&str, Field)] = &[
        ("from", Int(20200101, 20991231, 1)),
        ("to", Int(20200101, 20991231, 1)),
    ];
    let mut entries = vec![
        Entry::new("status", "AKFW の版、接続、マイク、サーボの状態を確認"),
        Entry::new("hardware", "電池と SD カードの状態を確認"),
        Entry::new(
            "diagnostics",
            "内部 RAM、PSRAM、マイクの信号、処理エラーを確認",
        ),
        Entry::new(
            "stacks",
            "起動からのタスク別スタック空き容量の最小値をバイト単位で確認",
        ),
        Entry::new(
            "budget",
            "本体の週・月ごとのクレジット使用量と停止条件を確認",
        ),
        Entry::new("mic_settings", "マイクの種類、感度、音量と待ち時間を確認"),
        Entry::new(
            "screen_settings",
            "表示の文字サイズ、横幅、スクロール速度を確認",
        ),
        Entry::new("behavior_settings", "待受やスリープの設定を確認"),
        Entry::new("sensors", "頭のタッチ、明るさなどのセンサーの状態を確認"),
        Entry::new(
            "usage",
            "本体の利用量を確認。期間は日本時間の YYYYMMDD で指定",
        )
        .args(RANGE, &["from", "to"]),
        Entry::new(
            "listening_stats",
            "呼びかけや聞き取りの集計を確認。期間は日本時間の YYYYMMDD で指定",
        )
        .args(RANGE, &["from", "to"]),
        Entry::new(
            "timer_status",
            "タイマーの残り時間と変更に必要な revision を確認",
        )
        .remote("timer"),
    ];
    for (i, flag) in flags.iter().enumerate() {
        if flags[..i].contains(flag) {
            continue;
        }
        match flag.as_str() {
            "--desk" => entries.extend([
                Entry::new("notify", "画面に短いお知らせを表示")
                    .write()
                    .args(LABEL, &[]),
                Entry::new("set_face", "表情を変更").write().args(
                    &[(
                        "face",
                        Choice(&[
                            "neutral", "happy", "sad", "thinking", "angry", "sleepy", "doubt",
                            "surprise",
                        ]),
                    )],
                    &[],
                ),
                Entry::new("set_led", "左右のライトを低輝度で点灯。000000 で消灯")
                    .write()
                    .args(&[("rgb", Led)], &[]),
                Entry::new("sound", "短い効果音を本体で再生")
                    .write()
                    .args(&[("sound", Choice(&["blip", "arpeggio"]))], &[]),
                Entry::new("display_frame", "液晶の表示画像を取得。画面上の文章も含む")
                    .remote("face.jpg"),
            ]),
            "--control" => entries.extend([
                Entry::new(
                    "move_head",
                    "首を度数指定で移動。正面を 0 度とし、速度は度毎秒",
                )
                .write()
                .remote("move")
                .args(
                    &[
                        ("yaw", Number(-60., 60.)),
                        ("pitch", Number(0., 75.)),
                        ("speed", Number(5., 45.)),
                    ],
                    &["speed"],
                ),
                Entry::new("home", "首を正面へ戻す").write(),
                Entry::new("stop", "サーボを停止").write(),
                Entry::new("sleep", "スリープに入る").write(),
                Entry::new("wake", "スリープを解除").write(),
                Entry::new("autonomy_pause", "自発的な動作を止める").write(),
                Entry::new("autonomy_resume", "自発的な動作を再開").write(),
                Entry::new(
                    "timer_start",
                    "本体でタイマーを開始。timer_status の revision を指定",
                )
                .write()
                .remote("timer")
                .args(
                    &[
                        ("revision", REVISION),
                        ("seconds", Int(1, 86400, 1)),
                        ("label", Text(72, 72)),
                    ],
                    &["label"],
                ),
                Entry::new(
                    "timer_change",
                    "タイマーを操作。timer_status の revision を指定",
                )
                .write()
                .remote("timer")
                .args(
                    &[
                        ("revision", REVISION),
                        ("action", Choice(&["pause", "resume", "cancel", "snooze"])),
                    ],
                    &[],
                ),
            ]),
            "--chat" => entries.extend([
                Entry::new(
                    "chat_once",
                    "質問文だけを設定済みの AI に送信。クレジットを消費。本体の履歴・記憶を参照・更新しません",
                )
                .write()
                .args(&[("text", Text(80, 280))], &[]),
                Entry::new(
                    "chat",
                    "本体に質問。設定済みの AI に送る場合はクレジットを消費",
                )
                .write()
                .args(&[("text", Text(80, 280))], &[]),
                Entry::new("chat_status", "本体で処理中の質問と回答の状態を確認"),
                Entry::new("chat_reset", "会話の文脈をクリア").write(),
            ]),
            "--voice" => entries.extend([
                Entry::new("mic_level", "マイクの音量だけを本体で測定。音声は送信しません").write().remote("mic_calibrate"),
                Entry::new("mic_cancel", "送信前のマイクテストを中止").write().args(&[("trial_id",Int(1,u32::MAX as i64,1))],&[]),
                Entry::new(
                    "listen",
                    "マイクで一度録音。設定済みの音声認識に送り文字起こし。クレジットを消費",
                )
                .write(),
                Entry::new(
                    "speak",
                    "Abacus に短い文を送って合成し本体で再生。クレジットを消費",
                )
                .write()
                .args(&[("text", Text(80, 240))], &[]),
            ]),
            "--camera" => entries.push(
                Entry::new("take_photo", "本体のカメラから JPEG を 1 枚取得").remote("camera.jpg"),
            ),
            "--personal" => entries.extend([
                Entry::new("assistant_settings", "本体の呼び名を確認"),
                Entry::new("history", "最近の会話を 1 件確認")
                    .args(&[("index", Int(0, 3, 1))], &[]),
                Entry::new("memory_summary", "長期記憶の使用状況を確認"),
                Entry::new("memory", "長期記憶を 1 件確認")
                    .args(&[("index", Int(0, 8191, 1))], &[]),
                Entry::new("brain", "記憶や学習の状態を確認"),
            ]),
            "--settings" => entries.extend([
                Entry::new("assistant_config", "本体の呼び名を保存")
                    .write()
                    .args(&[("name", Text(16, 48))], &[]),
                Entry::new("screen_config", "吹き出しの設定を本体に保存")
                    .write()
                    .args(
                        &[
                            ("font_size", Options(&[12, 16, 20, 24])),
                            ("bubble_width", Options(&[160, 220, 280])),
                            ("scroll_speed", Options(&[20, 38, 60])),
                        ],
                        &[],
                    ),
                Entry::new(
                    "mic_config",
                    "マイク設定を本体に保存。未指定のマイクは現在の種類を保持",
                )
                .write()
                .args(
                    &[
                        ("source", Choice(&["internal", "pdm_b"])),
                        ("gain", Int(50, 300, 25)),
                        ("sensitivity", Int(1, 5, 1)),
                        ("silence_ms", Int(500, 5000, 250)),
                        ("wait_start_ms", Int(1000, 10000, 1000)),
                        ("max_record_ms", Int(4000, 20000, 1000)),
                    ],
                    &["source"],
                ),
            ]),
            _ => return Err(()),
        }
    }
    let enabled = |flag: &str| flags.iter().any(|s| s == flag);
    if enabled("--control") && enabled("--voice") {
        entries.push(
            Entry::new(
                "sensor_test",
                "保存されたセンサー動作を試す。動作 1 は録音し、声を検出すると文字起こしに送信",
            )
            .write()
            .args(
                &[(
                    "event",
                    Choice(&[
                        "head_tap",
                        "head_stroke",
                        "head_hold",
                        "shake",
                        "hand_over",
                        "room_dark",
                        "room_bright",
                    ]),
                )],
                &[],
            ),
        );
        if enabled("--settings") {
            entries.push(Entry::new("behavior_config","待受・センサー・履歴・自律動作を保存。behavior_settings で現在値を確認してから変更。wake_only が 0 なら周囲の声も文字起こしの対象になります").write().args(&[
                ("sleep_enabled",Bool),("sleep_after_s",Options(&[30,60,180,300,600])),("dim_percent",Options(&[5,10,20,30])),
                ("history_mode",Options(&[0,1,2])),("voice_mode",Options(&[0,1,2,3])),
                ("autonomy_mode",Options(&[0,1,2])),("autonomy_interval_s",Options(&[15,30,60,180,300])),
                ("follow_mode",Options(&[0,1,2])),("follow_minutes",Options(&[1,3,5,10])),
                ("sensor_actions",Actions),("wake_only",Options(&[0,1])),("voice_lights",Options(&[0,1])),
            ],&["follow_mode","follow_minutes","sensor_actions","wake_only","voice_lights"]));
        }
    }
    Ok(entries)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn factory_fields_do_not_override_transport_identifiers_or_drive_both_axes() {
        let all = select(&["--robot".to_owned()]).unwrap();
        let make = |name: &str, a: Value| {
            Value::Object(
                all.iter()
                    .find(|e| e.name == name)
                    .unwrap()
                    .validate(a.as_object().unwrap().clone())
                    .unwrap(),
            )
        };
        assert_eq!(
            make("self.robot.stop_reminder", json!({"id":7})),
            json!({"op":"stop_reminder","reminder_id":7})
        );
        assert_eq!(
            make("self.robot.set_head_angles", json!({"yaw":2})),
            json!({"op":"move_axis","yaw":2,"speed":15.0})
        );
        assert_eq!(
            make(
                "self.robot.set_head_angles",
                json!({"pitch":20,"speed":1000})
            ),
            json!({"op":"move_axis","pitch":20,"speed":45.0})
        );
        assert_eq!(
            make("self.robot.set_led_color", json!({"blue":168})),
            json!({"op":"set_led","rgb":"0000FF"})
        );
        assert_eq!(
            make("self.robot.create_reminder", json!({})),
            json!({"op":"create_reminder"})
        );
    }
    #[test]
    fn disabled_tools_are_absent_and_parameters_match_the_schema() {
        let read = select(&[]).unwrap();
        assert!(read.iter().all(|e| e.read));
        assert!(
            read.iter()
                .all(|e| e.name != "take_photo" && e.name != "notify" && e.name != "listen")
        );
        assert!(select(&["--all".into()]).is_err());
        let entries = select(&["--control".into(), "--control".into(), "--desk".into()]).unwrap();
        let find = |name| entries.iter().find(|e| e.name == name).unwrap();
        let valid = |name, v: Value| find(name).validate(v.as_object().unwrap().clone()).is_ok();
        assert!(valid("move_head", json!({"yaw":-60,"pitch":75,"speed":5})));
        assert!(!valid("move_head", json!({"yaw":61,"pitch":1})));
        assert!(!valid("move_head", json!({"yaw":0,"pitch":false})));
        assert!(!valid("status", json!({"token":"x"})));
        assert!(!valid("notify", json!({"text":"💡".repeat(97)})));
        assert!(valid("notify", json!({"text":"あ".repeat(128)})));
        assert!(!valid("set_led", json!({"rgb":"#fffff"})));
        assert!(valid("timer_start", json!({"revision":0,"seconds":86400})));
        assert!(!valid("timer_start", json!({"seconds":1})));
        assert_eq!(entries.iter().filter(|e| e.name == "move_head").count(), 1);
        assert_eq!(
            find("move_head").tool().input_schema["required"],
            json!(["yaw", "pitch"])
        );
    }
}
