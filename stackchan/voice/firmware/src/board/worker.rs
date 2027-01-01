//! Serialized worker for STT, chat, explicit voice output and local commands.
//! No automatic retry, fallback to a second provider or background prompting.
use super::{
    app, cfg, delay, epoch,
    flash::Flash,
    hardware::INFO,
    http::{self, ACCOUNTS},
    ms, net, storage,
    sys::esp_random,
    HISTORY, MEMORY,
};
use crate::{
    clip,
    cloud::{self, Request},
    dialog,
    listen::Trigger,
    memory,
    render::Face,
    state::{Sound, Source, Work},
    timer,
    usage::{Count, Outcome},
    Result,
};
use alloc::{format, string::String, vec::Vec};

fn budget() -> String {
    let v = ACCOUNTS.get().with(|a| a.ledger.json(net::now()));
    match v["reason"].as_str() {
        Some(s) if !s.is_empty() => s.into(),
        _ if v.get("week_limit").is_some() => format!(
            "本体は今週 {:.2} / {:.0}、今期 {:.2} / {:.0} クレジット使ったよ",
            v["week_used"].as_f64().unwrap_or_default(),
            v["week_limit"].as_f64().unwrap_or_default(),
            v["month_used"].as_f64().unwrap_or_default(),
            v["month_limit"].as_f64().unwrap_or_default()
        ),
        _ => format!(
            "今月は約 {:.3} ドル使ったよ",
            v["monthly_usd"].as_f64().unwrap_or_default()
        ),
    }
}

fn local_reply(q: &str, name: &str, listener: &str) -> Result<Option<String>> {
    let q = q.trim().trim_end_matches(['。', '！', '!', '?', '？']);
    if let Some(greeting) = dialog::short_local(q) {
        return Ok(Some(if listener.is_empty() {
            greeting.into()
        } else {
            format!("{listener}さん、{greeting}")
        }));
    }
    if let Some(answer) = crate::usage::calendar_answer(q, net::now()) {
        return Ok(Some(answer));
    }
    if let Some(action) = timer::parse(q) {
        return app(|a| {
            a.timer.change(action, ms())?;
            Ok(Some(a.timer.message(ms())))
        });
    }
    let reply = match q {
        "予算" | "今週の予算" | "budget" | "利用枠" | "残りのクレジット" | "クレジット残高" => {
            budget()
        }
        "バージョン" | "ファームウェアのバージョン" | "version" => {
            format!("AKFW {} だよ", cfg::FIRMWARE_VERSION)
        }
        "あなたの名前は"
        | "名前は"
        | "なまえは"
        | "きみの名前は"
        | "きみのなまえは"
        | "名前を教えて" => {
            format!("{name}だよ")
        }
        "わたしはだれ"
        | "わたしのなまえは"
        | "私は誰"
        | "私はだれ"
        | "ぼくはだれ"
        | "僕は誰"
        | "私の名前は"
        | "僕の名前は" => {
            if listener.is_empty() {
                "まだわからないよ。顔の確認は本体のメニューからできるよ".into()
            } else {
                format!("{listener}さんだね")
            }
        }
        _ if q == "本体情報"
            || q.contains("何ができ")
            || q.contains("なにができ")
            || q.contains("プラグイン")
            || q == "機能を教えて" =>
        {
            let mut features = format!("AKFW {}。", cfg::FIRMWARE_VERSION);
            let mut count = 0;
            for (bit, feature) in [
                (crate::MIC, "音声入力"),
                (crate::CHAT, "会話"),
                (crate::MEMORY, "記憶"),
                (crate::MOTION, "首の操作"),
                (crate::CAMERA, "カメラ"),
                (crate::BLE, "Bluetooth"),
            ] {
                if cfg::PLUGINS & bit != 0 {
                    if count > 0 {
                        features.push('、')
                    }
                    features.push_str(feature);
                    count += 1;
                }
            }
            if count > 0 {
                features.push_str("が使えるよ")
            }
            features
        }
        _ if q.contains("バッテリー")
            || q.contains("電池残量")
            || matches!(q, "充電は" | "電池" | "電池は" | "battery") =>
        {
            INFO.get().with(|i| {
                if i.percent() < 0 {
                    "電池は測れなかったよ".into()
                } else {
                    format!("電池はだいたい {}% だよ", i.percent())
                }
            })
        }
        _ if q.contains("SDカード") || matches!(q, "SD" | "sd" | "空き容量") => {
            INFO.get().with(|i| {
                if i.total == 0 {
                    match i.sd_present {
                        Some(false) => "カードは入っていないよ",
                        Some(true) => "カードはあるけど読み込めなかったよ",
                        None => "カードを確認できなかったよ",
                    }
                    .into()
                } else {
                    format!("空きは {} MB だよ", i.free / 1000000)
                }
            })
        }
        _ if dialog::usage_question(q) => ACCOUNTS.get().with(|a| a.usage.answer(net::now(), q))?,
        _ if q.contains("顔を覚えて")
            || q.contains("顔を忘れて")
            || q.contains("かおをおぼえて")
            || q.contains("かおをわすれて") =>
        {
            "顔の登録と削除は本体のメニューで確認してね".into()
        }
        _ => {
            let Some(fact) = memory::explicit(q) else {
                return Ok(None);
            };
            if cfg::PLUGINS & crate::MEMORY == 0 {
                return Err("memory_offline");
            }
            MEMORY.get().with(|m| {
                m.remember(&Flash, &memory::key("note", &fact), &fact, 0, true, epoch())
            })?;
            "覚えたよ".into()
        }
    };
    Ok(Some(reply))
}

