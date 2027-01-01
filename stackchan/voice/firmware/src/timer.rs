//! Monotonic timer. Remote writes require the current revision.
#![forbid(unsafe_code)]
use crate::{number, Result};
use alloc::{format, string::String};
use serde_json::{json, Value};

#[derive(Debug, PartialEq, Eq, Clone, Copy)]
pub enum Phase {
    Idle,
    Running,
    Paused,
    Done,
}
#[derive(Debug, PartialEq, Eq, Clone, Copy)]
pub enum Action<'a> {
    Start(u32, &'a str),
    Pause,
    Resume,
    Cancel,
    Snooze,
    Status,
    Invalid,
}

pub struct Timer {
    pub phase: Phase,
    pub revision: u32,
    start: u32,
    duration: u32,
    remaining: u32,
    label: String,
}
impl Timer {
    pub fn new(revision: u32) -> Self {
        Self {
            phase: Phase::Idle,
            revision,
            start: 0,
            duration: 0,
            remaining: 0,
            label: String::new(),
        }
    }
    pub fn left(&self, now: u32) -> u32 {
        if self.phase == Phase::Running {
            self.remaining
                .saturating_sub(crate::elapsed(now, self.start))
        } else {
            self.remaining
        }
    }
    pub fn lights(&self, now: u32) -> u8 {
        if self.duration == 0 {
            0
        } else {
            (self.left(now) * 6).div_ceil(self.duration) as u8
        }
    }
    pub fn tick(&mut self, now: u32) -> bool {
        if self.phase == Phase::Running && self.left(now) == 0 {
            self.phase = Phase::Done;
            self.remaining = 0;
            self.revision = self.revision.wrapping_add(1);
            return true;
        }
        false
    }
    pub fn change(&mut self, action: Action, now: u32) -> Result<()> {
        use {Action::*, Phase::*};
        self.tick(now);
        match (action, self.phase) {
            (Status, _) => return Ok(()),
            (Start(seconds, label), Idle) if (1..=86400).contains(&seconds) && valid(label) => {
                self.start = now;
                self.label = label.into();
                self.remaining = seconds * 1000;
                self.duration = self.remaining;
                self.phase = Running;
            }
            (Pause, Running) => {
                self.remaining = self.left(now);
                self.phase = Paused;
            }
            (Resume, Paused) => {
                self.start = now;
                self.phase = Running;
            }
            (Snooze, Done) => {
                self.start = now;
                self.duration = 300000;
                self.remaining = self.duration;
                self.phase = Running;
            }
            (Cancel, Running | Paused | Done) => {
                self.phase = Idle;
                self.duration = 0;
                self.remaining = 0;
                self.label.clear();
            }
            _ => return Err("invalid_timer"),
        }
        self.revision = self.revision.wrapping_add(1);
        Ok(())
    }
    pub fn remote(&mut self, v: &Value, now: u32, lights: bool) -> Result<Value> {
        use Action::*;
        self.tick(now);
        if v["action"] != "status" && number(&v["revision"]) != Some(self.revision) {
            return Err("timer_changed");
        }
        let a = match v["action"].as_str() {
            Some("start") => Start(
                number(&v["seconds"]).ok_or("invalid_timer")?,
                v["label"].as_str().ok_or("invalid_timer")?,
            ),
            Some("pause") => Pause,
            Some("resume") => Resume,
            Some("cancel") => Cancel,
            Some("snooze") => Snooze,
            Some("status") => Status,
            _ => Invalid,
        };
        self.change(a, now)?;
        Ok(
            json!({"state":match self.phase{Phase::Idle=>"idle",Phase::Running=>"running",Phase::Paused=>"paused",Phase::Done=>"done"},
            "revision":self.revision,"label":self.label,"duration_ms":self.duration,"remaining_ms":self.left(now),"lights":lights}),
        )
    }
    pub fn message(&self, now: u32) -> String {
        let s = self.left(now).div_ceil(1000);
        let mut msg = match self.phase {
            Phase::Idle => return "タイマーは動いていないよ。".into(),
            Phase::Done => String::from("時間だよ！"),
            Phase::Paused => String::from("一時停止中。あと"),
            Phase::Running => String::from("あと"),
        };
        for (n, unit) in [(s / 3600, "時間"), (s / 60 % 60, "分"), (s % 60, "秒")] {
            if n > 0 {
                msg += &format!("{n}{unit}")
            }
        }
        if !self.label.is_empty() {
            msg += " ";
            msg += &self.label;
        }
        msg
    }
}
fn valid(s: &str) -> bool {
    s.len() <= 72 && !s.chars().any(char::is_control)
}
fn trim(s: &str) -> &str {
    s.trim_matches([' ', '　', '、'])
}

