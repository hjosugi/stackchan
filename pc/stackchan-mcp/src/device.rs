//! The robot is the only HTTP peer. Never forward the credential on redirects,
//! through an environment proxy, or to an address supplied in tool arguments.
use crate::catalog::Entry;
use base64::{Engine, engine::general_purpose::STANDARD};
use reqwest::{Client, Response, redirect};
use rmcp::model::{CallToolResult, ContentBlock, JsonObject};
use serde_json::{Value, json};
use std::{
    net::{IpAddr, Ipv4Addr},
    path::{Path, PathBuf},
    sync::atomic::{AtomicU32, Ordering},
    time::Duration,
};
use tokio::{
    net::lookup_host,
    sync::Mutex,
    time::{Instant, sleep, timeout},
};

type Result<T> = std::result::Result<T, &'static str>;
const OFFLINE: &str = "本体に接続できません。Wi-Fi と管理アプリの接続先を確認してください。";
const INVALID: &str = "本体の応答を確認できません。";
const KEY: &str = "通信キー .local/stackchan-remote-token を確認してください。";

fn local_ip(ip: Ipv4Addr) -> bool {
    ip.is_private() || (u32::from(ip) >> 22) == (u32::from(Ipv4Addr::new(100, 64, 0, 0)) >> 22)
}
async fn address(host: &str) -> Result<Ipv4Addr> {
    if let Ok(ip) = host.parse::<Ipv4Addr>() {
        return local_ip(ip).then_some(ip).ok_or(OFFLINE);
    }
    let label = host.strip_suffix(".local").ok_or(OFFLINE)?;
    if label.is_empty()
        || label.len() > 63
        || label.starts_with('-')
        || label.ends_with('-')
        || !label
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'-')
    {
        return Err(OFFLINE);
    }
    timeout(Duration::from_secs(4), lookup_host((host, 80)))
        .await
        .map_err(|_| OFFLINE)?
        .map_err(|_| OFFLINE)?
        .find_map(|a| match a.ip() {
            IpAddr::V4(ip) if local_ip(ip) => Some(ip),
            _ => None,
        })
        .ok_or(OFFLINE)
}

struct Peer {
    token: String,
    ip: Ipv4Addr,
}
pub struct Device {
    root: Option<PathBuf>,
    http: Client,
    sequence: AtomicU32,
    movement: Mutex<()>,
    conversation: Mutex<()>,
}

async fn body(mut response: Response, limit: usize, kind: &str) -> Result<Vec<u8>> {
    if response.status().as_u16() != 200
        || response.content_length().is_some_and(|n| n > limit as u64)
        || response
            .headers()
            .get("content-type")
            .and_then(|x| x.to_str().ok())
            .and_then(|x| x.split(';').next())
            != Some(kind)
    {
        return Err(INVALID);
    }
    let mut data = Vec::new();
    while let Some(part) = response.chunk().await.map_err(|_| INVALID)? {
        if part.len() > limit - data.len() {
            return Err(INVALID);
        }
        data.extend_from_slice(&part);
    }
    Ok(data)
}

fn encode(mut command: Value, id: u32, key: &str) -> Result<Vec<u8>> {
    command["id"] = json!(id);
    command["token"] = json!(key);
    let data = serde_json::to_vec(&command).map_err(|_| INVALID)?;
    if data.len() > 512 {
        return Err("操作が本体の上限 512 バイトを超えています。");
    }
    Ok(data)
}

