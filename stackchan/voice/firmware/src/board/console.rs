//! The IDF secondary console is the native USB Serial/JTAG port. It is
//! separate from both the UART console and the K151's servo UART.
use super::{app, cfg, http::ACCOUNTS, ms, net, storage, sys::*};
use crate::{
    console::{Command, Parser},
    usage,
};
use alloc::string::ToString;
use serde_json::json;

fn reply(op: Command) {
    let mut out = app(|a| op.run(a, storage(), ms())).unwrap_or_else(|e| json!({"error":e}));
    if op == Command::Status && out.get("error").is_none() {
        out["version"] = cfg::FIRMWARE_VERSION.into();
        out["build_id"] = cfg::BUILD_ID.into();
        out["wifi_connected"] = net::online().into();
        let now = net::now();
        let v = json!({"from":usage::period(now,0)});
        out["stats"] = ACCOUNTS
            .get()
            .with(|a| a.usage.json(now, &v, true))
            .unwrap_or_default();
    }
    let text = out.to_string();
    // SAFETY: length-delimited UTF-8 and a constant format string.
    unsafe {
        printf(
            c"\nSCV_MIC %.*s\n".as_ptr(),
            text.len() as i32,
            text.as_ptr(),
        );
    }
}
pub struct Usb {
    fd: i32,
    parser: Parser,
}
impl Usb {
    pub fn open() -> Self {
        // The SDK registers the secondary VFS at boot; do not replace the
        // driver, install another interrupt or change DTR/RTS.
        // ESP-IDF 5.5.4's polling VFS reads at most one byte and immediately
        // returns EWOULDBLOCK on an empty FIFO. O_NONBLOCK skips that byte
        // and consults a ring buffer present only with the interrupt driver.
        // No component installs or changes the driver after startup.
        let fd = unsafe {
            let flags = if usb_serial_jtag_is_driver_installed() {
                SDK_ASYNC_CONSOLE_FLAGS
            } else {
                SDK_CONSOLE_FLAGS
            };
            open(c"/dev/secondary".as_ptr(), flags as i32, 0)
        };
        Self {
            fd,
            parser: Parser::default(),
        }
    }
    pub fn tick(&mut self) {
        if self.fd < 0 {
            return;
        }
        // Limit work per frame, including replies to back-to-back commands.
        let mut byte = [0u8; 1];
        for _ in 0..32 {
            // SAFETY: fd remains owned by this boot-lifetime instance.
            if unsafe { read(self.fd, byte.as_mut_ptr().cast(), 1) } != 1 {
                break;
            }
            if let Some(op) = self.parser.feed(byte[0]) {
                reply(op);
                break;
            }
        }
    }
}
