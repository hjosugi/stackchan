use super::{
    bus, delay, ms,
    nvs::Nvs,
    rt::{spawn, Once, Shared},
    sys::*,
};
use crate::{
    motion::{Bus, Motion},
    Result,
};
use core::{
    mem::zeroed,
    ptr,
    sync::atomic::{AtomicBool, Ordering},
};
use serde_json::Value;

static STATE: Once<Shared<Motion>> = Once::empty();
pub static AUTO_ALLOWED: AtomicBool = AtomicBool::new(false);

struct Uart;
impl Uart {
    fn open() -> bool {
        let mut cfg: uart_config_t = unsafe { zeroed() };
        cfg.baud_rate = 1_000_000;
        cfg.data_bits = UART_DATA_8_BITS;
        cfg.parity = UART_PARITY_DISABLE;
        cfg.stop_bits = UART_STOP_BITS_1;
        cfg.__bindgen_anon_1.source_clk = UART_SCLK_DEFAULT;
        unsafe {
            uart_driver_install(UART_NUM_1, 512, 0, 0, ptr::null_mut(), 0) == 0
                && uart_param_config(UART_NUM_1, &cfg) == 0
                && uart_set_pin(UART_NUM_1, 6, 7, -1, -1) == 0
        }
    }
}
impl Bus for Uart {
    fn exchange(&mut self, tx: &[u8], rx: &mut [u8]) -> bool {
        // Buffers are borrowed until the synchronous driver calls return.
        unsafe {
            if uart_flush_input(UART_NUM_1) != 0
                || uart_write_bytes(UART_NUM_1, tx.as_ptr().cast(), tx.len()) != tx.len() as i32
                || uart_wait_tx_done(UART_NUM_1, 10) != 0
            {
                return false;
            }
            let mut bytes = [0u8; 32];
            let start = ms();
            let mut filled = 0;
            while filled < bytes.len() {
                let left = 20u32.saturating_sub(ms().wrapping_sub(start));
                if left == 0 {
                    break;
                }
                let count = uart_read_bytes(
                    UART_NUM_1,
                    bytes[filled..].as_mut_ptr().cast(),
                    (rx.len().min(bytes.len() - filled)) as u32,
                    left,
                );
                if count <= 0 {
                    break;
                }
                filled += count as usize;
                // Half-duplex adapters can echo the outgoing request.
                for frame in bytes[..filled].windows(rx.len()) {
                    if frame[..4] == [255, 255, tx[2], (rx.len() - 4) as u8] && frame[4] == 0 {
                        rx.copy_from_slice(frame);
                        return true;
                    }
                }
            }
        }
        false
    }
    fn off(&mut self) {
        for _ in 0..3 {
            if bus::power(false).is_ok() {
                break;
            }
        }
    }
}
pub fn init(installed: bool) -> bool {
    let mut m = Motion::new();
    let mount = bus::mount().is_ok();
    if installed {
        m.reason = "servo_power_unavailable";
        if mount && bus::power(true).is_ok() {
            delay(500);
            m.reason = "servo_uart_failed";
            if Uart::open() {
                if let Ok(zero) = Nvs::calibration() {
                    m.init(&mut Uart, zero, || delay(100));
                } else {
                    m.reason = "servo_calibration_invalid"
                }
            }
            if !m.ready {
                Uart.off()
            }
        }
    } else if mount {
        Uart.off()
    }
    let ready = m.ready;
    STATE.set(Shared::new(m));
    if ready && !spawn(c"neck", 4608, 7, 1, run) {
        Uart.off();
        STATE.get().with(|m| {
            m.ready = false;
            m.reason = "motor_task_failed"
        })
    }
    mount
}
fn run() -> ! {
    let mut uart = Uart;
    loop {
        let now = ms();
        STATE
            .get()
            .with(|m| m.tick(&mut uart, ms(), AUTO_ALLOWED.load(Ordering::Acquire)));
        delay(20u32.saturating_sub(ms().wrapping_sub(now)).max(1))
    }
}
pub fn state() -> Motion {
    STATE.get().with(|m| *m)
}
pub fn glance(seed: u32) {
    STATE.get().with(|m| {
        if AUTO_ALLOWED.load(Ordering::Acquire) {
            let _ = m.glance(seed, ms());
        }
    })
}
pub fn command(op: &str, data: &Value) -> Result<Motion> {
    STATE.get().with(|m| {
        m.request(op, data, ms(), false)?;
        Ok(*m)
    })
}
