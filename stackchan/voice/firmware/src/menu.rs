//! Touch navigation. Page selection and physical confirmation stay on the
//! device. The UI and remote both use State::configure for NVS updates.
#![forbid(unsafe_code)]
use crate::{
    number,
    render::{Face, Panel},
    sense::{ACTIONS, LABELS},
    settings::Mic,
    state::{Source, State, Work},
    timer::{Action, Phase},
    Result, Store,
};
use alloc::{format, string::String, vec::Vec};
use serde_json::Value;

#[derive(Default, Clone, Copy, Debug, PartialEq, Eq)]
pub enum Page {
    #[default]
    Talk,
    Follow,
    Auto,
    Head,
    Surround,
    Audio,
    Input,
    Length,
    Screen,
    Sleep,
    Info,
    Hardware,
    Usage,
    Plugins,
    Install,
    Timer,
    Memory,
    Entries,
    Delete,
    Organize,
    Faces,
    Confirm,
}
use Page::*;
impl Page {
    fn tab(self) -> usize {
        match self {
            Talk | Follow | Auto | Head | Surround => 0,
            Audio | Input | Length => 1,
            Screen | Sleep => 2,
            Info | Hardware | Plugins | Install | Usage | Timer => 3,
            _ => 4,
        }
    }
}
#[derive(Default)]
pub struct Data {
    pub ready: [bool; 7],
    pub power: i32,
    pub mv: i32,
    pub sd_present: Option<bool>,
    pub sd: u64,
    pub free: u64,
    pub version: &'static str,
    pub ip: String,
    pub totals: Value,
    pub budget: Value,
    pub summary: Value,
    pub item: Value,
    pub faces: Vec<String>,
    pub face_on: bool,
}

