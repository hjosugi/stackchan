//! Bounded requests. No automatic routing, retries, or cross-provider fallback.
#![forbid(unsafe_code)]
use crate::{audio, number, spend::Charge, usage::Count, Result};
use alloc::{
    format,
    string::{String, ToString},
    vec::Vec,
};
use base64::{engine::general_purpose::STANDARD, Engine};
use serde_json::{json, Value};

pub const ABACUS: &str = "routellm.abacus.ai";
pub const CHAT: &str = "/v1/chat/completions";
pub const CHAT_TOKENS: u32 = 192;
pub const STT_TOKENS: u32 = 192;

#[derive(Clone, Copy)]
pub struct Endpoint {
    pub host: &'static str,
    pub port: u16,
    pub path: &'static str,
    pub tls: bool,
    pub key: &'static str,
    pub model: &'static str,
}
impl Endpoint {
    pub fn abacus(&self) -> bool {
        self.host == ABACUS && self.path == CHAT && self.tls && self.port == 443
    }
    pub fn go(&self) -> bool {
        self.host == "opencode.ai" && self.path.starts_with("/inference/go/") && self.tls
    }
    pub fn validate(self) -> Result<()> {
        if self.host.is_empty()
            || self.port == 0
            || !self
                .host
                .bytes()
                .all(|c| c.is_ascii_alphanumeric() || b".-".contains(&c))
            || !self.path.starts_with('/')
            || self.path.contains(['\0', '\r', '\n'])
            || self.key.contains(['\0', '\r', '\n'])
            || self.model.is_empty()
        {
            return Err("not_configured");
        }
        if self.tls && self.key.is_empty() {
            return Err("key_missing");
        }
        if self.host == ABACUS && (!self.abacus() || self.model.starts_with("route-llm")) {
            return Err("invalid_abacus");
        }
        Ok(())
    }
}
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    Text,
    Stt(u32),
    Speech,
}
pub struct Request {
    pub ep: Endpoint,
    pub body: Vec<u8>,
    pub mime: &'static str,
    pub kind: Kind,
}
const JSON: &str = "application/json";
const MARK: &str = "__AKFW_WAV__";
const FORM: &str = "----AKFWvoicePartK151";
impl Request {
    /// A one-off question contains no device name, memories, instructions or history.
    pub fn once(ep: Endpoint, q: &str) -> Result<Self> {
        if crate::memory::sensitive(q) {
            return Err("sensitive");
        }
        Self::text(ep, alloc::vec![json!({"role":"user","content":q})])
    }
    pub fn text(ep: Endpoint, messages: Vec<Value>) -> Result<Self> {
        ep.validate()?;
        let mut data = json!({"model":ep.model,"messages":messages,"stream":false});
        if ep.host == "api.openai.com" {
            data["store"] = false.into();
            data["max_completion_tokens"] = CHAT_TOKENS.into();
            if ep.model == "gpt-6.1-terra" {
                data["reasoning_effort"] = "none".into()
            }
        } else {
            data["max_tokens"] = CHAT_TOKENS.into();
        }
        let body = serde_json::to_vec(&data).map_err(|_| "chat_json")?;
        if body.len() > 4096 {
            return Err("context_too_long");
        }
        Ok(Self {
            ep,
            body,
            mime: JSON,
            kind: Kind::Text,
        })
    }
    pub fn stt(ep: Endpoint, pcm: &[u8]) -> Result<Self> {
        ep.validate()?;
        let samples = pcm.len() / 2;
        if !pcm.len().is_multiple_of(2) || samples < 1600 {
            return Err("empty_audio");
        }
        let kind = Kind::Stt((samples / 16) as u32);
        let b64 = ep.go() || ep.abacus();
        let n = audio::encoded_len(samples, b64).ok_or("audio_length")?;
        let (mime, envelope) = if b64 {
            let input = json!({"type":"input_audio","input_audio":{"format":"wav","data":MARK}});
            let prompt = json!({"type":"text","text":"聞こえた日本語の文字起こしだけ。無音・不明瞭なら空文字。返答や補完は不要。"});
            (
                JSON,
                json!({"model":ep.model,"stream":false,"max_tokens":STT_TOKENS,
                "messages":[{"role":"user","content":[input,prompt]}]})
                .to_string(),
            )
        } else if ep.host == "api.deepgram.com" {
            ("audio/wav", MARK.into())
        } else {
            ("multipart/form-data; boundary=----AKFWvoicePartK151",
            format!("--{FORM}\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n{}\r\n--{FORM}\r\nContent-Disposition: form-data; name=\"language\"\r\n\r\nja\r\n--{FORM}\r\nContent-Disposition: form-data; name=\"file\"; filename=\"voice.wav\"\r\nContent-Type: audio/wav\r\n\r\n{MARK}\r\n--{FORM}--\r\n",ep.model))
        };
        let (a, b) = envelope.split_once(MARK).ok_or("audio_template")?;
        if b.contains(MARK) {
            return Err("audio_template");
        }
        let mut body = Vec::new();
        body.try_reserve_exact(a.len() + b.len() + n)
            .map_err(|_| "audio_allocation")?;
        body.extend_from_slice(a.as_bytes());
        body.resize(a.len() + n, 0);
        audio::write(pcm, &mut body[a.len()..], b64).ok_or("audio_encode")?;
        body.extend_from_slice(b.as_bytes());
        Ok(Self {
            ep,
            body,
            mime,
            kind,
        })
    }
    /// Only explicit MCP speak requests can opt in to synthesis.
    pub fn speech(mut ep: Endpoint, text: &str) -> Result<Self> {
        ep.validate()?;
        if !ep.abacus() || text.trim().is_empty() || text.len() > 240 {
            return Err("tts_unavailable");
        }
        ep.model = "gpt-audio-mini";
        let v = json!({"model":ep.model,"modalities":["text","audio"],"audio":{"voice":"nova","format":"wav"},"max_tokens":384,
          "messages":[{"role":"system","content":"ユーザーの文だけを日本語でそのまま読み上げてください。"},
                      {"role":"user","content":text}]});
        Ok(Self {
            ep,
            body: v.to_string().into_bytes(),
            mime: JSON,
            kind: Kind::Speech,
        })
    }
    pub fn max_response(&self) -> usize {
        if self.kind == Kind::Speech {
            960 * 1024
        } else {
            32 * 1024
        }
    }
    fn cost(&self, c: Count) -> f64 {
        if self.kind == Kind::Speech {
            return 0.04;
        }
        if let Kind::Stt(ms) = self.kind {
            if !self.ep.abacus() {
                return f64::from(ms) * 0.006 / 60000.;
            }
        }
        let (input, cache, output) = match self.ep.host {
            ABACUS if self.kind == Kind::Text => (0.30, 0.006, 1.20),
            ABACUS => (0.30, 0.03, 2.50),
            "api.openai.com" if self.ep.model == "gpt-4o-mini" => (0.15, 0.075, 0.60),
            "api.openai.com" => (1., 0.05, 5.),
            _ => (0.27, 0.27, 1.10),
        };
        (f64::from(c.input - c.cached.min(c.input)) * input
            + f64::from(c.cached.min(c.input)) * cache
            + f64::from(c.output) * output)
            / 1e6
    }
    pub fn charge(&self) -> Charge {
        let input = if let Kind::Stt(ms) = self.kind {
            1024 + ms / 10
        } else {
            self.body.len() as u32 + 512
        };
        let hold = if self.ep.go() {
            0.01
        } else {
            self.cost(Count {
                input,
                output: 512,
                ..Default::default()
            })
        };
        Charge {
            abacus: self.ep.abacus(),
            dollars: hold,
        }
    }
    pub fn accounting(&self, v: &Value) -> (Count, Option<f64>, Option<f64>) {
        let u = &v["usage"];
        let input = number(&u["prompt_tokens"]).or_else(|| number(&u["input_tokens"]));
        let output = number(&u["completion_tokens"]).or_else(|| number(&u["output_tokens"]));
        let cached = number(&u["prompt_tokens_details"]["cached_tokens"])
            .or_else(|| number(&u["prompt_cache_hit_tokens"]))
            .unwrap_or(0);
        let count = Count {
            input: input.unwrap_or(0),
            cached: cached.min(input.unwrap_or(0)),
            output: output.unwrap_or(0),
            ms: if let Kind::Stt(n) = self.kind { n } else { 0 },
        };
        let price = |k: &str| u[k].as_f64().filter(|v| v.is_finite() && *v >= 0.);
        let credits = price("credits_used");
        let dollars = if self.ep.go() {
            price("cost")
        } else if self.kind == Kind::Speech {
            price("cost").or_else(|| credits.map(|v| v / 1000.))
        } else if input.is_some() && output.is_some() || count.ms > 0 && !self.ep.abacus() {
            Some(self.cost(count))
        } else {
            None
        };
        (count, dollars, credits)
    }
    pub fn result(&self, v: &Value) -> Result<String> {
        let mut value = &v["choices"][0]["message"]["content"];
        if matches!(self.kind, Kind::Stt(_)) {
            if self.ep.host == "api.deepgram.com" {
                value = &v["results"]["channels"][0]["alternatives"][0]["transcript"]
            } else if !self.ep.go() && !self.ep.abacus() {
                value = &v["text"]
            }
        }
        let value = value.as_str().ok_or("malformed_reply")?.trim();
        if value.is_empty()
            || matches!(self.kind, Kind::Stt(_))
                && matches!(value, "\"\"" | "無音" | "（無音）" | "[無音]")
        {
            return Err("empty_reply");
        }
        Ok(value.into())
    }
}

