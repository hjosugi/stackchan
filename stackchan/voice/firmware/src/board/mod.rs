//! ESP-IDF 5.5.4 ABI boundary. No Arduino runtime.
#[allow(warnings, clippy::all, unsafe_op_in_unsafe_fn)]
mod sys {
    include!(env!("AKFW_SDK_RS"));
}
use core::{
    alloc::{GlobalAlloc, Layout},
    ffi::c_void,
    ptr,
};
use sys::*;
mod bus;
mod lcd;
mod motor;
mod nvs;
mod rt;

struct Allocator;
const BYTE: u32 = 1 << 2;
const EXTERNAL: u32 = 1 << 10;

// SAFETY: IDF's heap_caps allocator synchronizes across CPUs and accepts an
// explicit power-of-two alignment. Retain internal RAM for DMA and task stacks.
unsafe impl GlobalAlloc for Allocator {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        unsafe {
            let a = layout.align().max(4);
            let p = heap_caps_aligned_alloc(a, layout.size(), EXTERNAL | BYTE);
            if !p.is_null() {
                return p.cast();
            }
            heap_caps_aligned_alloc(a, layout.size(), BYTE).cast()
        }
    }
    unsafe fn dealloc(&self, p: *mut u8, _: Layout) {
        unsafe { heap_caps_free(p.cast()) }
    }
}
#[global_allocator]
static ALLOC: Allocator = Allocator;

#[panic_handler]
fn panic(info: &core::panic::PanicInfo) -> ! {
    // Do not print payloads, credentials or user input on the USB console.
    unsafe {
        if let Some(loc) = info.location() {
            esp_rom_printf(
                c"AKFW panic %.*s:%d\n".as_ptr(),
                loc.file().len() as i32,
                loc.file().as_ptr(),
                loc.line(),
            );
        }
        abort()
    }
}

// The CoreS3 qio_qspi SDK leaves external RAM initialization to the application.
// Register at the same boot stage as the previous CoreS3 firmware.
unsafe extern "C" fn init_ram() -> i32 {
    unsafe {
        if esp_psram_init() == 0 && esp_psram_extram_test() {
            PSRAM_OK.store(true, core::sync::atomic::Ordering::Release);
        }
    }
    0
}
static PSRAM_OK: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);
#[used]
#[no_mangle]
#[link_section = ".esp_system_init_fn.99"]
static AKFW_PSRAM: esp_system_init_fn_t = esp_system_init_fn_t {
    fn_: Some(init_ram),
    cores: 1,
    stage: 0,
};

fn ms() -> u32 {
    unsafe { (esp_timer_get_time() / 1000) as u32 }
}
fn delay(ms: u32) {
    unsafe { vTaskDelay(ms) }
}

#[no_mangle]
pub extern "C" fn app_main() {
    unsafe {
        if !PSRAM_OK.load(core::sync::atomic::Ordering::Acquire)
            || esp_psram_extram_add_to_heap_allocator() != 0
        {
            esp_rom_printf(c"AKFW external RAM failed\n".as_ptr());
            return;
        }
        heap_caps_malloc_extmem_enable(16);
        esp_log_level_set(c"*".as_ptr(), ESP_LOG_WARN);
        if xTaskCreatePinnedToCore(
            Some(start),
            c"akfw".as_ptr(),
            16384,
            ptr::null_mut(),
            4,
            ptr::null_mut(),
            1,
        ) != 1
        {
            abort()
        }
    }
}

unsafe extern "C" fn start(_: *mut c_void) {
    if let Err(e) = boot() {
        report(e)
    }
    loop {
        delay(1000)
    }
}
mod mic;
#[allow(dead_code)]
mod cfg {
    include!(env!("AKFW_CONFIG_RS"));
}
mod flash;
mod http;
mod net;
mod persist;
mod sensors;
fn storage() -> &'static persist::Storage {
    &persist::Storage
}
mod card;
mod console;
mod hardware;
mod remote;
mod video;
use crate::{dialog::Dialog, memory::Archive, state::State, Result};
static APP: rt::Once<rt::Shared<State>> = rt::Once::empty();
static HISTORY: rt::Once<rt::Shared<Dialog>> = rt::Once::empty();
static MEMORY: rt::Once<rt::Shared<Archive>> = rt::Once::empty();
fn app<T>(f: impl FnOnce(&mut State) -> T) -> T {
    APP.get().with(|a| {
        let result = f(a);
        // Publish pause, menu and conversation changes before releasing the
        // state lock. The motor task must not wait for the next UI redraw.
        motor::AUTO_ALLOWED.store(a.autonomy() == 2, core::sync::atomic::Ordering::Release);
        result
    })
}
fn epoch() -> u32 {
    u32::try_from(net::now())
        .ok()
        .filter(|&t| t >= 1704067200)
        .unwrap_or(0)
}

