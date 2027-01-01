//! HTTPS transport and durable cost accounting. There is one worker and one
//! outstanding reservation. Never follow redirects or retry a paid operation.
use super::{
    cfg, ms, net,
    rt::{Once, Shared},
    storage,
    sys::*,
};
use crate::{
    cloud::{Endpoint, Kind, Request},
    spend::{Ledger, Plan},
    usage::{Count, Outcome, Usage},
    Result,
};
use alloc::{ffi::CString, format, vec::Vec};
use core::{ffi::CStr, mem::zeroed};
use serde_json::Value;

pub const CHAT: Endpoint = Endpoint {
    host: cfg::CLOUD_LLM_HOST,
    path: cfg::CLOUD_LLM_PATH,
    model: cfg::CLOUD_LLM_MODEL,
    port: cfg::CLOUD_LLM_PORT,
    key: cfg::CLOUD_LLM_KEY,
    tls: true,
};
pub const STT: Endpoint = Endpoint {
    host: cfg::CLOUD_STT_HOST,
    path: cfg::CLOUD_STT_PATH,
    model: cfg::CLOUD_STT_MODEL,
    port: cfg::CLOUD_STT_PORT,
    key: cfg::CLOUD_STT_KEY,
    tls: cfg::CLOUD_STT_TLS,
};
pub const LOCAL_CHAT: Endpoint = Endpoint {
    host: cfg::LOCAL_HOST,
    path: cfg::LOCAL_LLM_PATH,
    model: cfg::LOCAL_LLM_MODEL,
    port: cfg::LOCAL_LLM_PORT,
    key: cfg::LOCAL_LLM_KEY,
    tls: false,
};
pub const LOCAL_STT: Endpoint = Endpoint {
    host: cfg::LOCAL_HOST,
    path: cfg::LOCAL_STT_PATH,
    model: cfg::LOCAL_STT_MODEL,
    port: cfg::LOCAL_STT_PORT,
    key: cfg::LOCAL_STT_KEY,
    tls: false,
};

pub struct Accounts {
    pub ledger: Ledger,
    pub usage: Usage,
    session: CString,
}
fn session() -> CString {
    unsafe {
        CString::new(format!(
            "ses_{:08x}{:08x}{:08x}",
            esp_random(),
            esp_random(),
            esp_random()
        ))
        .unwrap()
    }
}
pub static ACCOUNTS: Once<Shared<Accounts>> = Once::empty();
pub fn init() {
    let s = storage();
    let plan = Plan {
        credits: cfg::ABACUS_MONTHLY_CREDITS,
        day: cfg::ABACUS_RENEWAL_DAY,
        minute: cfg::ABACUS_RENEWAL_MINUTE,
        dollars: cfg::MONTHLY_BUDGET_USD,
        chat: CHAT.model,
        stt: STT.model,
        abacus: CHAT.abacus() || STT.abacus(),
    };
    ACCOUNTS.set(Shared::new(Accounts {
        ledger: Ledger::load(s, plan),
        usage: Usage::load(s),
        session: session(),
    }));
}
pub fn reset_session() {
    ACCOUNTS.get().with(|a| a.session = session())
}
pub fn note(outcome: Outcome) {
    ACCOUNTS.get().with(|a| a.usage.note(net::now(), outcome))
}
pub fn clock() {
    ACCOUNTS
        .get()
        .with(|a| a.usage.tick(storage(), net::now(), ms()))
}

