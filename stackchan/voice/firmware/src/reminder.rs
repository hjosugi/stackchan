//! K151 robot reminders are local, volatile and independent of the desk timer.
//! Return one entry per page to fit the authenticated 512-byte wire envelope.
#![forbid(unsafe_code)]
use crate::{elapsed, number, Result};
use alloc::{string::String, vec::Vec};
use serde_json::{json, Value};

const MAX: usize = 5;

struct Entry {
    id: u32,
    started: u32,
    duration: u32,
    message: String,
    repeat: bool,
}

pub struct Reminders {
    items: Vec<Entry>,
    revision: u32,
    next: u32,
}

impl Reminders {
    pub fn new(seed: u32) -> Self {
        Self {
            items: Vec::new(),
            revision: seed,
            next: seed & 0x7fff_ffff,
        }
    }

    pub fn command(&mut self, op: &str, v: &Value, now: u32) -> Result<Value> {
        match op {
            "create_reminder" => {
                if self.items.len() >= MAX {
                    return Err("reminders_full");
                }
                let seconds = match v.get("duration_seconds") {
                    Some(n) => number(n)
                        .filter(|n| (1..=86400).contains(n))
                        .ok_or("invalid_timer")?,
                    None => 60,
                };
                let repeat = match v.get("repeat") {
                    Some(Value::Bool(b)) => *b,
                    None => false,
                    _ => return Err("invalid_timer"),
                };
                let message = match v.get("message") {
                    None => "Time's up!",
                    Some(Value::String(s)) if s.trim().is_empty() => "Time's up!",
                    Some(Value::String(s))
                        if s.len() <= 120 && !s.chars().any(char::is_control) =>
                    {
                        s.as_str()
                    }
                    _ => return Err("invalid_message"),
                };
                // Keep the positive signed IDs used by the K151 MCP tools.
                loop {
                    self.next = self.next % 0x7fff_ffff + 1;
                    if !self.items.iter().any(|e| e.id == self.next) {
                        break;
                    }
                }
                self.items.push(Entry {
                    id: self.next,
                    started: now,
                    duration: seconds * 1000,
                    repeat,
                    message: message.into(),
                });
                self.revision = self.revision.wrapping_add(1);
                Ok(json!({"reminder_id":self.next}))
            }
            "get_reminders" => {
                let offset = match v.get("offset") {
                    None => 0,
                    Some(n) => number(n).ok_or("invalid_range")? as usize,
                };
                if offset != 0 && number(&v["revision"]) != Some(self.revision) {
                    return Err("reminders_changed");
                }
                if offset >= self.items.len() && offset != 0 {
                    return Err("invalid_range");
                }
                let item = self.items.get(offset).map(|e| {
                    json!({
                        "id":e.id,"duration_ms":e.duration,"repeat":e.repeat,"message":e.message
                    })
                });
                Ok(json!({"revision":self.revision,"count":self.items.len(),"reminder":item}))
            }
            "stop_reminder" => {
                let id = number(&v["reminder_id"]).ok_or("invalid_timer")?;
                let index = self
                    .items
                    .iter()
                    .position(|e| e.id == id)
                    .ok_or("reminder_missing")?;
                self.items.remove(index);
                self.revision = self.revision.wrapping_add(1);
                Ok(json!({"stopped":true}))
            }
            _ => Err("unknown_operation"),
        }
    }

    /// Coalesce missed repeats during a menu or conversation. Longest overdue
    /// wins, so a frequent repeat never starves a later one-shot reminder.
    pub fn due(&mut self, now: u32) -> Option<String> {
        let i = self
            .items
            .iter()
            .enumerate()
            .filter_map(|(i, e)| {
                elapsed(now, e.started)
                    .checked_sub(e.duration)
                    .map(|late| (i, late))
            })
            .max_by_key(|&(_, late)| late)?
            .0;
        let item = &mut self.items[i];
        if item.repeat {
            item.started = now;
            Some(item.message.clone())
        } else {
            self.revision = self.revision.wrapping_add(1);
            Some(self.items.remove(i).message)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn one_shot_and_repeat_share_neither_ids_nor_deadlines() {
        let mut r = Reminders::new(u32::MAX);
        let t = u32::MAX - 500;
        let a = r
            .command(
                "create_reminder",
                &json!({"duration_seconds":1,"message":"休憩","repeat":true}),
                t,
            )
            .unwrap();
        let b = r
            .command("create_reminder", &json!({"duration_seconds":2}), t)
            .unwrap();
        assert_eq!(a["reminder_id"], 1);
        assert_ne!(a, b);
        assert!(r.due(t - 1).is_none());
        assert!(r.due(498).is_none());
        assert_eq!(r.due(499).as_deref(), Some("休憩"));
        assert_eq!(r.due(6000).as_deref(), Some("Time's up!"));
        assert_eq!(r.due(6001).as_deref(), Some("休憩"));
        assert!(r.due(6002).is_none());
        assert_eq!(
            r.command("stop_reminder", &b, 6002),
            Err("reminder_missing")
        );
        r.command("stop_reminder", &a, 6003).unwrap();
        assert!(r.due(30000).is_none());
    }
    #[test]
    fn bounded_snapshot_never_confuses_a_packet_id_with_a_reminder_id() {
        let mut r = Reminders::new(7);
        for bad in [
            json!({"duration_seconds":0}),
            json!({"duration_seconds":86401}),
            json!({"repeat":1}),
            json!({"message":"\ninvalid"}),
            json!({"message":"日".repeat(41)}),
        ] {
            assert!(r.command("create_reminder", &bad, 0).is_err());
        }
        for _ in 0..MAX {
            r.command("create_reminder", &json!({"message":"\"".repeat(120)}), 0)
                .unwrap();
        }
        assert_eq!(
            r.command("create_reminder", &json!({}), 0),
            Err("reminders_full")
        );
        let v = r.command("get_reminders", &json!({}), 0).unwrap();
        let page = json!({"offset":4,"revision":v["revision"]});
        let last = r.command("get_reminders", &page, 0).unwrap();
        let bytes = crate::wire::reply(u32::MAX, Ok(last));
        assert!(bytes.len() <= crate::wire::MAX);
        let packet: Value = serde_json::from_slice(&bytes).unwrap();
        assert_eq!(packet["count"], 5);
        assert_eq!(packet["id"], u32::MAX);
        assert_eq!(packet["reminder"]["id"], 12);
        assert_eq!(packet["reminder"]["duration_ms"], 60000);
        assert!(r.command("stop_reminder", &json!({"id":8}), 1).is_err());
        r.command("stop_reminder", &json!({"reminder_id":8}), 1)
            .unwrap();
        assert_eq!(
            r.command("get_reminders", &page, 2),
            Err("reminders_changed")
        );
    }
}