mod ble;
mod faces;
mod hearing;
mod worker;

mod ui;
const INTERNAL: u32 = 1 << 11;
fn report(stage: &'static str) {
    // Fixed firmware state, RAM, task watermarks and bus codes only.
    bus::FAULTS.drain(|addr, code| unsafe {
        printf(
            c"AKFW i2c addr=0x%02x err=%d\n".as_ptr(),
            u32::from(addr),
            code,
        );
    });
    unsafe {
        printf(
            c"AKFW %.*s t=%u ram=%u free_max=%u psram=%u stack=%u\n".as_ptr(),
            stage.len() as i32,
            stage.as_ptr(),
            ms(),
            heap_caps_get_free_size(INTERNAL | BYTE),
            heap_caps_get_largest_free_block(INTERNAL | BYTE),
            heap_caps_get_free_size(EXTERNAL),
            uxTaskGetStackHighWaterMark(ptr::null_mut()),
        );
    }
}
unsafe extern "C" fn tls_alloc(n: usize, s: usize) -> *mut c_void {
    unsafe { heap_caps_calloc(n, s, EXTERNAL | BYTE) }
}
fn boot() -> Result<()> {
    use rt::{spawn, Shared};
    report("start");
    // All TLS memory comes from PSRAM. IDF's default allocator stays available
    // for internal-only buffers, DMA and high priority tasks.
    unsafe {
        mbedtls_platform_set_calloc_free(Some(tls_alloc), Some(heap_caps_free));
    }
    persist::init()?;
    let prefs = crate::settings::Settings::load(storage())?;
    let state = State::new(prefs, cfg::PLUGINS, cfg::PREFER_LOCAL != 0, ms(), unsafe {
        esp_random()
    });
    APP.set(Shared::new(state));
    sensors::BANK.set(Shared::new(crate::sense::Sensors::default()));
    hardware::INFO.set(Shared::new(hardware::Hardware::default()));
    card::init();
    http::init();
    HISTORY.set(Shared::new(Dialog::load(storage()).unwrap_or_else(|e| {
        report(e);
        Dialog::default()
    })));
    report("nvs");
    bus::init()?;
    let lcd = lcd::Lcd::new().map_err(report).ok();
    report("lcd");
    let mount = motor::init(cfg::PLUGINS & crate::MOTION != 0);
    app(|a| a.mount = mount);
    report(motor::state().reason);
    let archive = if cfg::PLUGINS & crate::MEMORY != 0 {
        flash::Flash::mount()
            .and_then(|fs| Archive::load(&fs, storage()))
            .unwrap_or_else(|e| {
                report(e);
                Archive::offline()
            })
    } else {
        Archive::offline()
    };
    MEMORY.set(Shared::new(archive));
    report("memory");
    video::init(cfg::PLUGINS & crate::CAMERA != 0 && cfg::REMOTE_TOKEN.len() == 64);
    report(if video::ready() {
        "camera"
    } else {
        "no_camera"
    });
    let sta = net::Station::start().map_err(report).ok();
    report("network");
    if !rt::background(c"sensors", 5120, 5, 1, sensors::run) {
        report("sensor_task_failed")
    }
    if !rt::background(c"manage", 7168, 2, 1, ui::maintenance) {
        report("maintenance_failed")
    }
    if !rt::background(c"chat", 23552, 3, 1, worker::run) {
        return Err("worker_failed");
    }
    if cfg::PLUGINS & crate::MIC != 0 && !spawn(c"voice", 15360, 6, 1, hearing::run) {
        return Err("voice_failed");
    }
    if cfg::PLUGINS & crate::MIC == 0 && !rt::background(c"sound", 8192, 5, 1, hearing::run) {
        report("speaker_failed")
    }
    report("tasks");
    if cfg::REMOTE_TOKEN.len() == 64 {
        if sta.is_some() {
            if let Err(e) = remote::start(false) {
                report(e)
            }
            if let Err(e) = remote::start(true) {
                report(e)
            }
        }
        report("http");
        if cfg::PLUGINS & crate::BLE != 0 {
            if let Err(e) = ble::start() {
                report(e)
            }
        }
    }
    report("ready");
    app(|a| {
        if a.stage == "boot" {
            a.stage = "idle";
            a.say(ms(), "起きたよ", crate::render::Face::Happy, 2500)
        }
    });
    ui::run(lcd, sta)
}
