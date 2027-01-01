//! Probe only the three known addresses. A failed read immediately clears
//! gesture state. Reprobe sparingly so one missing device cannot starve I2C.
use super::{
    bus::{self, Wire},
    delay, ms,
    rt::{Once, Shared},
};
use crate::{
    sense::{lux, Probe, Sensors, HEAD, IMU, LIGHT},
    Result,
};
use embedded_hal::i2c::I2c;
use m5drivers_rs::{Ft6336, FT6336_DEFAULT_ADDR};

pub static BANK: Once<Shared<Sensors>> = Once::empty();
const BMI: &[u8; 8192] = include_bytes!(env!("AKFW_BMI_BIN"));

fn init_head() -> Result<()> {
    bus::byte(HEAD, 0x10)?;
    bus::configure(
        HEAD,
        &[
            (10, 0),
            (11, 0),
            (12, 0),
            (13, 0),
            (14, 0),
            (15, 0),
            (9, 15),
            (9, 7),
            (8, 0x22),
            (2, 0x33),
            (3, 0x33),
            (4, 0x33),
            (5, 0x33),
            (6, 0x33),
        ],
    )?;
    if bus::byte(HEAD, 2)? != 0x33 {
        return Err("head_config");
    }
    Ok(())
}
fn init_imu() -> Result<()> {
    if bus::byte(IMU, 0)? != 0x24 {
        return Err("imu_id");
    }
    bus::write(IMU, 0x7e, 0xb6)?;
    delay(6);
    bus::write(IMU, 0x7c, 0)?;
    delay(2);
    bus::write(IMU, 0x59, 0)?;
    // INIT_ADDR is a word index. Slice the 8 KiB image into bounded transfers.
    let mut tmp = [0u8; 129];
    tmp[0] = 0x5e;
    for (i, data) in BMI.chunks_exact(128).enumerate() {
        Wire.write(IMU, &[0x5b, 0, (i * 4) as u8])
            .map_err(|_| "imu_address")?;
        tmp[1..].copy_from_slice(data);
        Wire.write(IMU, &tmp).map_err(|_| "imu_config")?;
        delay(1);
    }
    bus::write(IMU, 0x59, 1)?;
    delay(24);
    if bus::byte(IMU, 0x21)? & 15 != 1 {
        return Err("imu_status");
    }
    bus::configure(IMU, &[(0x40, 0xa8), (0x41, 1), (0x7d, 4)])?;
    delay(24);
    Ok(())
}
fn accel() -> Result<f32> {
    let data = bus::read::<6>(IMU, 0xc)?;
    let sq = data
        .chunks_exact(2)
        .map(|p| f32::from(i16::from_le_bytes([p[0], p[1]])) / 8192.)
        .map(|x| x * x)
        .sum::<f32>();
    Ok(libm::sqrtf(sq))
}
fn init_light() -> Result<()> {
    if bus::byte(LIGHT, 0x86)? != 0x92 {
        return Err("light_id");
    }
    bus::configure(
        LIGHT,
        &[
            (0x82, 0x7b),
            (0x83, 4),
            (0x84, 0),
            (0x85, 1),
            (0x80, 0x0d),
            (0x81, 3),
        ],
    )
}
fn light() -> Result<(u16, f32)> {
    let proximity = u16::from_le_bytes(bus::read(LIGHT, 0x8d)?) & 0x7ff;
    let [a, b, c, d] = bus::read(LIGHT, 0x88)?;
    Ok((
        proximity,
        lux(u16::from_le_bytes([c, d]), u16::from_le_bytes([a, b])),
    ))
}
pub fn run() -> ! {
    let (mut h, mut l, mut a) = (Probe::default(), Probe::default(), Probe::default());
    loop {
        if let Some(v) = h.poll(
            ms(),
            20,
            init_head,
            || bus::byte(HEAD, 2) == Ok(0x33),
            || bus::byte(HEAD, 0x10),
        ) {
            BANK.get().with(|s| s.head(v, ms()));
        }
        if let Some(v) = l.poll(
            ms(),
            100,
            init_light,
            || bus::byte(LIGHT, 0x80) == Ok(0x0d) && bus::byte(LIGHT, 0x81) == Ok(3),
            light,
        ) {
            BANK.get().with(|s| s.light(v, ms()));
        }
        if let Some(v) = a.poll(
            ms(),
            20,
            init_imu,
            || bus::byte(IMU, 0x21).is_ok_and(|v| v & 15 == 1),
            accel,
        ) {
            BANK.get().with(|s| s.accel(v, ms()));
        }
        delay(10)
    }
}
pub fn touch() -> Result<Option<(u16, u16)>> {
    let point = Ft6336::new(Wire, FT6336_DEFAULT_ADDR)
        .touch_point()
        .map_err(|_| "touch")?;
    Ok(point.map(|p| (p.x, p.y)))
}