struct Client(esp_http_client_handle_t);
impl Drop for Client {
    fn drop(&mut self) {
        unsafe {
            esp_http_client_cleanup(self.0);
        }
    }
}
impl Client {
    fn header(&self, name: &CStr, v: &str) -> Result<()> {
        let value = CString::new(v).map_err(|_| "invalid_header")?;
        // esp_http_client_set_header copies both strings into the handle.
        if unsafe { esp_http_client_set_header(self.0, name.as_ptr(), value.as_ptr()) } != 0 {
            return Err("http_header");
        }
        Ok(())
    }
}
#[derive(Default)]
pub struct Quota {
    pub remaining: Option<u32>,
    pub reset: Option<u32>,
}
unsafe extern "C" fn header_event(event: *mut esp_http_client_event_t) -> i32 {
    // SAFETY: the sync fetch and cleanup finish before the local Quota drops.
    unsafe {
        let Some(e) = event.as_ref() else { return 0 };
        if e.event_id != HTTP_EVENT_ON_HEADER || e.header_key.is_null() || e.header_value.is_null()
        {
            return 0;
        }
        let Some(q) = e.user_data.cast::<Quota>().as_mut() else {
            return 0;
        };
        let key = CStr::from_ptr(e.header_key).to_bytes();
        let n = CStr::from_ptr(e.header_value)
            .to_str()
            .ok()
            .and_then(|v| v.trim().parse().ok());
        if key.eq_ignore_ascii_case(b"x-ratelimit-credits-remaining") {
            q.remaining = n
        }
        if key.eq_ignore_ascii_case(b"x-ratelimit-credits-reset") {
            q.reset = n
        }
        0
    }
}
pub fn exchange(
    url: &str,
    tls: bool,
    body: &[u8],
    mime: &str,
    headers: &[(&CStr, &str)],
    cap: usize,
) -> Result<(i32, Vec<u8>, Quota)> {
    if !net::online() {
        return Err("wifi_offline");
    }
    if !url.starts_with(if tls { "https://" } else { "http://" }) {
        return Err("invalid_url");
    }
    let url = CString::new(url).map_err(|_| "invalid_url")?;
    let agent = CString::new(format!("AKFW/{}", cfg::FIRMWARE_VERSION)).unwrap();
    let mut opt: esp_http_client_config_t = unsafe { zeroed() };
    let mut quota = Quota::default();
    opt.event_handler = Some(header_event);
    opt.user_data = core::ptr::addr_of_mut!(quota).cast();
    opt.url = url.as_ptr();
    opt.user_agent = agent.as_ptr();
    opt.method = HTTP_METHOD_POST;
    opt.timeout_ms = if tls { 20000 } else { 9000 };
    opt.disable_auto_redirect = true;
    opt.max_authorization_retries = -1;
    opt.buffer_size = 2048;
    opt.buffer_size_tx = 2048;
    if tls {
        opt.crt_bundle_attach = Some(esp_crt_bundle_attach);
        opt.transport_type = HTTP_TRANSPORT_OVER_SSL
    }
    // SAFETY: synchronous API. The C strings and request data outlive the
    // client. All reads have explicit capacity including chunked responses.
    unsafe {
        let raw = esp_http_client_init(&opt);
        if raw.is_null() {
            return Err("http_alloc");
        }
        let client = Client(raw);
        client.header(c"Content-Type", mime)?;
        client.header(c"Accept", "application/json")?;
        client.header(c"Accept-Encoding", "identity")?;
        for (k, v) in headers {
            client.header(k, v)?
        }
        let start = ms();
        if esp_http_client_open(raw, body.len() as i32) != 0 {
            return Err("http_connect");
        }
        let mut pos = 0;
        while pos < body.len() {
            if ms().wrapping_sub(start) > 45000 {
                return Err("http_timeout");
            }
            let buf = &body[pos..(pos + 4096).min(body.len())];
            let n = esp_http_client_write(raw, buf.as_ptr().cast(), buf.len() as i32);
            if n <= 0 || n as usize > buf.len() {
                return Err("http_write");
            }
            pos += n as usize;
        }
        let length = esp_http_client_fetch_headers(raw);
        let status = esp_http_client_get_status_code(raw);
        if !(100..600).contains(&status) {
            return Err("http_headers");
        }
        if length > cap as i64 {
            return Err("response_size");
        }
        let mut data = Vec::<u8>::new();
        data.try_reserve_exact(if length > 0 {
            length as usize
        } else {
            cap.min(8192)
        })
        .map_err(|_| "response_allocation")?;
        loop {
            // fetch_headers may have read body bytes into the SDK buffer. Drain
            // those even when the HTTP parser already saw the final byte.
            if length > 0 && data.len() == length as usize {
                break;
            }
            let len = data.len();
            if ms().wrapping_sub(start) > 60000 {
                return Err("http_timeout");
            }
            let take = (cap + 1 - len).min(2048);
            if take == 0 {
                return Err("response_size");
            }
            data.try_reserve(take).map_err(|_| "response_allocation")?;
            data.resize(len + take, 0);
            let n = esp_http_client_read(raw, data[len..].as_mut_ptr().cast(), take as i32);
            if n < 0 || n as usize > take {
                return Err("http_read");
            }
            data.truncate(len + n as usize);
            if n == 0 {
                if !esp_http_client_is_complete_data_received(raw) {
                    return Err("http_incomplete");
                }
                break;
            }
        }
        if data.len() > cap || length > 0 && length as usize != data.len() {
            return Err("response_size");
        }
        drop(client);
        Ok((status, data, quota))
    }
}
fn perform(req: &Request) -> Result<Value> {
    let ep = req.ep;
    let mut headers = Vec::new();
    let auth = format!(
        "{} {}",
        if ep.host == "api.deepgram.com" {
            "Token"
        } else {
            "Bearer"
        },
        ep.key
    );
    if !ep.key.is_empty() {
        headers.push((c"Authorization", auth.as_str()))
    }
    let session = if ep.go() {
        Some(ACCOUNTS.get().with(|a| a.session.clone()))
    } else {
        None
    };
    if let Some(ref s) = session {
        headers.push((c"x-opencode-session", s.to_str().unwrap()))
    }
    let url = format!(
        "{}://{}:{}{}",
        if ep.tls { "https" } else { "http" },
        ep.host,
        ep.port,
        ep.path
    );
    let (status, b, _) = exchange(
        &url,
        ep.tls,
        &req.body,
        req.mime,
        &headers,
        req.max_response(),
    )?;
    match status {
        200..=299 => serde_json::from_slice(&b).map_err(|_| "provider_json"),
        401 | 403 => Err("provider_access"),
        402 | 429 => Err("provider_limit"),
        400 | 404 | 422 => Err("provider_request"),
        _ => Err("provider_http"),
    }
}
pub fn call(req: &Request) -> Result<(Value, Count)> {
    req.ep.validate()?;
    if !net::online() {
        return Err("wifi_offline");
    }
    if !req.ep.tls {
        return Ok((perform(req)?, Count::default()));
    }
    if req.kind == Kind::Speech && unsafe { heap_caps_get_free_size(super::EXTERNAL) } < 4000000 {
        return Err("speech_ram");
    }
    let s = storage();
    let now = net::now();
    let receipt = ACCOUNTS
        .get()
        .with(|a| a.ledger.reserve(s, now, req.charge()))?;
    let response = perform(req);
    let (usage, usd, credits) = match &response {
        Ok(v) => req.accounting(v),
        Err(_) => (Count::default(), None, None),
    };
    ACCOUNTS.get().with(|a| {
        a.ledger.settle(s, receipt, usd, credits)?;
        if response.is_ok() {
            a.usage.add(s, now, usage)
        }
        Ok::<(), &'static str>(())
    })?;
    Ok((response?, usage))
}
