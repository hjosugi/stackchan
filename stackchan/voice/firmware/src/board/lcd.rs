//! The SD card uses GPIO35 as MISO. Drive it as LCD D/C only while SPI2
//! belongs to the display, then return the pad to input before releasing it.
use super::{
    bus::{Delay, Wire},
    sys::*,
};
use crate::Result;
use core::{cell::RefCell, mem::zeroed, ptr};
use embedded_hal::{delay::DelayNs, digital, spi};
use m5drivers_rs::{Aw9523, Aw9523Pin, Ili9342, Pin, AW9523_DEFAULT_ADDR};

const DC: i32 = 35;
const BLOCK: usize = 320 * 2 * 4;

struct DataPin;
impl digital::ErrorType for DataPin {
    type Error = digital::ErrorKind;
}
impl digital::OutputPin for DataPin {
    fn set_low(&mut self) -> core::result::Result<(), Self::Error> {
        level(false)
    }
    fn set_high(&mut self) -> core::result::Result<(), Self::Error> {
        level(true)
    }
}
fn level(data: bool) -> core::result::Result<(), digital::ErrorKind> {
    if unsafe { gpio_set_level(DC, u32::from(data)) } == 0 {
        Ok(())
    } else {
        Err(digital::ErrorKind::Other)
    }
}

pub struct Lcd(spi_device_handle_t, *mut u8);
impl Drop for Lcd {
    fn drop(&mut self) {
        unsafe {
            heap_caps_free(self.1.cast());
        }
    }
}
impl spi::ErrorType for &Lcd {
    type Error = spi::ErrorKind;
}
impl spi::SpiDevice for &Lcd {
    fn transaction(
        &mut self,
        ops: &mut [spi::Operation<'_, u8>],
    ) -> core::result::Result<(), Self::Error> {
        for op in ops {
            match op {
                spi::Operation::Write(bytes) => {
                    self.send(bytes).map_err(|_| spi::ErrorKind::Other)?
                }
                spi::Operation::DelayNs(ns) => Delay.delay_ns(*ns),
                _ => return Err(spi::ErrorKind::Other),
            }
        }
        Ok(())
    }
}
fn ok(code: i32) -> Result<()> {
    if code == 0 {
        Ok(())
    } else {
        Err("spi")
    }
}
impl Lcd {
    pub fn new() -> Result<Self> {
        // IDF structures are plain C configurations. Unset pins must be -1.
        let mut bus: spi_bus_config_t = unsafe { zeroed() };
        bus.__bindgen_anon_1.mosi_io_num = 37;
        bus.__bindgen_anon_2.miso_io_num = DC;
        bus.sclk_io_num = 36;
        bus.__bindgen_anon_3.quadwp_io_num = -1;
        bus.__bindgen_anon_4.quadhd_io_num = -1;
        bus.data4_io_num = -1;
        bus.data5_io_num = -1;
        bus.data6_io_num = -1;
        bus.data7_io_num = -1;
        bus.max_transfer_sz = BLOCK as i32;
        let mut panel: spi_device_interface_config_t = unsafe { zeroed() };
        panel.clock_speed_hz = 40_000_000;
        panel.clock_source = SPI_CLK_SRC_DEFAULT;
        panel.spics_io_num = 3;
        panel.queue_size = 1;
        let mut handle = ptr::null_mut();
        unsafe {
            ok(gpio_set_direction(4, GPIO_MODE_OUTPUT))?;
            ok(gpio_set_level(4, 1))?;
            ok(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO))?;
            ok(spi_bus_add_device(SPI2_HOST, &panel, &mut handle))?;
        }
        // Reserve one internal DMA block while boot memory is contiguous.
        // A display task is the sole owner. Transfers complete synchronously.
        let dma =
            unsafe { heap_caps_aligned_alloc(64, BLOCK, super::INTERNAL | (1 << 3) | super::BYTE) }
                .cast::<u8>();
        if dma.is_null() {
            return Err("lcd_dma");
        }
        let lcd = Self(handle, dma);
        let expander = RefCell::new(Aw9523::new(Wire, AW9523_DEFAULT_ADDR));
        // CoreS3 schematic sheet 5, U10. P1.5 is unconnected.
        let reset = Aw9523Pin::new(&expander, Pin::p1(1));
        lcd.locked(|| {
            Ili9342::new(&lcd, DataPin, reset)
                .init(&mut Delay)
                .map_err(|_| "ili9342")
        })?;
        Ok(lcd)
    }
    fn locked(&self, work: impl FnOnce() -> Result<()>) -> Result<()> {
        // The synchronous API releases the bus even on error.
        unsafe {
            ok(spi_device_acquire_bus(self.0, u32::MAX))?;
            let result = ok(gpio_set_direction(DC, GPIO_MODE_OUTPUT)).and_then(|_| work());
            let reset = ok(gpio_set_direction(DC, GPIO_MODE_INPUT));
            spi_device_release_bus(self.0);
            result.and(reset)
        }
    }
    fn send(&self, bytes: &[u8]) -> Result<()> {
        let mut t: spi_transaction_t = unsafe { zeroed() };
        t.length = bytes.len() * 8;
        if bytes.len() > BLOCK {
            return Err("lcd_block");
        }
        unsafe { ptr::copy_nonoverlapping(bytes.as_ptr(), self.1, bytes.len()) }
        t.__bindgen_anon_1.tx_buffer = self.1.cast();
        ok(unsafe { spi_device_polling_transmit(self.0, &mut t) })
    }
    fn command(&self, cmd: u8, data: &[u8]) -> Result<()> {
        level(false).map_err(|_| "dc")?;
        self.send(&[cmd])?;
        level(true).map_err(|_| "dc")?;
        if !data.is_empty() {
            self.send(data)?
        }
        Ok(())
    }
    pub fn flush(&self, bytes: &[u8]) -> Result<()> {
        if bytes.len() != 320 * 240 * 2 {
            return Err("frame_length");
        }
        self.locked(|| {
            self.command(0x2a, &[0, 0, 1, 63])?;
            self.command(0x2b, &[0, 0, 0, 239])?;
            self.command(0x2c, &[])?;
            for part in bytes.chunks(BLOCK) {
                self.send(part)?
            }
            Ok(())
        })
    }
}
