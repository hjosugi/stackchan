//! STA credentials come from the local build. Keep them out of ESP-IDF NVS.
//! Losing an access point never blocks the face, buttons or motor watchdog.
use super::{cfg, ms, sys::*};
use crate::Result;
use alloc::{format, string::String};
use core::{
    mem::zeroed,
    ptr,
    sync::atomic::{AtomicU32, Ordering},
};

static ADDRESS: AtomicU32 = AtomicU32::new(0);
pub fn online() -> bool {
    ADDRESS.load(Ordering::Acquire) != 0
}
pub fn address() -> String {
    let [a, b, c, d] = ADDRESS.load(Ordering::Acquire).to_ne_bytes();
    format!("{a}.{b}.{c}.{d}")
}
pub fn now() -> i64 {
    unsafe { time(ptr::null_mut()) as i64 }
}

pub struct Station {
    netif: *mut esp_netif_t,
    retry: u32,
    last: u32,
    mdns: bool,
    mdns_try: Option<u32>,
}
impl Station {
    pub fn start() -> Result<Self> {
        unsafe {
            if esp_netif_init() != 0 || esp_event_loop_create_default() != 0 {
                return Err("netif");
            }
            let n = esp_netif_create_default_wifi_sta();
            if n.is_null() {
                return Err("wifi_sta");
            }
            esp_netif_set_hostname(n, c"stackchan-voice".as_ptr());
            let mut init = SDK_WIFI;
            // One local controller, short text/audio and QVGA JPEG snapshots.
            init.static_rx_buf_num = 4;
            init.dynamic_rx_buf_num = 12;
            init.rx_ba_win = 4;
            init.static_tx_buf_num = 8;
            init.dynamic_tx_buf_num = 12;
            init.cache_tx_buf_num = 8;
            init.wpa_crypto_funcs = g_wifi_default_wpa_crypto_funcs;
            if esp_wifi_init(&init) != 0
                || esp_wifi_set_storage(WIFI_STORAGE_RAM) != 0
                || esp_wifi_set_mode(WIFI_MODE_STA) != 0
            {
                return Err("wifi_init");
            }
            let mut conf: wifi_config_t = zeroed();
            let sta = &mut conf.sta;
            sta.ssid[..cfg::WIFI_SSID.len()].copy_from_slice(cfg::WIFI_SSID.as_bytes());
            sta.password[..cfg::WIFI_PASSWORD.len()].copy_from_slice(cfg::WIFI_PASSWORD.as_bytes());
            if !cfg::WIFI_PASSWORD.is_empty() {
                sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
            }
            sta.pmf_cfg.capable = true;
            if esp_wifi_set_config(WIFI_IF_STA, &mut conf) != 0 || esp_wifi_start() != 0 {
                return Err("wifi_start");
            }
            esp_wifi_set_ps(if cfg::PLUGINS & crate::BLE != 0 {
                WIFI_PS_MIN_MODEM
            } else {
                WIFI_PS_NONE
            });
            esp_wifi_connect();
            esp_netif_sntp_init(&raw const SDK_SNTP);
            Ok(Self {
                netif: n,
                retry: ms(),
                last: 0,
                mdns: false,
                mdns_try: None,
            })
        }
    }
    pub fn poll(&mut self) {
        let t = ms();
        if t.wrapping_sub(self.last) < 500 {
            return;
        }
        self.last = t;
        unsafe {
            let mut ap: wifi_ap_record_t = zeroed();
            let mut info: esp_netif_ip_info_t = zeroed();
            let up = esp_wifi_sta_get_ap_info(&mut ap) == 0;
            let addr = if up && esp_netif_get_ip_info(self.netif, &mut info) == 0 {
                info.ip.addr
            } else {
                0
            };
            ADDRESS.store(addr, Ordering::Release);
            if !up && t.wrapping_sub(self.retry) >= 10000 {
                self.retry = t;
                esp_wifi_connect();
            }
            if addr != 0 && !self.mdns && self.mdns_try.is_none_or(|at| t.wrapping_sub(at) >= 30000)
            {
                self.mdns_try = Some(t);
                if mdns_init() != 0 {
                    return;
                }
                self.mdns = true;
                mdns_hostname_set(c"stackchan-voice".as_ptr());
                mdns_service_add(
                    ptr::null(),
                    c"_scv-remote".as_ptr(),
                    c"_tcp".as_ptr(),
                    80,
                    ptr::null_mut(),
                    0,
                );
            }
        }
    }
}