fn decode(bytes: &[u8], id: u32, key: &str) -> Result<Value> {
    if bytes.windows(key.len()).any(|b| b == key.as_bytes()) {
        return Err(INVALID);
    }
    let mut v: Value = serde_json::from_slice(bytes).map_err(|_| INVALID)?;
    if v["id"] != id || v["ok"] != true {
        if v["id"] != id {
            return Err(INVALID);
        }
        return Err(match v["error"].as_str() {
            Some("unauthorized") => KEY,
            Some("timer_changed") => "タイマーが変更されました。timer_status を確認してください。",
            Some("reminders_full") => "通知は5件までです。",
            Some("reminders_changed") => "通知の一覧が変わりました。もう一度取得してください。",
            Some("reminder_missing") => "指定した通知は見つかりません。",
            Some("unknown_operation" | "feature_not_installed") => {
                "本体のファームウェアまたはプラグインがこの操作に対応していません。"
            }
            Some("servo_unavailable") => "サーボが使用できません。",
            Some("chat_busy" | "mic_busy" | "busy" | "budget_busy") => "本体が処理中です。",
            Some("menu_open") => "本体のメニューが開いています。",
            Some("sensor_unavailable") => {
                "対象のセンサーを認識できません。sensors で接続状態を確認してください。"
            }
            Some("trial_ended") => "このマイクテストは終了したか、認識が始まっています。",
            Some("invalid_range") => "本体の日付と集計期間を確認してください。",
            Some("budget" | "budget_exceeded") => "利用上限により停止しました。",
            Some("voice_off") => "本体の音声入力がオフです。",
            _ => "本体が操作を受け付けませんでした。",
        });
    }
    if v["firmware"] != "stackchan-voice-remote-1" {
        return Err(INVALID);
    }
    let fields = v.as_object_mut().ok_or(INVALID)?;
    for name in ["token", "wifi_ip", "ssid", "key", "wifi_ssid", "mac"] {
        fields.remove(name);
    }
    Ok(v)
}

// Derive the paired checkout only from the installed layout, never from the
// caller's working directory or a path left over from the machine that built it.
fn checkout_home(executable: &Path) -> Option<PathBuf> {
    let target = executable.parent()?.parent()?;
    if !target.is_absolute() {
        return None;
    }
    if target.ends_with(".local/build/mcp") {
        return Some(target.parent()?.parent()?.to_path_buf());
    }
    if target.ends_with("pc/stackchan-mcp/target") {
        return Some(target.ancestors().nth(3)?.join(".local"));
    }
    None
}

impl Device {
    pub fn local() -> Result<Self> {
        let root = match std::env::var_os("STACKCHAN_HOME") {
            Some(dir) => Some(PathBuf::from(dir)).filter(|p| p.is_absolute()),
            None => std::env::current_exe()
                .ok()
                .as_deref()
                .and_then(checkout_home),
        };
        let http = Client::builder()
            .no_proxy()
            .redirect(redirect::Policy::none())
            .http1_only()
            .retry(reqwest::retry::never())
            .connect_timeout(Duration::from_secs(2))
            .timeout(Duration::from_secs(4))
            .build()
            .map_err(|_| OFFLINE)?;
        let seed = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .subsec_nanos()
            ^ std::process::id();
        Ok(Self {
            root,
            http,
            sequence: AtomicU32::new(seed),
            movement: Mutex::new(()),
            conversation: Mutex::new(()),
        })
    }

    async fn peer(&self) -> Result<Peer> {
        let root = self
            .root
            .as_ref()
            .ok_or("STACKCHAN_HOME にペアリング済みの .local の絶対パスを指定してください。")?;
        let cfg = root.join("stackchan-control/config.json");
        let host = match std::fs::read(cfg) {
            Ok(data) => {
                let value: Value = serde_json::from_slice(&data).map_err(|_| OFFLINE)?;
                value["wifi_host"].as_str().ok_or(OFFLINE)?.to_owned()
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                "stackchan-voice.local".to_string()
            }
            _ => return Err(OFFLINE),
        };
        let token = std::fs::read_to_string(root.join("stackchan-remote-token"))
            .map_err(|_| KEY)?
            .trim()
            .to_string();
        if token.len() != 64 || !token.bytes().all(|b| b.is_ascii_hexdigit()) {
            return Err(KEY);
        }
        Ok(Peer {
            ip: address(&host).await?,
            token,
        })
    }

    async fn command(&self, peer: &Peer, command: Value) -> Result<Value> {
        let id = (self.sequence.fetch_add(1, Ordering::Relaxed) & 0x3fff_ffff) + 1;
        let data = encode(command, id, &peer.token)?;
        let response = self
            .http
            .post(format!("http://{}/api/remote", peer.ip))
            .header("content-type", "application/json")
            .body(data)
            .send()
            .await
            .map_err(|_| OFFLINE)?;
        decode(
            &body(response, 512, "application/json").await?,
            id,
            &peer.token,
        )
    }