fn text(q: &str, src: Source, count: &mut Count, cached: &mut bool) -> Result<Option<String>> {
    let (name, listener, b, local) = app(|a| {
        (
            a.cfg.name.clone(),
            a.speaker.clone(),
            a.cfg.behavior,
            a.local,
        )
    });
    let q = clip(q.trim(), 280);
    if src == Source::Speech {
        if let Some(name) = super::faces::enrollment(q) {
            app(|a| a.enrollment = name.into());
            return Ok(Some(
                "本体の記憶メニューで、名前と送信先を確認してね".into(),
            ));
        }
    }
    if let Some(p) = dialog::pc_request(q) {
        if p.is_empty() {
            return Ok(Some("パソコンに何をきく？".into()));
        }
        app(|a| a.queue_agent(ms(), unsafe { esp_random() }, p));
        return Ok(None);
    }
    if let Some(reply) = local_reply(q, &name, &listener)? {
        return Ok(Some(reply));
    }
    if cfg::PLUGINS & crate::CHAT == 0 {
        return Err("feature_not_installed");
    }
    if memory::sensitive(q) {
        return Err("sensitive");
    }
    let memory = cfg::PLUGINS & crate::MEMORY != 0 && b.history == 2;
    let history = cfg::PLUGINS & crate::HISTORY != 0 && b.history > 0;
    let use_cache = b.history > 0 && cfg::PLUGINS & crate::ANSWER_CACHE != 0;
    let (context, mood) = if memory {
        MEMORY
            .get()
            .with(|m| (m.context(&Flash, q, epoch()), m.brain.mood()))
    } else {
        (String::new(), 0.)
    };
    let messages = HISTORY.get().with(|h| {
        h.messages(
            q,
            dialog::Prompt {
                name: &name,
                context: &context,
                history,
                listener: !listener.is_empty(),
                mood,
                stable_prefix: cfg::PLUGINS & crate::PROMPT_CACHE != 0,
            },
        )
    });
    let req = Request::text(if local { http::LOCAL_CHAT } else { http::CHAT }, messages)?;
    let sd = super::card::Turn::open(&req, use_cache, history);
    let hit = if use_cache {
        HISTORY
            .get()
            .with(|h| h.cached(&req.body, local, ms()))
            .or_else(|| sd.as_ref().and_then(super::card::Turn::lookup))
    } else {
        None
    };
    let reply = if let Some(hit) = hit {
        *cached = true;
        hit
    } else {
        app(|a| {
            a.stage = "chat";
            a.say(ms(), "かんがえ中…", Face::Thinking, 60000)
        });
        let (v, usage) = http::call(&req)?;
        count.input = count.input.saturating_add(usage.input);
        count.cached = count.cached.saturating_add(usage.cached);
        count.output = count.output.saturating_add(usage.output);
        req.result(&v)?
    };
    // Settings can change while awaiting the provider. Never save a prior turn
    // under newly disabled history settings or persist a recognized person's name.
    let mode = app(|a| a.cfg.behavior.history);
    if mode > 0 && !memory::sensitive(&reply) {
        if use_cache && !*cached {
            HISTORY
                .get()
                .with(|h| h.cache(req.body, local, ms(), &reply))
        }
        if let Some(turn) = sd {
            turn.finish(q, &reply, *cached);
        }
    }
    if history && mode > 0 {
        HISTORY.get().with(|h| h.append(storage(), q, &reply))?
    }
    if memory && mode == 2 && epoch() != 0 {
        MEMORY
            .get()
            .with(|m| {
                let time = epoch();
                m.learn(&Flash, storage(), time, dialog::sentiment(q))?;
                if q.len() >= 12 && q.len() <= 180 && !q.chars().any(char::is_control) {
                    m.remember(&Flash, &memory::key("turn", q), q, 3, false, time)?;
                }
                Ok::<(), &'static str>(())
            })
            .ok();
    }
    let who = if listener.is_empty() {
        "あなた".into()
    } else {
        format!("{listener}さん")
    };
    Ok(Some(clip(&reply, 600).replace("[[listener]]", &who)))
}

