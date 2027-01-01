//! Optional, explicit on-device face actions. Never triggered by a remote text
//! message, a wake word, or a sensor. Only opaque IDs travel with the JPEG.
use super::{app, cfg, epoch, http, ms, storage, sys::esp_random, video};
use crate::{number, settings::label, state::Work, usage, Result, Store};
use alloc::{
    format,
    string::{String, ToString},
    vec::Vec,
};
use serde_json::{json, Value};

const HOST: &str = "ai-all-in-one.p.rapidapi.com";
const KEY: &str = "cface_v1";

pub fn enabled() -> bool {
    cfg::FACE_ID != 0 && !cfg::RAPIDAPI_KEY.is_empty() && cfg::PLUGINS & crate::CAMERA != 0
}
pub fn enrollment(q: &str) -> Option<&str> {
    for word in ["顔を覚えて", "かおをおぼえて", "顔をおぼえて"] {
        let q = q.trim_end_matches(['。', '！']);
        if let Some(s) = q
            .strip_prefix(word)
            .or_else(|| q.strip_suffix(word)?.strip_suffix('の'))
        {
            let s = s.trim_matches(['、', ',', ' ']);
            return (s.len() <= 30 && label(s)).then_some(s);
        }
    }
    None
}
fn identifier(s: &str) -> bool {
    !s.is_empty() && s.len() <= 128 && s.bytes().all(|x| x.is_ascii_alphanumeric() || x == b'-')
}
fn load() -> Result<Value> {
    let Some(s) = storage().text(KEY)? else {
        return Ok(json!({
            "repository":format!("akfw-{:08x}{:08x}",unsafe{esp_random()},unsafe{esp_random()}),
            "ready":false,"credits":-1,"reset_at":0,"month":0,"searches":0,"people":[]
        }));
    };
    let v: Value = serde_json::from_str(&s).map_err(|_| "face_record")?;
    let users = v["people"].as_array().ok_or("face_record")?;
    if !v["repository"].as_str().is_some_and(identifier)
        || users.len() > 8
        || users.iter().any(|p| {
            !p["id"].as_str().is_some_and(identifier)
                || !p["face"].as_str().is_some_and(identifier)
                || !p["name"].is_string()
        })
    {
        return Err("face_record");
    }
    Ok(v)
}
pub fn names() -> Result<Vec<String>> {
    let v = load()?;
    Ok(v["people"]
        .as_array()
        .ok_or("face_record")?
        .iter()
        .filter_map(|p| p["name"].as_str().map(String::from))
        .collect())
}
fn save(v: &Value) -> Result<()> {
    storage().put_text(KEY, &v.to_string())
}
fn send(v: &mut Value, api: &str, body: &[u8], mime: &str, search: bool) -> Result<Value> {
    let t = epoch();
    if t == 0 {
        return Err("clock");
    }
    let month = usage::month(i64::from(t));
    let reset = number(&v["reset_at"]).unwrap_or_default();
    if month > number(&v["month"]).unwrap_or_default() {
        v["month"] = month.into();
        v["searches"] = 0.into();
        v["calls"] = 0.into();
        if reset == 0 {
            v["credits"] = (-1).into()
        }
    }
    if reset > 0 && t >= reset {
        v["credits"] = (-1).into();
        v["reset_at"] = 0.into()
    }
    let searches = number(&v["searches"]).ok_or("face_record")?;
    let calls = number(&v["calls"]).unwrap_or(searches).max(searches);
    if calls >= 25 || search && calls >= 22 {
        return Err("face_quota");
    }
    if let Some(c) = number(&v["credits"]) {
        if c < if search { 8 } else { 2 } {
            return Err("face_quota");
        }
        v["credits"] = (c - 2).into()
    }
    if search {
        v["searches"] = (searches + 1).into()
    }
    v["calls"] = (calls + 1).into();
    save(v)?;
    let headers = [
        (c"x-rapidapi-key", cfg::RAPIDAPI_KEY),
        (c"x-rapidapi-host", HOST),
    ];
    let (status, bytes, quota) = http::exchange(
        &format!("https://{HOST}/v1/{api}"),
        true,
        body,
        mime,
        &headers,
        16384,
    )?;
    if let Some(n) = quota.remaining {
        v["credits"] = n.into()
    }
    if let Some(n) = quota.reset {
        v["reset_at"] = t.saturating_add(n).into()
    }
    save(v)?;
    if status != 200 {
        return Err("face_server");
    }
    let mut j: Value = serde_json::from_slice(&bytes).map_err(|_| "face_response")?;
    if j.get("statusCode").is_some() && j["statusCode"] != 200 {
        return Err("face_server");
    }
    if j["body"].is_object() {
        j = j["body"].take()
    }
    if j["error"].as_str().is_some_and(|s| !s.is_empty()) {
        return Err("face_server");
    }
    Ok(j)
}
fn image(v: &mut Value, id: Option<&str>) -> Result<Value> {
    let boundary = format!("akfw{:08x}{:08x}", unsafe { esp_random() }, unsafe {
        esp_random()
    });
    let mut form = String::new();
    let mut field = |k: &str, x: &str| {
        form.push_str(&format!(
            "--{boundary}\r\nContent-Disposition: form-data; name=\"{k}\"\r\n\r\n{x}\r\n"
        ))
    };
    field(
        "repository_id",
        v["repository"].as_str().ok_or("face_record")?,
    );
    let api = if let Some(value) = id {
        field("external_id", value);
        field("max_faces", "1");
        "save-face-in-repository"
    } else {
        "search-face-in-repository"
    };
    form.push_str(&format!("--{boundary}\r\nContent-Disposition: form-data; name=\"image\"; filename=\"camera.jpg\"\r\nContent-Type: image/jpeg\r\n\r\n"));
    let mut body = form.into_bytes();
    body.extend_from_slice(&video::capture(true)?);
    body.extend_from_slice(format!("\r\n--{boundary}--\r\n").as_bytes());
    send(
        v,
        api,
        &body,
        &format!("multipart/form-data; boundary={boundary}"),
        id.is_none(),
    )
}
pub fn operation(w: Work) -> Result<String> {
    if !enabled() {
        return Err("face_disabled");
    }
    let mut v = load()?;
    let users = v["people"].as_array().ok_or("face_record")?;
    let repo = String::from(v["repository"].as_str().ok_or("face_record")?);
    const FORM: &str = "application/x-www-form-urlencoded";
    match w {
        Work::FaceCheck => {
            if users.is_empty() || v["ready"] != true {
                return Err("face_empty");
            }
            let res = image(&mut v, None)?;
            let best = res["FaceMatches"]
                .as_array()
                .ok_or("face_response")?
                .iter()
                .filter_map(|m| Some((m["Similarity"].as_f64()?, m["ExternalImageId"].as_str()?)))
                .filter(|(score, _)| *score >= 90.)
                .max_by(|a, b| a.0.total_cmp(&b.0));
            let name = best
                .and_then(|(_, id)| {
                    v["people"].as_array()?.iter().find(|p| p["id"] == id)?["name"].as_str()
                })
                .unwrap_or("");
            app(|a| {
                a.speaker = name.into();
                a.seen = ms()
            });
            Ok(if name.is_empty() {
                "まだわからないよ".into()
            } else {
                format!("{name}さんだね")
            })
        }
        Work::FaceEnroll(name) => {
            if !label(&name)
                || name.len() > 30
                || users.len() >= 8
                || users.iter().any(|p| p["name"] == name)
            {
                return Err("face_name");
            }
            if v["ready"] != true {
                send(
                    &mut v,
                    "create-facial-repository",
                    format!("repository_id={repo}").as_bytes(),
                    FORM,
                    false,
                )?;
                v["ready"] = true.into();
                save(&v)?
            }
            let id = format!(
                "p{:08x}{:04x}",
                unsafe { esp_random() },
                unsafe { esp_random() } & 65535
            );
            let result = image(&mut v, Some(&id))?;
            let face = result["FacesId"][0]
                .as_str()
                .filter(|s| identifier(s))
                .ok_or("face_response")?;
            v["people"]
                .as_array_mut()
                .ok_or("face_record")?
                .push(json!({"id":id,"name":name,"face":face}));
            save(&v)?;
            app(|a| a.enrollment.clear());
            Ok(format!("{name}さんを覚えたよ"))
        }
        Work::FaceRemove(index) => {
            let face = users
                .get(index)
                .and_then(|p| p["face"].as_str())
                .ok_or("face_record")?;
            let body = format!("repository_id={repo}&face_ids={face}");
            send(
                &mut v,
                "delete-face-from-repository",
                body.as_bytes(),
                FORM,
                false,
            )?;
            v["people"]
                .as_array_mut()
                .ok_or("face_record")?
                .remove(index);
            save(&v)?;
            app(|a| a.speaker.clear());
            Ok("登録を削除したよ".into())
        }
        _ => Err("face_action"),
    }
}