    async fn image(&self, peer: &Peer, path: &str) -> Result<CallToolResult> {
        let response = self
            .http
            .get(format!("http://{}:8081/{path}", peer.ip))
            .header("X-Stackchan-Key", &peer.token)
            .send()
            .await
            .map_err(|_| OFFLINE)?;
        let bytes = body(response, 256 * 1024, "image/jpeg").await?;
        if !bytes.starts_with(&[0xff, 0xd8]) || !bytes.ends_with(&[0xff, 0xd9]) {
            return Err(INVALID);
        }
        Ok(CallToolResult::success(vec![ContentBlock::image(
            STANDARD.encode(bytes),
            "image/jpeg",
        )]))
    }

    async fn motion(&self, peer: &Peer, command: Value) -> Result<Value> {
        let _guard = self.movement.try_lock().map_err(|_| "移動中です。")?;
        let mut status = self.command(peer, command).await?;
        let end = Instant::now() + Duration::from_secs(27);
        while status["active"] == true {
            if Instant::now() >= end {
                let _ = self.command(peer, json!({"op":"stop"})).await;
                return Err("移動が完了しなかったため停止しました。");
            }
            sleep(Duration::from_millis(220)).await;
            // Do not renew after a slow exchange. The board stops after 900 ms.
            status = timeout(
                Duration::from_millis(600),
                self.command(peer, json!({"op":"heartbeat"})),
            )
            .await
            .map_err(|_| OFFLINE)??;
        }
        if status["reason"] != "at_target" {
            return Err("目標位置に到達する前に移動が停止しました。");
        }
        Ok(status)
    }

    async fn dialogue(&self, peer: &Peer, command: Value) -> Result<Value> {
        let _guard = self.conversation.try_lock().map_err(|_| "会話中です。")?;
        let mut result = self.command(peer, command).await?;
        let id = result["id"].clone();
        let end = Instant::now() + Duration::from_secs(130);
        loop {
            if result["chat_id"] != id {
                return Err("ほかの会話に切り替わりました。");
            }
            match result["chat_state"].as_str() {
                Some("done") => return Ok(result),
                Some("error") => {
                    return Err(
                        "本体の処理に失敗しました。budget と chat_status を確認してください。",
                    );
                }
                Some("pending" | "working") if Instant::now() < end => {}
                _ => return Err("結果を確認できません。再送せず chat_status を確認してください。"),
            }
            sleep(Duration::from_millis(600)).await;
            result = self.command(peer, json!({"op":"chat_status"})).await?;
        }
    }
    async fn reminders<F: Future<Output = Result<Value>>>(
        first: Value,
        mut read: impl FnMut(Value) -> F,
    ) -> Result<Value> {
        let count = first["count"].as_u64().filter(|n| *n <= 5).ok_or(INVALID)?;
        let revision = first["revision"].as_u64().ok_or(INVALID)?;
        let mut list = Vec::with_capacity(count as usize);
        let mut page = first;
        for offset in 0..count {
            if offset > 0 {
                page =
                    read(json!({"op":"get_reminders","offset":offset,"revision":revision})).await?;
            }
            if page["revision"] != revision
                || page["count"] != count
                || !page["reminder"].is_object()
            {
                return Err(INVALID);
            }
            list.push(page["reminder"].take());
        }
        Ok(Value::Array(list))
    }
    pub async fn execute(&self, entry: &Entry, command: JsonObject) -> Result<CallToolResult> {
        let peer = self.peer().await?;
        let command = Value::Object(command);
        let mut result = match entry.op {
            "camera.jpg" | "face.jpg" => return self.image(&peer, entry.op).await,
            "chat" | "chat_once" | "listen" | "speak" => self.dialogue(&peer, command).await?,
            "move" | "home" | "move_axis" => self.motion(&peer, command).await?,
            "get_reminders" => {
                let first = self.command(&peer, command).await?;
                Self::reminders(first, |page| self.command(&peer, page)).await?
            }
            _ => self.command(&peer, command).await?,
        };
        if entry.name.starts_with("self.robot.") {
            return robot_result(entry.op, result);
        }
        if let Some(obj) = result.as_object_mut() {
            if entry.name == "timer_status" {
                obj.remove("label");
            }
            if entry.op.starts_with("mic_") {
                obj.remove("trial");
                obj.remove("transcript");
                if let Some(calibration) = obj.get_mut("calibration").and_then(Value::as_object_mut)
                {
                    calibration.retain(|key, _| {
                        matches!(
                            key.as_str(),
                            "id" | "state"
                                | "level_only"
                                | "room"
                                | "peak"
                                | "levels"
                                | "suggested"
                                | "stt_ms"
                        )
                    });
                }
            }
        }
        Ok(CallToolResult::structured(result))
    }
}

