//! A failed or absent SD/INA226 must not affect the K151's other devices.
use super::{
    bus, cfg, ms,
    rt::{Once, Shared},
    sys::*,
};
use crate::{media::Slot, Result};
use core::{mem::zeroed, ptr};
use serde_json::{json, Value};

#[derive(Clone, Copy, Default)]
pub struct Hardware {
    pub mv: i32,
    pub ma: i32,
    pub sd_present: Option<bool>,
    pub total: u64,
    pub free: u64,
    pub at: u32,
}
pub static INFO: Once<Shared<Hardware>> = Once::empty();
impl Hardware {
    pub fn percent(self) -> i32 {
        if !(2500..=4500).contains(&self.mv) {
            return -1;
        }
        let table = [
            (3300, 0),
            (3500, 5),
            (3600, 10),
            (3700, 20),
            (3750, 35),
            (3800, 50),
            (3900, 65),
            (4000, 80),
            (4100, 90),
            (4200, 100),
        ];
        if self.mv <= 3300 {
            return 0;
        }
        for p in table.windows(2) {
            let (x, a) = p[0];
            let (y, b) = p[1];
            if self.mv <= y {
                return a + (self.mv - x) * (b - a) / (y - x);
            }
        }
        100
    }
    pub fn json(self) -> Value {
        let charge = if self.percent() < 0 {
            "unknown"
        } else if self.ma < -20 {
            "charging"
        } else if self.ma > 20 {
            "discharging"
        } else {
            "idle"
        };
        json!({"battery_percent":self.percent(),"battery_estimated":true,"battery_mv":self.mv,"battery_current_ma":self.ma,
            "charge_state":charge,"sd_present":self.sd_present,"sd_mounted":self.total>0,"sd_total":self.total,"sd_used":self.total.saturating_sub(self.free),
            "sd_free":self.free,"age_ms":ms().wrapping_sub(self.at),"version":cfg::FIRMWARE_VERSION})
    }
}
fn battery() -> Result<(i32, i32)> {
    if u16::from_be_bytes(bus::read(0x41, 0xff)?) != 0x2260 {
        return Err("ina226_id");
    }
    // 1.25 mV per bus count. 2.5 µV per shunt count over the K151 10 mΩ shunt.
    let v = i32::from(u16::from_be_bytes(bus::read(0x41, 2)?));
    let shunt = i32::from(i16::from_be_bytes(bus::read(0x41, 1)?));
    Ok(((v * 5 + 2) / 4, (shunt + shunt.signum() * 2) / 4))
}
pub struct Card(*mut sdmmc_card_t, Slot);
impl Card {
    pub fn new() -> Self {
        Self(ptr::null_mut(), Slot::default())
    }
    pub fn poll(&mut self, spi: bool) {
        super::card::poll(|| self.refresh(spi));
    }
    fn refresh(&mut self, spi: bool) -> bool {
        let mut total = 0;
        let mut free = 0;
        // On the K151, U11 TF_SW opens on insertion. R28 pulls U10 P0.4
        // high. Try once on insertion, never format or repeatedly mount.
        let detected = bus::byte(0x58, 0).ok().map(|b| b & 16 != 0);
        let inserted = spi && self.1.should_mount(detected, !self.0.is_null());
        unsafe {
            if inserted && self.0.is_null() {
                let mut config: esp_vfs_fat_mount_config_t = zeroed();
                config.max_files = 3;
                config.disk_status_check_enable = true;
                let mut device = SDK_SD_DEVICE;
                device.host_id = SPI2_HOST;
                device.gpio_cs = 4;
                let mut host = SDK_SD_HOST;
                host.slot = SPI2_HOST as i32;
                host.max_freq_khz = 10000;
                let mut card = ptr::null_mut();
                if esp_vfs_fat_sdspi_mount(c"/sd".as_ptr(), &host, &device, &config, &mut card) == 0
                {
                    self.0 = card
                }
            }
            if !self.0.is_null()
                && (!spi
                    || detected != Some(true)
                    || esp_vfs_fat_info(c"/sd".as_ptr(), &mut total, &mut free) != 0
                    || total == 0
                    || free > total)
            {
                esp_vfs_fat_sdcard_unmount(c"/sd".as_ptr(), self.0);
                self.0 = ptr::null_mut();
                total = 0;
                free = 0;
            }
        }
        let (mv, ma) = battery().unwrap_or_default();
        INFO.get().with(|out| {
            *out = Hardware {
                mv,
                ma,
                sd_present: detected,
                total,
                free,
                at: ms(),
            }
        });
        total > 0
    }
}
