//! K151 paired GATT service. One central, one authenticated command at a time.
//! NimBLE's host stack is small. Dispatch JSON on a separate RTOS task and
//! complete the reply before acknowledging a write to the existing PC client.
use super::{
    delay, ms, remote,
    rt::{background, Once, Shared},
    sys::*,
};
use crate::{wire, Result};
use alloc::{boxed::Box, vec, vec::Vec};
use core::{
    ffi::c_void,
    mem::zeroed,
    ptr,
    sync::atomic::{AtomicBool, Ordering},
};

const fn uuid(n: u8) -> ble_uuid128_t {
    ble_uuid128_t {
        u: ble_uuid_t {
            type_: BLE_UUID_TYPE_128 as u8,
        },
        value: [
            0xa1, 0x43, 0xef, 0x19, 0x4a, 0x6a, 0x17, 0xbb, 0x80, 0x4a, 0x26, 0xcc, n, 0, 0x2a,
            0x9c,
        ],
    }
}
static SERVICE: ble_uuid128_t = uuid(1);
static WRITE: ble_uuid128_t = uuid(2);
static READ: ble_uuid128_t = uuid(3);
pub static ACTIVE: AtomicBool = AtomicBool::new(false);
const EMPTY: &[u8] = br#"{"ok":false,"error":"authenticate_first"}"#;