fn audio(
    pcm: Vec<i16>,
    trigger: Trigger,
    g: u32,
    src: Source,
    count: &mut Count,
    cached: &mut bool,
) -> Result<Option<String>> {
    let start = ms();
    let (local, name) = app(|a| {
        if a.mic_generation != g || !trigger.permitted(a.cfg.behavior) || a.cfg.behavior.voice == 0
        {
            return Err("voice_changed");
        }
        a.stage = "transcribe";
        if trigger != Trigger::Ambient {
            a.say(start, "ききとり中…", Face::Thinking, 60000)
        }
        Ok((a.local, a.cfg.name.clone()))
    })?;
    // SAFETY: Xtensa is little endian, i16 has no padding. stt copies the data.
    let bytes = unsafe {
        core::slice::from_raw_parts(pcm.as_ptr().cast(), core::mem::size_of_val(&pcm[..]))
    };
    let req = Request::stt(if local { http::LOCAL_STT } else { http::STT }, bytes)?;
    drop(pcm);
    let recognition = http::call(&req).and_then(|(response, usage)| {
        *count = usage;
        req.result(&response)
    });
    drop(req);
    let heard_at = ms();
    let transcript = recognition
        .as_deref()
        .unwrap_or_default()
        .trim_matches(['「', '」', '“', '”', '"', '\n', ' ']);
    let called = dialog::called(transcript, &name);
    if app(|a| {
        if g != a.mic_generation {
            return true;
        }
        if matches!(trigger, Trigger::Ambient | Trigger::Follow) {
            let reason = match &recognition {
                Err("empty_reply") => "empty",
                Err(_) => "error",
                Ok(_) if called.is_some() => "called",
                Ok(_) if trigger == Trigger::Follow => "follow",
                _ => "no_name",
            };
            a.mic
                .ambient
                .finish(heard_at, reason, heard_at.wrapping_sub(start));
        }
        false
    }) {
        return Err("voice_changed");
    }
    recognition.as_ref().map_err(|e| *e)?;
    if src == Source::Transcribe {
        return Ok(Some(transcript.into()));
    }
    if src == Source::Calibration {
        let matched = called == Some("おはよう");
        app(|a| {
            a.trial.elapsed = ms().wrapping_sub(start);
            a.trial.stage = if matched {
                a.trial.suggested = a.trial.candidate;
                "matched"
            } else {
                "mismatch"
            };
        });
        return Ok(Some(
            if matched {
                "聞き取れたよ！"
            } else {
                "テスト終了"
            }
            .into(),
        ));
    }
    if trigger == Trigger::Ambient && called.is_none() {
        return Err("no_name");
    }
    let out = text(called.unwrap_or(transcript), src, count, cached)?;
    if out.is_some() {
        app(|a| {
            a.follow
                .replied(ms(), trigger != Trigger::Follow || called.is_some())
        })
    }
    Ok(out)
}