pub fn decode_speech(v: &Value) -> Result<(u32, Vec<i16>)> {
    let b64 = v["choices"][0]["message"]["audio"]["data"]
        .as_str()
        .ok_or("no_audio")?;
    if b64.len() > 945 * 1024 {
        return Err("audio_too_large");
    }
    let b = STANDARD.decode(b64).map_err(|_| "bad_audio")?;
    if b.len() < 44 || &b[..4] != b"RIFF" || &b[8..12] != b"WAVE" {
        return Err("bad_wav");
    }
    let mut pos = 12;
    let mut rate = None;
    while pos + 8 <= b.len() {
        let k = &b[pos..pos + 4];
        let len = u32::from_le_bytes(b[pos + 4..pos + 8].try_into().unwrap()) as usize;
        pos += 8;
        if len > b.len() - pos {
            return Err("bad_wav");
        }
        let chunk = &b[pos..pos + len];
        if k == b"fmt " {
            if len < 16 || chunk[..4] != [1, 0, 1, 0] || chunk[14..16] != [16, 0] {
                return Err("audio_format");
            }
            rate = Some(u32::from_le_bytes(chunk[4..8].try_into().unwrap()));
        }
        if k == b"data" && len > 0 && len.is_multiple_of(2) {
            let rate = rate.ok_or("bad_wav")?;
            if !(8000..=48000).contains(&rate) || len > rate as usize * 30 {
                return Err("audio_duration");
            }
            let mut samples = Vec::new();
            samples
                .try_reserve_exact(len / 2)
                .map_err(|_| "audio_allocation")?;
            samples.extend(
                chunk
                    .as_chunks::<2>()
                    .0
                    .iter()
                    .map(|p| i16::from_le_bytes([p[0], p[1]])),
            );
            return Ok((rate, samples));
        }
        pos += len + (len % 2);
    }
    Err("bad_wav")
}

