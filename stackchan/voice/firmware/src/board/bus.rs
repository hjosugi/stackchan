//! CoreS3 internal bus (shared with the GC0308 camera), power and K151 mount.
use super::{delay, rt::Once, sys::*};
use crate::{
    sense::{BusFaults, HEAD, IMU, LIGHT},
    Result,
};
use core::{mem::zeroed, ptr};
use embedded_hal::{
    delay::DelayNs,
    i2c::{ErrorKind, I2c, Operation},
};
use m5drivers_rs::{
    Axp2101, Py32IoExpander, AW9523_DEFAULT_ADDR, AXP2101_DEFAULT_ADDR, PY32_DEFAULT_ADDR,
};

pub struct Delay;
impl DelayNs for Delay {
    fn delay_ns(&mut self, ns: u32) {
        if ns >= 1_000_000 {
            delay(ns.div_ceil(1_000_000))
        } else {
            unsafe { esp_rom_delay_us(ns.div_ceil(1000)) }
        }
    }
}
struct Devices([i2c_master_dev_handle_t; 128]);
// SAFETY: Handles live for the entire firmware run. IDF 5.5 serializes
// synchronous transactions on a shared bus. No handles are detached.
unsafe impl Sync for Devices {}
static DEVICES: Once<Devices> = Once::empty();
pub(super) static FAULTS: BusFaults = BusFaults::new();

