//! Device transport. HTTP and BLE use the same authenticated 512-byte envelope.
#![forbid(unsafe_code)]
use crate::{number, Result};
use alloc::{string::String, vec::Vec};
use serde_json::{json, Value};
pub const MAX: usize = 512;
pub const ID: &str = "stackchan-voice-remote-1";
pub fn authorized(given: &[u8], expected: &str) -> bool {
    expected.len() == 64
        && given.len() == 64
        && given
            .iter()
            .zip(expected.bytes())
            .fold(0u8, |a, (x, y)| a | (x ^ y))
            == 0
}
pub fn shallow(b: &[u8], limit: usize) -> bool {
    let (mut quote, mut escape, mut n) = (false, false, 0usize);
    for &c in b {
        if escape {
            escape = false;
            continue;
        }
        match c {
            b'\\' if quote => escape = true,
            b'"' => quote = !quote,
            b'[' | b'{' if !quote => {
                n += 1;
                if n > limit {
                    return false;
                }
            }
            b']' | b'}' if !quote => {
                if n == 0 {
                    return false;
                }
                n -= 1
            }
            _ => (),
        }
    }
    n == 0 && !quote
}
pub fn parse(bytes: &[u8]) -> Result<Value> {
    if bytes.len() > MAX || !shallow(bytes, 4) {
        return Err("invalid_json");
    }
    serde_json::from_slice::<Value>(bytes).map_err(|_| "invalid_json")
}
fn bytes(value: &Value) -> Vec<u8> {
    serde_json::to_vec(value).unwrap_or_default()
}
pub fn reply(id: u32, result: Result<Value>) -> Vec<u8> {
    let mut v = match result {
        Ok(mut v) if v.is_object() => {
            v["ok"] = true.into();
            v["firmware"] = ID.into();
            v
        }
        Ok(_) => json!({"ok":false,"error":"invalid_response"}),
        Err(e) => json!({"ok":false,"error":e}),
    };
    v["id"] = id.into();
    let mut out = bytes(&v);
    if out.len() <= MAX {
        return out;
    }
    for key in [
        "listening",
        "wifi_ip",
        "chat_model",
        "stt_model",
        "loop_stage",
    ] {
        if v.as_object_mut().unwrap().remove(key).is_some() {
            out = bytes(&v);
            if out.len() <= MAX {
                return out;
            }
        }
    }
    for key in ["answer", "text", "question"] {
        let Some(Value::String(s)) = v.as_object_mut().unwrap().get_mut(key).map(Value::take)
        else {
            continue;
        };
        v[key] = "".into();
        let base = bytes(&v).len();
        if base + 3 > MAX {
            continue;
        }
        let mut piece = String::new();
        let mut count = base + 3;
        for ch in s.chars() {
            count += match ch {
                '"' | '\\' | '\n' | '\r' | '\t' | '\x08' | '\x0c' => 2,
                '\0'..='\x1f' => 6,
                _ => ch.len_utf8(),
            };
            if count > MAX {
                break;
            }
            piece.push(ch)
        }
        piece.push('…');
        v[key] = piece.into();
        out = bytes(&v);
        if out.len() <= MAX {
            return out;
        }
    }
    bytes(&json!({"id":id,"ok":false,"error":"reply_too_large"}))
}
pub fn handle(
    data: &[u8],
    token: &str,
    dispatch: impl FnOnce(&str, &Value, u32) -> Result<Value>,
) -> (bool, Vec<u8>) {
    let Ok(mut v) = parse(data) else {
        return (false, reply(0, Err("invalid_json")));
    };
    let id = number(&v["id"]).unwrap_or(0);
    let ok = v["token"]
        .as_str()
        .is_some_and(|k| authorized(k.as_bytes(), token));
    if !ok {
        return (false, reply(id, Err("unauthorized")));
    }
    v.as_object_mut().unwrap().remove("token");
    let result = v["op"]
        .as_str()
        .ok_or("unknown_operation")
        .and_then(|op| dispatch(op, &v, id));
    (true, reply(id, result))
}
pub fn text<'a>(v: &'a Value, key: &str, limit: usize) -> Result<&'a str> {
    v[key]
        .as_str()
        .filter(|s| s.len() <= limit && !s.trim().is_empty() && !s.contains('\0'))
        .ok_or("invalid_message")
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn reject_before_dispatch() {
        for (key, data) in [
            ("".into(), b"{}".to_vec()),
            ("a".repeat(64), bytes(&json!({"token":"b".repeat(64)}))),
            ("a".repeat(64), vec![b'{'; 513]),
        ] {
            let (ok, v) = handle(&data, &key, |_, _, _| unreachable!());
            assert!(!ok && !parse(&v).unwrap()["ok"].as_bool().unwrap())
        }
        assert!(!shallow(b"[[[[[]]]]]", 4));
    }
    #[test]
    fn exact_reply_auth_utf8() {
        let key = "a".repeat(64);
        let (ok, b) = handle(
            &bytes(&json!({"token":key,"id":u32::MAX,"op":"test"})),
            &key,
            |op, v, id| {
                assert_eq!(op, "test");
                assert_eq!(id, u32::MAX);
                assert!(v.get("token").is_none());
                Ok(json!({"answer":"\"😃\\あ\n".repeat(110)}))
            },
        );
        assert!(ok && b.len() <= 512);
        let v = parse(&b).unwrap();
        assert!(v["answer"].as_str().unwrap().ends_with('…'));
        assert_eq!(v["firmware"], ID)
    }
}