fn duration(s: &str) -> Option<(u32, &str)> {
    let digit = |c| {
        "一二三四五六七八九"
            .chars()
            .position(|x| x == c)
            .map(|n| n as u32 + 1)
    };
    let mut n = 0u32;
    let mut rest = s;
    let first = digit(s.chars().next()?);
    if let Some(num) = first {
        n = num;
        rest = &s[3..]
    }
    if let Some(t) = rest.strip_prefix('十') {
        rest = t;
        n = n.max(1) * 10;
        if let Some(last) = rest.chars().next().and_then(digit) {
            n += last;
            rest = &rest[3..]
        }
    } else if first.is_none() {
        for c in s.chars() {
            let Some(d) = c.to_digit(10).or_else(|| {
                "０１２３４５６７８９"
                    .chars()
                    .position(|x| x == c)
                    .map(|i| i as u32)
            }) else {
                break;
            };
            n = n.saturating_mul(10).saturating_add(d);
            rest = &rest[c.len_utf8()..]
        }
    }
    if rest == s {
        return None;
    }
    [("秒", 1), ("分", 60), ("時間", 3600)]
        .into_iter()
        .find_map(|(suffix, scale)| {
            trim(rest)
                .strip_prefix(suffix)
                .map(|t| (n.saturating_mul(scale), trim(t)))
        })
}

pub fn parse(s: &str) -> Option<Action<'_>> {
    use Action::*;
    let s = trim(s);
    let t = if let Some(cmd) = s.strip_prefix("タイマー") {
        let cmd = trim(cmd);
        let cmd = trim(cmd.strip_prefix('を').unwrap_or(cmd));
        match cmd {
            "あと何分" | "あと何秒" | "の残り時間" | "確認" | "の残り" | "はあと何分" => {
                return Some(Status)
            }
            "一時停止" | "一時停止して" => return Some(Pause),
            "再開" | "再開して" => return Some(Resume),
            "止めて" | "キャンセル" | "停止" | "消して" => return Some(Cancel),
            "あと5分" | "もう5分" | "あと５分" => return Some(Snooze),
            _ => cmd,
        }
    } else {
        s
    };
    let (seconds, mut rest) = duration(t)?;
    let mut label = "";
    if t == s && (rest.starts_with("後に") || rest.starts_with("後、")) {
        let after = &rest["後に".len()..];
        let what = ["教えて", "知らせて", "思い出させて"]
            .into_iter()
            .find_map(|end| after.strip_suffix(end))?;
        let what = trim(what);
        label = trim(
            what.strip_suffix("って")
                .or_else(|| {
                    what.strip_suffix('と')
                        .filter(|p| p.chars().last().is_some_and(|c| c >= '一'))
                })
                .unwrap_or(what),
        );
    } else {
        if t == s {
            rest = trim(trim(rest.strip_prefix('の').unwrap_or(rest)).strip_prefix("タイマー")?)
        }
        if !matches!(
            rest,
            "" | "をセットして"
                | "セットして"
                | "をかけて"
                | "かけて"
                | "お願い"
                | "をお願い"
                | "にセットして"
                | "でお願い"
                | "をセットしてください"
                | "にして"
        ) {
            return None;
        }
    }
    Some(if (1..=86400).contains(&seconds) && valid(label) {
        Start(seconds, label)
    } else {
        Invalid
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn speech() {
        for (text, s, label) in [
            ("二十五分のタイマーをセットしてください", 1500, ""),
            ("十分タイマー", 600, ""),
            ("五秒後にしごとって教えて", 5, "しごと"),
            ("３分タイマー", 180, ""),
            ("タイマーを 25 分にセットして", 1500, ""),
            ("24時間後に知らせて", 86400, ""),
            ("5秒後に休憩と知らせて", 5, "休憩"),
        ] {
            assert_eq!(parse(text), Some(Action::Start(s, label)))
        }
        for s in [
            "タイマーとは何",
            "10分後に出かける",
            "タイマー止めてと言った",
            "今日3分タイマー",
        ] {
            assert_eq!(parse(s), None)
        }
        for s in [
            "0秒タイマー",
            "25時間タイマー",
            "999999999999999999999秒タイマー",
        ] {
            assert_eq!(parse(s), Some(Action::Invalid))
        }
    }
    #[test]
    fn stale_revision_pause_and_wrap() {
        let mut timer = Timer::new(7);
        timer
            .change(Action::Start(6, "休憩"), u32::MAX - 2500)
            .unwrap();
        assert_eq!(timer.left(499), 3000);
        assert_eq!(
            timer.remote(&json!({"revision":7,"action":"cancel"}), 500, true),
            Err("timer_changed")
        );
        timer.change(Action::Pause, 500).unwrap();
        timer.change(Action::Resume, 60000).unwrap();
        assert!(!timer.tick(62998));
        assert!(timer.tick(62999));
        assert_eq!(timer.lights(62999), 0);
        timer.change(Action::Snooze, 63000).unwrap();
        assert_eq!(timer.lights(63000), 6);
    }
}