#[cfg(test)]
mod tests {
    use super::*;
    const EP: Endpoint = Endpoint {
        host: ABACUS,
        port: 443,
        path: CHAT,
        tls: true,
        key: "unit-test",
        model: "deepseek-ai/DeepSeek-V4.1-Flash-1214",
    };
    #[test]
    fn one_off_has_only_the_given_question() {
        let r = Request::once(EP, "テスト").unwrap();
        let v: Value = serde_json::from_slice(&r.body).unwrap();
        assert_eq!(v["messages"], json!([{"role":"user","content":"テスト"}]));
        assert!(Request::once(EP, "パスワードは教えないで").is_err());
    }
    #[test]
    fn pinned_and_metered() {
        let r = Request::text(
            EP,
            alloc::vec![json!({"role":"user","content":"こんにちは"})],
        )
        .unwrap();
        let v: Value = serde_json::from_slice(&r.body).unwrap();
        assert_eq!(v["model"], EP.model);
        assert_eq!(v["max_tokens"], 192);
        assert!(v.get("modalities").is_none());
        assert!(r.charge().abacus);
        let (c, cost, credits) = r.accounting(
            &json!({"usage":{"prompt_tokens":60,"completion_tokens":12,"credits_used":0.04}}),
        );
        assert_eq!(c.input, 60);
        assert_eq!(credits, Some(0.04));
        assert!(cost.unwrap() < 0.001);
        assert!(r.accounting(&json!({})).2.is_none());
        for ep in [
            Endpoint {
                model: "route-llm",
                ..EP
            },
            Endpoint { tls: false, ..EP },
            Endpoint { port: 80, ..EP },
        ] {
            assert!(Request::text(ep, Vec::new()).is_err())
        }
    }
    #[test]
    fn audio_in_and_explicit_synthesis_only() {
        let ep = Endpoint {
            model: "gemini-3.5-flash-lite",
            ..EP
        };
        let stt = Request::stt(ep, &[0; 3200]).unwrap();
        let v: Value = serde_json::from_slice(&stt.body).unwrap();
        let wav = &v["messages"][0]["content"][0]["input_audio"]["data"];
        let v = json!({"choices":[{"message":{"audio":{"data":wav}}}]});
        let (rate, samples) = decode_speech(&v).unwrap();
        assert_eq!((rate, samples.len()), (16000, 1600));
        assert!(decode_speech(&json!({})).is_err());
        assert_eq!(
            Request::speech(ep, "テスト").unwrap().ep.model,
            "gpt-audio-mini"
        );
        assert!(Request::speech(
            Endpoint {
                host: "example.org",
                ..EP
            },
            "テスト"
        )
        .is_err());
    }
}