#[derive(Clone, Copy)]
pub struct Wire;
impl embedded_hal::i2c::ErrorType for Wire {
    type Error = ErrorKind;
}
impl I2c for Wire {
    fn transaction(
        &mut self,
        address: u8,
        operations: &mut [Operation<'_>],
    ) -> core::result::Result<(), ErrorKind> {
        let dev = *DEVICES
            .get()
            .0
            .get(address as usize)
            .ok_or(ErrorKind::Bus)?;
        if dev.is_null() {
            return Err(ErrorKind::Bus);
        }
        // Synchronous, no callbacks or borrowed pointers retained by the SDK.
        let status = unsafe {
            match operations {
                [Operation::Write(data)] => i2c_master_transmit(dev, data.as_ptr(), data.len(), 35),
                [Operation::Read(out)] => i2c_master_receive(dev, out.as_mut_ptr(), out.len(), 35),
                [Operation::Write(data), Operation::Read(out)] => i2c_master_transmit_receive(
                    dev,
                    data.as_ptr(),
                    data.len(),
                    out.as_mut_ptr(),
                    out.len(),
                    35,
                ),
                _ => return Err(ErrorKind::Other),
            }
        };
        if status == 0 {
            Ok(())
        } else {
            FAULTS.record(address, status);
            Err(ErrorKind::Bus)
        }
    }
}
pub fn read<const N: usize>(addr: u8, reg: u8) -> Result<[u8; N]> {
    let mut out = [0; N];
    Wire.write_read(addr, &[reg], &mut out)
        .map_err(|_| "i2c_read")?;
    Ok(out)
}
pub fn byte(addr: u8, reg: u8) -> Result<u8> {
    Ok(read::<1>(addr, reg)?[0])
}
pub fn write(addr: u8, reg: u8, value: u8) -> Result<()> {
    Wire.write(addr, &[reg, value]).map_err(|_| "i2c_write")
}
pub fn configure(addr: u8, pairs: &[(u8, u8)]) -> Result<()> {
    for &(reg, value) in pairs {
        write(addr, reg, value)?
    }
    Ok(())
}
fn modify(addr: u8, reg: u8, set: u8, clear: u8) -> Result<()> {
    write(addr, reg, (byte(addr, reg)? | set) & !clear)
}
pub fn brightness(n: u8) -> Result<()> {
    Axp2101::new(Wire, AXP2101_DEFAULT_ADDR)
        .set_backlight_brightness(n)
        .map_err(|_| "backlight")
}

pub fn init() -> Result<()> {
    let mut bus = ptr::null_mut();
    let mut cfg: i2c_master_bus_config_t = unsafe { zeroed() };
    cfg.i2c_port = 0;
    cfg.sda_io_num = 12;
    cfg.scl_io_num = 11;
    cfg.glitch_ignore_cnt = 7;
    cfg.__bindgen_anon_1.clk_source = I2C_CLK_SRC_DEFAULT;
    cfg.flags.set_enable_internal_pullup(1);
    if unsafe { i2c_new_master_bus(&cfg, &mut bus) } != 0 {
        return Err("i2c_bus");
    }
    let mut devices = Devices([ptr::null_mut(); 128]);
    for addr in [
        0x34, 0x58, 0x38, 0x36, 0x40, 0x41, 0x6f, LIGHT, HEAD, IMU, 0x1e, 0x51,
    ] {
        let mut d: i2c_device_config_t = unsafe { zeroed() };
        d.device_address = u16::from(addr);
        d.scl_speed_hz = if addr == HEAD { 100000 } else { 400000 };
        if unsafe { i2c_master_bus_add_device(bus, &d, &mut devices.0[addr as usize]) } != 0 {
            return Err("i2c_device");
        }
    }
    DEVICES.set(devices);
    let mut axp = Axp2101::new(Wire, AXP2101_DEFAULT_ADDR);
    axp.verify_chip_id().map_err(|_| "axp2101_id")?;
    axp.power_on_cores3().map_err(|_| "axp2101")?;
    // CoreS3 U10 P1.7 is BOOST_EN. Follow M5Stack/StackChan 5832c48
    // for a battery cold boot. Never pulse an already powered rail.
    let a = AW9523_DEFAULT_ADDR;
    let battery = byte(0x34, 1).is_ok_and(|p| (p >> 5) & 3 == 2 && p & 7 != 4);
    let precharge = battery && byte(a, 3).is_ok_and(|p| p & 0x80 == 0);
    configure(
        a,
        &[
            (2, 7),
            (3, if precharge { 0x0f } else { 0x8f }),
            (4, 0x18),
            (5, 0x0c),
            (0x11, 0x10),
            (0x12, 0xff),
            (0x13, 0xff),
        ],
    )?;
    if precharge {
        for off in [
            30000, 25000, 20000, 16000, 13000, 10000, 8000, 6000, 5000, 4000, 3000, 2500, 2000,
            1500, 1200, 1000, 800, 600, 400, 300,
        ] {
            if write(a, 3, 0x8f).is_err() {
                break;
            }
            unsafe { esp_rom_delay_us(150) }
            if write(a, 3, 0x0f).is_err() {
                break;
            }
            unsafe { esp_rom_delay_us(off) }
        }
        write(a, 3, 0x8f)?;
    }
    brightness(160)?;
    delay(50);
    Ok(())
}
pub fn mount() -> Result<()> {
    let a = PY32_DEFAULT_ADDR;
    Py32IoExpander::new(Wire, a)
        .probe_version(&mut Delay, 6)
        .map_err(|_| "py32")?;
    // Pin 13 drives two banks of six RGB565 LEDs, pin 0 is VM_EN.
    for (reg, set, clear) in [
        (4, 32, 0),
        (12, 0, 32),
        (10, 32, 0),
        (20, 0, 32),
        (11, 0, 1),
    ] {
        modify(a, reg, set, clear)?
    }
    write(a, 0x24, 12)?;
    delay(200);
    leds(0, 0)?;
    delay(50);
    leds(0, 0)
}
pub fn power(enabled: bool) -> Result<()> {
    Py32IoExpander::new(Wire, PY32_DEFAULT_ADDR)
        .set_servo_power(enabled)
        .map_err(|_| "servo_power_unavailable")
}
pub fn leds(color: u16, count: u8) -> Result<()> {
    let mut data = [0u8; 25];
    data[0] = 0x30;
    for (i, pair) in data[1..].chunks_exact_mut(2).enumerate() {
        if i % 6 < usize::from(count) {
            pair.copy_from_slice(&color.to_le_bytes())
        }
    }
    Wire.write(PY32_DEFAULT_ADDR, &data)
        .map_err(|_| "led_write")?;
    write(PY32_DEFAULT_ADDR, 0x24, 12 | 64)
}