#[derive(Default)]
struct Link {
    owner: Option<u16>,
    serial: u32,
    request: Option<Vec<u8>>,
    response: Option<Vec<u8>>,
}
static LINK: Once<Shared<Link>> = Once::empty();
fn reset(owner: Option<u16>) {
    LINK.get().with(|l| {
        *l = Link {
            owner,
            serial: l.serial.wrapping_add(1),
            ..Default::default()
        }
    })
}
fn worker() -> ! {
    loop {
        let next = LINK.get().with(|l| l.request.take().map(|b| (l.serial, b)));
        if let Some((seq, request)) = next {
            let (_, out) = remote::command(&request);
            LINK.get().with(|l| {
                if l.serial == seq {
                    l.response = Some(out)
                }
            });
        } else {
            delay(8)
        }
    }
}
unsafe extern "C" fn access(
    conn: u16,
    _attr: u16,
    ctx: *mut ble_gatt_access_ctxt,
    _: *mut c_void,
) -> i32 {
    let ctx = unsafe { &*ctx };
    if ctx.op == 0 {
        // NimBLE handles read-blob offsets against the complete value.
        return LINK.get().with(|l| {
            let b = if l.owner == Some(conn) {
                l.response.as_deref().unwrap_or(EMPTY)
            } else {
                EMPTY
            };
            if unsafe { os_mbuf_append(ctx.om, b.as_ptr().cast(), b.len() as u16) } == 0 {
                0
            } else {
                17
            }
        });
    }
    if ctx.op != 1 {
        return 3;
    }
    let mut b = vec![0u8; wire::MAX + 1];
    let mut n = 0;
    if unsafe { ble_hs_mbuf_to_flat(ctx.om, b.as_mut_ptr().cast(), b.len() as u16, &mut n) } != 0
        || n as usize > wire::MAX
        || n == 0
    {
        return 13;
    }
    b.truncate(n as usize);
    let id = LINK.get().with(|l| {
        if l.owner != Some(conn) {
            return None;
        }
        l.serial = l.serial.wrapping_add(1);
        l.response = None;
        l.request = Some(b);
        Some(l.serial)
    });
    let Some(id) = id else { return 8 };
    let started = ms();
    loop {
        if LINK.get().with(|l| l.serial == id && l.response.is_some()) {
            return 0;
        }
        if ms().wrapping_sub(started) > 3500 {
            return 14;
        }
        delay(2);
    }
}
unsafe extern "C" fn gap(event: *mut ble_gap_event, _: *mut c_void) -> i32 {
    let e = unsafe { &*event };
    match e.type_ {
        0 => {
            let c = unsafe { e.__bindgen_anon_1.connect };
            if c.status == 0 {
                reset(Some(c.conn_handle))
            } else {
                advertise()
            }
        }
        1 => {
            reset(None);
            advertise()
        }
        9 => advertise(),
        _ => (),
    }
    0
}
fn advertise() {
    unsafe {
        let mut addr = 0;
        if ble_hs_id_infer_auto(0, &mut addr) != 0 {
            return;
        }
        let mut fields: ble_hs_adv_fields = zeroed();
        fields.flags = 6;
        fields.uuids128 = &SERVICE;
        fields.num_uuids128 = 1;
        fields.set_uuids128_is_complete(1);
        if ble_gap_adv_set_fields(&fields) != 0 {
            return;
        }
        let mut rsp: ble_hs_adv_fields = zeroed();
        let name = b"Stackchan Remote";
        rsp.name = name.as_ptr();
        rsp.name_len = name.len() as u8;
        rsp.set_name_is_complete(1);
        if ble_gap_adv_rsp_set_fields(&rsp) != 0 {
            return;
        }
        let mut p: ble_gap_adv_params = zeroed();
        p.conn_mode = 2;
        p.disc_mode = 2;
        ACTIVE.store(
            ble_gap_adv_start(addr, ptr::null(), i32::MAX, &p, Some(gap), ptr::null_mut()) == 0,
            Ordering::Release,
        );
    }
}
unsafe extern "C" fn on_sync() {
    reset(None);
    advertise()
}
unsafe extern "C" fn on_reset(_: i32) {
    reset(None);
    ACTIVE.store(false, Ordering::Release)
}
unsafe extern "C" fn host(_: *mut c_void) {
    unsafe {
        nimble_port_run();
        nimble_port_freertos_deinit()
    }
}
pub fn start() -> Result<()> {
    LINK.set(Shared::new(Link::default()));
    // GATT definitions are retained until the host is shut down. This device
    // starts the peripheral only once. All three arrays use zero terminators.
    unsafe {
        if nimble_port_init() != 0 {
            return Err("ble_init");
        }
        ble_hs_cfg.sync_cb = Some(on_sync);
        ble_hs_cfg.reset_cb = Some(on_reset);
        ble_svc_gap_init();
        ble_svc_gatt_init();
        ble_svc_gap_device_name_set(c"Stackchan Remote".as_ptr());
        ble_att_set_preferred_mtu(517);
        let ch = Box::leak(Box::new([zeroed::<ble_gatt_chr_def>(); 3]));
        for (i, uuid, flags) in [(0, &WRITE, 8), (1, &READ, 2)] {
            ch[i].uuid = &uuid.u;
            ch[i].flags = flags;
            ch[i].access_cb = Some(access);
        }
        let services = Box::leak(Box::new([zeroed::<ble_gatt_svc_def>(); 2]));
        services[0].type_ = 1;
        services[0].uuid = &SERVICE.u;
        services[0].characteristics = ch.as_ptr();
        if ble_gatts_count_cfg(services.as_ptr()) != 0 || ble_gatts_add_svcs(services.as_ptr()) != 0
        {
            return Err("ble_service");
        }
        if !background(c"remote", 16384, 3, 1, worker) {
            return Err("ble_task");
        }
        nimble_port_freertos_init(Some(host));
    }
    Ok(())
}

// The packaged SDK fixes CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_INTERNAL at
// library build time. Map only the two ordinary NimBLE host hooks to the
// same IDF heap used by the external mode. Radio, ISR and *_internal
// allocations remain in internal RAM. Both heaps use heap_caps_free().
#[no_mangle]
extern "C" fn __wrap_bt_osi_mem_malloc(size: usize) -> *mut c_void {
    unsafe { heap_caps_malloc(size, super::BYTE | super::EXTERNAL) }
}
#[no_mangle]
extern "C" fn __wrap_bt_osi_mem_calloc(n: usize, size: usize) -> *mut c_void {
    unsafe { heap_caps_calloc(n, size, super::BYTE | super::EXTERNAL) }
}
