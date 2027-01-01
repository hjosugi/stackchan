//! FreeRTOS resources. Only task context may use these non-recursive locks.
use super::sys::*;
use alloc::boxed::Box;
use core::{
    cell::UnsafeCell,
    ffi::{c_char, c_void, CStr},
    ptr,
    sync::atomic::{AtomicPtr, Ordering},
};

// ESP-IDF on the prebuilt CoreS3 SDK starts ipc0/1 with only 1024 bytes.
// Starting the Bluetooth controller during Wi-Fi startup can hit the ipc0
// stack watchpoint. Give just those two IDF tasks room for the callback.
unsafe extern "C" {
    fn __real_xTaskCreatePinnedToCore(
        entry: TaskFunction_t,
        name: *const c_char,
        size: u32,
        arg: *mut c_void,
        priority: UBaseType_t,
        out: *mut TaskHandle_t,
        cpu: BaseType_t,
    ) -> BaseType_t;
}
#[no_mangle]
unsafe extern "C" fn __wrap_xTaskCreatePinnedToCore(
    entry: TaskFunction_t,
    name: *const c_char,
    mut size: u32,
    arg: *mut c_void,
    priority: UBaseType_t,
    out: *mut TaskHandle_t,
    cpu: BaseType_t,
) -> BaseType_t {
    // SAFETY: task names are NUL-terminated by the IDF caller. Preserve all
    // arguments including the original stack for every other task.
    unsafe {
        if size < 3072
            && !name.is_null()
            && priority == 24
            && matches!(CStr::from_ptr(name).to_bytes(), b"ipc0" | b"ipc1")
        {
            size = 3072;
        }
        __real_xTaskCreatePinnedToCore(entry, name, size, arg, priority, out, cpu)
    }
}

pub fn margins() -> serde_json::Value {
    let mut out = serde_json::json!({});
    // Only query permanent tasks. ESP-IDF reports minimum unused bytes.
    for name in [
        c"ipc0", c"ipc1", c"voice", c"sound", c"neck", c"persist", c"manage", c"sensors", c"chat",
        c"remote", c"akfw",
    ] {
        unsafe {
            let task = xTaskGetHandle(name.as_ptr());
            if !task.is_null() {
                out[name.to_str().unwrap()] = uxTaskGetStackHighWaterMark(task).into();
            }
        }
    }
    out
}

pub struct Shared<T> {
    handle: QueueHandle_t,
    value: UnsafeCell<T>,
}
// SAFETY: A FreeRTOS priority-inheriting mutex serializes access across CPUs.
// A borrowed reference cannot escape the closure. No ISR uses this wrapper.
unsafe impl<T: Send> Sync for Shared<T> {}
unsafe impl<T: Send> Send for Shared<T> {}
impl<T> Shared<T> {
    pub fn new(t: T) -> Self {
        let handle = unsafe { xQueueCreateMutex(1) };
        assert!(!handle.is_null());
        Self {
            handle,
            value: UnsafeCell::new(t),
        }
    }
    pub fn try_with<R>(&self, wait: u32, f: impl FnOnce(&mut T) -> R) -> Option<R> {
        if unsafe { xQueueSemaphoreTake(self.handle, wait) } != 1 {
            return None;
        }
        let result = f(unsafe { &mut *self.value.get() });
        // Target panics abort the whole firmware. No unwinding through RTOS frames.
        assert_eq!(
            unsafe { xQueueGenericSend(self.handle, ptr::null(), 0, 0) },
            1
        );
        Some(result)
    }
    pub fn with<R>(&self, f: impl FnOnce(&mut T) -> R) -> R {
        self.try_with(u32::MAX, f).expect("rtos mutex")
    }
}
impl<T> Drop for Shared<T> {
    fn drop(&mut self) {
        unsafe { vQueueDelete(self.handle) }
    }
}

pub struct Once<T: Sync>(AtomicPtr<T>);
impl<T: Sync + 'static> Once<T> {
    pub const fn empty() -> Self {
        Self(AtomicPtr::new(ptr::null_mut()))
    }
    pub fn set(&'static self, t: T) {
        let p = Box::into_raw(Box::new(t));
        assert!(self
            .0
            .compare_exchange(ptr::null_mut(), p, Ordering::Release, Ordering::Relaxed)
            .is_ok());
    }
    pub fn get(&'static self) -> &'static T {
        let p = self.0.load(Ordering::Acquire);
        // SAFETY: published once from a permanent Box, never reset.
        unsafe { p.as_ref() }.expect("not initialized")
    }
}

pub fn spawn(name: &CStr, bytes: u32, priority: u32, cpu: i32, task: fn() -> !) -> bool {
    spawn_caps(
        name,
        bytes,
        priority,
        cpu,
        task,
        super::INTERNAL | super::BYTE,
    )
}
pub fn background(name: &CStr, bytes: u32, priority: u32, cpu: i32, task: fn() -> !) -> bool {
    spawn_caps(
        name,
        bytes,
        priority,
        cpu,
        task,
        super::EXTERNAL | super::BYTE,
    )
}
fn spawn_caps(
    name: &CStr,
    bytes: u32,
    priority: u32,
    cpu: i32,
    task: fn() -> !,
    caps: u32,
) -> bool {
    unsafe extern "C" fn trampoline(p: *mut c_void) {
        // SAFETY: this private trampoline receives the unique Box allocated below.
        let f = unsafe { Box::from_raw(p.cast::<fn() -> !>()) };
        let run = *f;
        drop(f);
        run()
    }
    let p = Box::into_raw(Box::new(task));
    let ok = unsafe {
        xTaskCreatePinnedToCoreWithCaps(
            Some(trampoline),
            name.as_ptr(),
            bytes,
            p.cast(),
            priority,
            ptr::null_mut(),
            cpu,
            caps,
        )
    } == 1;
    if !ok {
        unsafe { drop(Box::from_raw(p)) }
    }
    ok
}