// Text mirrors the factory return type (number, boolean, array or object).
// MCP structuredContent remains an object, without AKFW transport fields.
fn robot_result(op: &str, result: Value) -> Result<CallToolResult> {
    let (plain, fields) = match op {
        "status" => {
            if result["servo_ready"] != true {
                return Err("サーボが使用できません。");
            }
            let angle = |k: &str| result[k].as_f64().map(|n| n.trunc() as i32).ok_or(INVALID);
            let pose = json!({"yaw":angle("yaw")?,"pitch":angle("pitch")?});
            (pose.clone(), pose)
        }
        "get_reminders" => {
            if !result.is_array() {
                return Err(INVALID);
            }
            let fields = json!({"reminders":result});
            (result, fields)
        }
        "create_reminder" => {
            let id = result["reminder_id"]
                .as_u64()
                .filter(|n| (1..=i32::MAX as u64).contains(n))
                .ok_or(INVALID)?;
            (json!(id), json!({"id":id}))
        }
        "set_led" | "move_axis" | "stop_reminder" => (json!(true), json!({"ok":true})),
        _ => return Err(INVALID),
    };
    let mut response = CallToolResult::success(vec![ContentBlock::text(plain.to_string())]);
    response.structured_content = Some(fields);
    Ok(response)
}

#[cfg(test)]
mod firmware_tests;
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn pairing_follows_the_installed_binary() {
        let expected = Path::new("/a b/robot/.local");
        for relative in [
            ".local/build/mcp/release/stackchan-mcp",
            "pc/stackchan-mcp/target/debug/stackchan-mcp",
        ] {
            assert_eq!(
                checkout_home(&Path::new("/a b/robot").join(relative)).as_deref(),
                Some(expected)
            );
        }
        for other in [
            "/usr/bin/stackchan-mcp",
            ".local/build/mcp/release/stackchan-mcp",
            "/tmp/build/mcp/release/stackchan-mcp",
        ] {
            assert_eq!(checkout_home(Path::new(other)), None);
        }
    }
    #[test]
    fn robot_returns_factory_values_without_wire_metadata() {
        let pack = |op, v| serde_json::to_value(robot_result(op, v).unwrap()).unwrap();
        let r = pack(
            "status",
            json!({"servo_ready":true,"yaw":-2.5,"pitch":3.4,"id":72,"version":"old"}),
        );
        assert_eq!(r["structuredContent"], json!({"yaw":-2,"pitch":3}));
        assert!(robot_result("status", json!({"servo_ready":false})).is_err());
        let r = pack("create_reminder", json!({"id":200,"reminder_id":9}));
        assert_eq!(r["structuredContent"], json!({"id":9}));
        assert_eq!(r["content"][0]["text"], "9");
        let r = pack("get_reminders", json!([]));
        assert_eq!(r["content"][0]["text"], "[]");
        assert_eq!(pack("move_axis", json!({}))["content"][0]["text"], "true");
    }
    #[tokio::test]
    async fn restricted_to_device_network() {
        for host in [
            "127.0.0.1",
            "::1",
            "localhost",
            "https://foo.local",
            "1.1.1.1",
            "192.168.0.1:123",
            "foo.local/path",
            "100.128.0.1",
        ] {
            assert!(address(host).await.is_err(), "{host}");
        }
        for host in ["192.168.1.2", "10.0.0.1", "100.64.0.1", "172.31.12.7"] {
            assert!(address(host).await.is_ok());
        }
    }
    #[test]
    fn replies_must_belong_to_this_request() {
        let v = json!({"ok":true,"id":5,"firmware":"stackchan-voice-remote-1","wifi_ip":"private"});
        let data = serde_json::to_vec(&v).unwrap();
        assert!(decode(&data, 6, "credential").is_err());
        assert!(decode(&data, 5, "private").is_err());
        assert!(
            decode(&data, 5, "credential")
                .unwrap()
                .get("wifi_ip")
                .is_none()
        );
        assert!(decode(br#"{"ok":true,"id":5}"#, 5, "credential").is_err());
    }
}