#[derive(Default)]
pub struct Menu {
    pub page: Page,
    pub period: usize,
    pub entry: usize,
    pub person: usize,
    plugin: usize,
    mask: u16,
    id: u32,
    confirm: Option<Work>,
    warning: bool,
}
pub enum Effect {
    None,
    Forget(u32),
    Organize,
    Toggle(bool),
}
const PLUGINS: [&str; 11] = [
    "音声入力",
    "カメラ",
    "Bluetooth",
    "首の動き",
    "AI会話",
    "記憶",
    "回答キャッシュ",
    "履歴",
    "プロンプト再利用",
    "自律動作",
    "呼びかけ",
];
fn on(b: bool) -> &'static str {
    if b {
        "オン"
    } else {
        "オフ"
    }
}
fn next(x: u16, list: &[u16]) -> u16 {
    list[(list.iter().position(|n| *n == x).map_or(0, |p| p + 1)) % list.len()]
}
fn step(x: u16, min: u16, max: u16, n: u16) -> u16 {
    if x >= max {
        min
    } else {
        x + n
    }
}
pub fn hit(x: u16, y: u16) -> Option<(bool, usize)> {
    if x >= 320 || y >= 230 {
        return None;
    }
    Some(if y < 30 {
        (true, usize::from(x / 64))
    } else {
        (false, usize::from((y - 30) / 40))
    })
}
impl Menu {
    pub fn open(&mut self, a: &mut State, t: u32) {
        if a.busy() {
            return;
        }
        *self = Menu {
            mask: a.plugins,
            ..Self::default()
        };
        a.wake(t);
        a.view.menu = Some(Panel::default());
        a.view.since = t;
    }
    pub fn panel(&self, a: &State, d: &Data, t: u32) -> Panel {
        let b = a.cfg.behavior;
        let m = a.cfg.mic;
        let s = a.cfg.screen;
        let mut rows: [String; 5] = core::array::from_fn(|_| String::new());
        rows[4] = if self.warning {
            "変更できませんでした / とじる".into()
        } else {
            "とじる".into()
        };
        let person = d
            .faces
            .get(self.person)
            .map(String::as_str)
            .unwrap_or("未登録");
        let set: [String; 4] = match self.page {
            Talk => [
                format!(
                    "会話先　{}",
                    if a.local {
                        "ローカル"
                    } else {
                        "クラウド"
                    }
                ),
                format!(
                    "音声　{}",
                    if !a.has(crate::MIC) {
                        "未導入"
                    } else {
                        ["オフ", "タップ", "呼びかけ", "タップと呼びかけ"][usize::from(b.voice)]
                    }
                ),
                format!(
                    "履歴　{}",
                    ["保存しない", "履歴のみ", "履歴と記憶"][usize::from(b.history)]
                ),
                "呼ばれた後の会話・センサーへ".into(),
            ],
            Follow => [
                format!(
                    "開始　{}",
                    if b.wake_only {
                        "合言葉だけ"
                    } else {
                        "名前でも反応"
                    }
                ),
                format!(
                    "会話　{}",
                    ["毎回名前で呼ぶ", "しばらく継続", "継続"][usize::from(b.follow)]
                ),
                format!("継続時間　{}分", b.minutes),
                "自律動作・センサーへ".into(),
            ],
            Auto => [
                format!(
                    "自律　{}",
                    if !a.has(crate::AUTONOMY) {
                        "未導入"
                    } else {
                        ["オフ", "表情のみ", "表情と首"][usize::from(b.auto)]
                    }
                ),
                format!("間隔　{}秒", b.interval),
                if a.paused {
                    "自律動作を再開"
                } else {
                    "自律動作を一時停止"
                }
                .into(),
                "センサーの動作へ".into(),
            ],
            Head | Surround => core::array::from_fn(|i| {
                if self.page == Head && i == 3 {
                    return "ほかのセンサーへ".into();
                }
                let n = if self.page == Head { i } else { i + 3 };
                let action = if d.ready[n] {
                    ACTIONS[usize::from(b.action(n))]
                } else {
                    "未接続"
                };
                format!("{}　{}", LABELS[n], action)
            }),
            Audio => [
                format!("録音音量　{}%", m.gain),
                format!("検出感度　{} / 5", m.sensitivity),
                "録音時間の設定へ".into(),
                format!(
                    "入力　{}　設定へ",
                    if m.pdm { "PDM (PORT.B)" } else { "内蔵" }
                ),
            ],
            Input => [
                format!("内蔵マイク　{}", on(!m.pdm)),
                format!("PDM (PORT.B)　{}", on(m.pdm)),
                "音量・感度・時間を標準に戻す".into(),
                format!("声のライト　{}", on(b.lights)),
            ],
            Length => [
                format!("無音終了　{}ms", m.silence),
                format!("開始待ち　{}秒", m.wait / 1000),
                format!("録音上限　{}秒", m.max / 1000),
                "マイク設定に戻る".into(),
            ],
            Screen => [
                format!("文字　{}px", s.font),
                format!("吹き出し　{}px", s.width),
                format!("速度　{}px/秒", s.speed),
                "スリープ設定へ".into(),
            ],
            Sleep => [
                format!("自動スリープ　{}", on(b.sleep)),
                format!("待ち時間　{}秒", b.after),
                format!("明るさ　{}%", b.dim),
                "今すぐ眠る".into(),
            ],
            Info => [
                if d.power < 0 {
                    "電池　不明".into()
                } else {
                    format!("電池　{}%　{}mV　詳細へ", d.power, d.mv)
                },
                "タイマーへ".into(),
                "使用量・予算へ".into(),
                "プラグインへ".into(),
            ],
            Timer => [
                a.timer.message(t),
                match a.timer.phase {
                    Phase::Idle => "1分スタート",
                    Phase::Paused => "再開",
                    Phase::Running => "一時停止",
                    Phase::Done => "5分延長",
                }
                .into(),
                if a.timer.phase == Phase::Idle {
                    "3分スタート"
                } else {
                    "タイマーを止める"
                }
                .into(),
                "情報に戻る".into(),
            ],
            Hardware => [
                format!("AKFW　{}", d.version),
                format!("Wi-Fi　{}", d.ip),
                if d.sd == 0 {
                    match d.sd_present {
                        Some(false) => "SD　カードなし",
                        Some(true) => "SD　読み込み失敗",
                        None => "SD　未認識",
                    }
                    .into()
                } else {
                    format!("SD 空き {} / {} MB", d.free / 1000000, d.sd / 1000000)
                },
                format!("マイク　{}　音量 {}", a.hearing(), a.mic.rms),
            ],
            Usage => [
                format!("期間　{}", ["今日", "7日", "今月", "30日"][self.period]),
                format!(
                    "入力 {}　出力 {}",
                    d.totals["input_tokens"], d.totals["output_tokens"]
                ),
                format!(
                    "再利用 {}　音声 {}秒",
                    d.totals["cached_input_tokens"],
                    d.totals["stt_ms"].as_u64().unwrap_or_default() / 1000
                ),
                if d.budget["week_limit"].is_number() {
                    format!(
                        "今週 {:.1} / {:.0} クレジット",
                        d.budget["week_used"].as_f64().unwrap_or_default(),
                        d.budget["week_limit"].as_f64().unwrap_or_default()
                    )
                } else {
                    format!(
                        "今月 {:.2} ドル",
                        d.budget["monthly_usd"].as_f64().unwrap_or_default()
                    )
                },
            ],
            Plugins => [
                format!("{}/11　{}", self.plugin + 1, PLUGINS[self.plugin]),
                format!("選択　{}", on(self.mask & (1 << self.plugin) != 0)),
                "次のプラグイン".into(),
                "導入内容を確認".into(),
            ],
            Install => [
                format!("選択　{}個", self.mask.count_ones()),
                "PCにUSBでつないでね".into(),
                "管理アプリから書き込み".into(),
                [
                    "この構成で導入を依頼",
                    "PCの受付を待っています",
                    "PCで受付済み",
                    "導入できませんでした",
                ][a.plugin.state]
                    .into(),
            ],
            Memory => [
                format!(
                    "記憶を見る　{}件",
                    number(&d.summary["count"]).unwrap_or_default()
                ),
                "記憶の整理へ".into(),
                format!(
                    "整理　{}",
                    if d.summary["organize_mode"] == "ask" {
                        "確認する"
                    } else {
                        "自動"
                    }
                ),
                if d.face_on {
                    "顔の登録・確認へ"
                } else {
                    "顔の登録はオフ"
                }
                .into(),
            ],
            Entries => [
                format!(
                    "{} / {}",
                    if d.item["entry_id"].is_number() {
                        self.entry + 1
                    } else {
                        0
                    },
                    d.summary["count"]
                ),
                d.item["text"].as_str().unwrap_or("記憶はありません").into(),
                "次の記憶".into(),
                "この記憶の削除を確認".into(),
            ],
            Delete => [
                d.item["text"].as_str().unwrap_or("記憶なし").into(),
                "この記憶だけを削除します".into(),
                "削除する".into(),
                "削除せずに戻る".into(),
            ],
            Organize => [
                format!("保存済み　{}件", d.summary["count"]),
                "手動で覚えた記憶は残します".into(),
                "記憶を整理する".into(),
                "戻る".into(),
            ],
            Faces => [
                "顔写真を照合する".into(),
                if a.enrollment.is_empty() {
                    "音声で「顔を覚えて、名前」".into()
                } else {
                    format!("{}を登録する", a.enrollment)
                },
                format!("登録　{}　次へ", person),
                "選んだ登録の削除を確認".into(),
            ],
            Confirm => [
                match &self.confirm {
                    Some(Work::FaceCheck) => "顔を照合します".into(),
                    Some(Work::FaceEnroll(n)) => format!("{}を登録します", n),
                    Some(Work::FaceRemove(_)) => format!("{}の登録を削除します", person),
                    _ => "操作を確認してください".into(),
                },
                if matches!(self.confirm, Some(Work::FaceRemove(_))) {
                    "RapidAPI の登録も消えます"
                } else {
                    "写真を RapidAPI に送ります"
                }
                .into(),
                "実行する".into(),
                "中止する".into(),
            ],
        };
        for (i, v) in set.into_iter().enumerate() {
            rows[i] = v
        }
        Panel {
            tab: self.page.tab(),
            rows,
        }
    }