fn process(
    src: Source,
    work: Work,
    count: &mut Count,
    cached: &mut bool,
) -> Result<Option<String>> {
    match work {
        Work::Audio(pcm, trigger, g) => audio(pcm, trigger, g, src, count, cached),
        Work::Once(q) => {
            let ep = if app(|a| a.local) {
                http::LOCAL_CHAT
            } else {
                http::CHAT
            };
            let req = Request::once(ep, &q)?;
            let (v, usage) = http::call(&req)?;
            *count = usage;
            req.result(&v).map(Some)
        }
        Work::Text(q) => {
            let name = app(|a| a.cfg.name.clone());
            text(dialog::called(&q, &name).unwrap_or(&q), src, count, cached)
        }
        Work::Speak(q) => {
            let req = Request::speech(http::CHAT, &q)?;
            let (v, usage) = http::call(&req)?;
            *count = usage;
            let (rate, pcm) = cloud::decode_speech(&v)?;
            app(|a| a.sound = Some(Sound::Voice(rate, pcm)));
            Ok(Some(q))
        }
        other => super::faces::operation(other).map(Some),
    }
}

fn error_text(error: &str) -> String {
    match error {
        "budget_exceeded" => budget(),
        "wifi_offline" => "Wi-Fiにつながっていないよ".into(),
        "no_name" => "".into(),
        "voice_changed" | "cancelled" => "設定が変わったのでやめたよ".into(),
        "empty_reply" => "もう一度話してね".into(),
        "sensitive" | "memory_invalid" => "大事な情報なので送らずにおくね".into(),
        "memory_offline" => "記憶を読み込めなかったよ".into(),
        "invalid_timer" => "タイマーを確認してね".into(),
        "provider_limit" => "利用枠を確認してね".into(),
        _ => format!("うまくいかなかったよ ({})", error),
    }
}

pub fn run() -> ! {
    loop {
        let Some((src, work)) = app(|a| a.take()) else {
            delay(40);
            continue;
        };
        let (mut count, mut cached) = (Count::default(), false);
        let result = process(src, work, &mut count, &mut cached);
        let (reply, error) = match result {
            Ok(None) => continue,
            Ok(Some(s)) => (s, None),
            Err(e) => (error_text(e), Some(e)),
        };
        let t = ms();
        if src == Source::Speech {
            http::note(match error {
                None => Outcome::Replied,
                Some("empty_reply") => Outcome::Empty,
                Some("no_name") => Outcome::NoName,
                Some(_) if app(|a| a.stage == "transcribe") => Outcome::SttError,
                _ => Outcome::ReplyError,
            });
        }
        app(|a| {
            if src == Source::Speech {
                a.last_charged = t;
                a.cooldown = match error {
                    Some("provider_limit" | "budget_exceeded" | "provider_access") => 60000,
                    Some("no_name") | None => 1200,
                    Some(_) => 8000,
                }
            }
            if src == Source::Calibration && error == Some("empty_reply") {
                a.trial.stage = "empty"
            }
            a.finish(t, &reply, count, cached, error);
            if src == Source::Speech && error.is_none() {
                a.view.nods = 1;
            }
        })
    }
}