    pub fn press(
        &mut self,
        a: &mut State,
        d: &Data,
        s: &impl Store,
        xy: (u16, u16),
        t: u32,
        seed: u32,
    ) -> Result<Effect> {
        let Some((tab, row)) = hit(xy.0, xy.1) else {
            return Ok(Effect::None);
        };
        if !a.menu() {
            return Err("menu_closed");
        }
        a.view.since = t;
        a.last_activity = t;
        self.warning = false;
        let result = self.apply(a, d, s, tab, row, t, seed);
        self.warning = result.is_err();
        result
    }
    #[allow(clippy::too_many_arguments)]
    fn apply(
        &mut self,
        a: &mut State,
        d: &Data,
        store: &impl Store,
        tab: bool,
        r: usize,
        t: u32,
        seed: u32,
    ) -> Result<Effect> {
        if tab {
            self.confirm = None;
            self.page = [Talk, Audio, Screen, Info, Memory][r];
            return Ok(Effect::None);
        }
        if r == 4 {
            self.confirm = None;
            a.view.menu = None;
            a.say(t, "またね", Face::Happy, 1000);
            return Ok(Effect::None);
        }
        let mut b = a.cfg.behavior;
        let mut m = a.cfg.mic;
        let mut s = a.cfg.screen;
        match (self.page, r) {
            (Talk, 0) => a.local = !a.local,
            (Talk, 1) => b.voice = (b.voice + 1) % if a.has(crate::LIVE_VOICE) { 4 } else { 2 },
            (Talk, 2) => b.history = (b.history + 1) % 3,
            (Talk, 3) => self.page = Follow,
            (Follow, 0) => b.wake_only = !b.wake_only,
            (Follow, 1) => b.follow = (b.follow + 1) % 3,
            (Follow, 2) => b.minutes = next(b.minutes, &[1, 3, 5, 10]),
            (Follow, 3) => self.page = Auto,
            (Auto, 0) if a.has(crate::AUTONOMY) => {
                b.auto = (b.auto + 1) % if a.has(crate::MOTION) { 3 } else { 2 }
            }
            (Auto, 1) => b.interval = next(b.interval, &[15, 30, 60, 180, 300]),
            (Auto, 2) if a.has(crate::AUTONOMY) && b.auto != 0 => a.paused = !a.paused,
            (Auto, 3) => self.page = Head,
            (Head, 3) => self.page = Surround,
            (Head | Surround, i) => {
                let n = if self.page == Head { i } else { i + 3 };
                if d.ready[n] {
                    let mut choice = (b.actions[n] + 1) % 7;
                    if choice == 1 && (!a.has(crate::MIC) || b.voice == 0 || b.wake_only && n > 2) {
                        choice = 2
                    }
                    b.actions[n] = choice;
                }
            }
            (Audio, 0) => m.gain = step(m.gain, 50, 300, 25),
            (Audio, 1) => m.sensitivity = m.sensitivity % 5 + 1,
            (Audio, 2) => self.page = Length,
            (Audio, 3) => self.page = Input,
            (Input, 0 | 1) => m.pdm = r == 1,
            (Input, 2) => {
                m = Mic {
                    pdm: m.pdm,
                    ..Mic::default()
                }
            }
            (Input, 3) => b.lights = !b.lights,
            (Length, 0) => m.silence = step(m.silence, 500, 5000, 250),
            (Length, 1) => m.wait = step(m.wait, 1000, 10000, 1000),
            (Length, 2) => m.max = step(m.max, 4000, 20000, 1000),
            (Length, 3) => self.page = Audio,
            (Screen, 0) => s.font = next(s.font, &[12, 16, 20, 24]),
            (Screen, 1) => s.width = next(s.width, &[160, 220, 280]),
            (Screen, 2) => s.speed = next(s.speed, &[20, 38, 60]),
            (Screen, 3) => self.page = Sleep,
            (Sleep, 0) => b.sleep = !b.sleep,
            (Sleep, 1) => b.after = next(b.after, &[30, 60, 180, 300, 600]),
            (Sleep, 2) => b.dim = next(b.dim, &[5, 10, 20, 30]),
            (Sleep, 3) => a.sleep(t),
            (Info, i) => self.page = [Hardware, Timer, Usage, Plugins][i],
            (Hardware, _) => self.page = Info,
            (Usage, _) => self.period = (self.period + 1) % 4,
            (Timer, 1) => a.timer.change(
                match a.timer.phase {
                    Phase::Running => Action::Pause,
                    Phase::Paused => Action::Resume,
                    Phase::Done => Action::Snooze,
                    Phase::Idle => Action::Start(60, ""),
                },
                t,
            )?,
            (Timer, 2) => a.timer.change(
                if a.timer.phase == Phase::Idle {
                    Action::Start(180, "")
                } else {
                    Action::Cancel
                },
                t,
            )?,
            (Timer, 3) => self.page = Info,
            (Plugins, 1) => self.mask ^= 1 << self.plugin,
            (Plugins, 0 | 2) => self.plugin = (self.plugin + 1) % 11,
            (Plugins, 3) => self.page = Install,
            (Install, 3) => a.plugin.queue(self.mask, seed)?,
            (Memory, 0) => self.page = Entries,
            (Memory, 1) => self.page = Organize,
            (Memory, 2) => return Ok(Effect::Toggle(d.summary["organize_mode"] != "ask")),
            (Memory, 3) if d.face_on => {
                self.person = 0;
                self.page = Faces
            }
            (Entries, 2) => {
                self.entry =
                    (self.entry + 1) % d.summary["count"].as_u64().unwrap_or(1).max(1) as usize
            }
            (Entries, 3) => {
                self.id = number(&d.item["entry_id"]).ok_or("no_entry")?;
                self.page = Delete
            }
            (Delete, 2) => {
                self.page = Entries;
                if number(&d.item["entry_id"]) != Some(self.id) {
                    return Err("memory_changed");
                }
                self.entry = 0;
                return Ok(Effect::Forget(self.id));
            }
            (Delete, 3) => self.page = Entries,
            (Organize, 2) => {
                self.page = Memory;
                return Ok(Effect::Organize);
            }
            (Organize, 3) => self.page = Memory,
            (Faces, 2) => self.person = (self.person + 1) % d.faces.len().max(1),
            (Faces, i) => {
                self.confirm = Some(match i {
                    0 if !d.faces.is_empty() => Work::FaceCheck,
                    1 if !a.enrollment.is_empty() => Work::FaceEnroll(a.enrollment.clone()),
                    3 if self.person < d.faces.len() => Work::FaceRemove(self.person),
                    _ => return Err("face_empty"),
                });
                self.page = Confirm;
            }
            (Confirm, 2) => {
                let action = self.confirm.take().ok_or("no_action")?;
                a.view.menu = None;
                a.begin(Source::Face, 0, t)?;
                a.queue(action);
            }
            (Confirm, 3) => {
                self.confirm = None;
                self.page = Faces
            }
            _ => {}
        }
        if b != a.cfg.behavior {
            a.configure(store, "behavior_config", &b.json(), 0, t)?;
        }
        if m != a.cfg.mic {
            a.configure(store, "mic_config", &m.json(), 0, t)?;
        }
        if s != a.cfg.screen {
            a.configure(store, "screen_config", &s.json(), 0, t)?;
        }
        Ok(Effect::None)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{settings::Settings, test_store::Fake};
    #[test]
    fn hardware_page_distinguishes_the_slot_switch_from_capacity() {
        let state = State::new(Settings::load(&Fake::default()).unwrap(), 1535, false, 0, 1);
        let menu = Menu {
            page: Hardware,
            ..Default::default()
        };
        let mut data = Data::default();
        for (present, label) in [
            (None, "未認識"),
            (Some(false), "カードなし"),
            (Some(true), "読み込み失敗"),
        ] {
            data.sd_present = present;
            assert!(menu.panel(&state, &data, 0).rows[2].contains(label));
        }
        data.sd = 10_000_000;
        assert!(menu.panel(&state, &data, 0).rows[2].contains("0 / 10 MB"));
    }
    #[test]
    fn touch_bounds_persistence_and_consent() {
        let s = Fake::default();
        let mut a = State::new(Settings::load(&s).unwrap(), 1535, false, 0, 1);
        let mut m = Menu::default();
        let d = Data {
            face_on: true,
            faces: alloc::vec!["A".into()],
            ..Default::default()
        };
        m.open(&mut a, 1);
        for (i, xy) in [(64, 20), (20, 160), (20, 80), (319, 0), (30, 160), (12, 32)]
            .into_iter()
            .enumerate()
        {
            m.press(&mut a, &d, &s, xy, i as u32, 1).unwrap();
        }
        assert!(Settings::load(&s).unwrap().mic.pdm);
        assert_eq!(m.page, Confirm);
        assert!(a.work.is_none());
        m.press(&mut a, &d, &s, (0, 229), 20, 1).unwrap();
        assert!(!a.menu() && a.work.is_none());
        assert!(hit(320, 0).is_none() && hit(0, 230).is_none());
    }
    #[test]
    fn no_sensor_cannot_rewrite_saved_action() {
        let s = Fake::default();
        let mut a = State::new(Settings::load(&s).unwrap(), 1535, false, 0, 1);
        let mut m = Menu::default();
        m.open(&mut a, 1);
        m.page = Head;
        let action = a.cfg.behavior.actions;
        m.press(&mut a, &Data::default(), &s, (1, 45), 2, 3)
            .unwrap();
        assert_eq!(a.cfg.behavior.actions, action);
    }
}
