//! NVS and LittleFS transactions may stop the external-memory cache. Execute
//! them on a permanent internal stack. No borrowed caller buffer crosses tasks.
use super::{
    nvs::Nvs,
    rt::{self, Once, Shared},
    sys::*,
};
use crate::{Result, Store};
use alloc::{boxed::Box, string::String, vec::Vec};
use core::{any::Any, ptr};

type Output = Box<dyn Any + Send>;
type Job = Box<dyn FnOnce() -> Output + Send>;
struct Signal(QueueHandle_t);
// SAFETY: FreeRTOS counting semaphores live for the life of this firmware.
// No interrupt accesses the handle and no task deletes the semaphore.
unsafe impl Sync for Signal {}
impl Signal {
    fn new() -> Self {
        let p = unsafe { xQueueCreateCountingSemaphore(1, 0) };
        assert!(!p.is_null());
        Self(p)
    }
    fn give(&self) {
        assert_eq!(unsafe { xQueueGenericSend(self.0, ptr::null(), 0, 0) }, 1)
    }
    fn wait(&self) {
        assert_eq!(unsafe { xQueueSemaphoreTake(self.0, u32::MAX) }, 1)
    }
}
struct Slot {
    lock: Shared<()>,
    work: Shared<Option<Job>>,
    reply: Shared<Option<Output>>,
    start: Signal,
    finished: Signal,
    device: Nvs,
}
static SLOT: Once<Slot> = Once::empty();
pub struct Storage;
pub fn init() -> Result<()> {
    SLOT.set(Slot {
        lock: Shared::new(()),
        work: Shared::new(None),
        reply: Shared::new(None),
        start: Signal::new(),
        finished: Signal::new(),
        device: Nvs::init()?,
    });
    if !rt::spawn(c"persist", 8192, 5, 1, run) {
        return Err("storage_task");
    }
    Ok(())
}
fn run() -> ! {
    let slot = SLOT.get();
    loop {
        slot.start.wait();
        let job = slot.work.with(Option::take).unwrap();
        let result = job();
        slot.reply.with(|r| *r = Some(result));
        slot.finished.give();
    }
}
/// Strictly one outstanding transaction. The worker only accesses the raw
/// device and filesystem, never application locks or this dispatch function.
pub fn call<T: Send + 'static>(f: impl FnOnce() -> T + Send + 'static) -> T {
    let slot = SLOT.get();
    slot.lock.with(|_| {
        let job: Job = Box::new(move || Box::new(f()));
        slot.work.with(|w| *w = Some(job));
        slot.start.give();
        slot.finished.wait();
        let out = slot.reply.with(Option::take).unwrap();
        *out.downcast::<T>().ok().expect("storage result type")
    })
}
impl Store for Storage {
    fn blob(&self, k: &str) -> Result<Option<Vec<u8>>> {
        let key = String::from(k);
        call(move || SLOT.get().device.blob(&key))
    }
    fn text(&self, k: &str) -> Result<Option<String>> {
        let key = String::from(k);
        call(move || SLOT.get().device.text(&key))
    }
    fn byte(&self, k: &str) -> Result<Option<u8>> {
        let key = String::from(k);
        call(move || SLOT.get().device.byte(&key))
    }
    fn uint(&self, k: &str) -> Result<Option<u32>> {
        let key = String::from(k);
        call(move || SLOT.get().device.uint(&key))
    }
    fn put(&self, k: &str, v: &[u8]) -> Result<()> {
        let key = String::from(k);
        let data = v.to_vec();
        call(move || SLOT.get().device.put(&key, &data))
    }
    fn put_text(&self, k: &str, v: &str) -> Result<()> {
        let key = String::from(k);
        let data = String::from(v);
        call(move || SLOT.get().device.put_text(&key, &data))
    }
    fn put_byte(&self, k: &str, v: u8) -> Result<()> {
        let key = String::from(k);
        call(move || SLOT.get().device.put_byte(&key, v))
    }
    fn put_uint(&self, k: &str, v: u32) -> Result<()> {
        let key = String::from(k);
        call(move || SLOT.get().device.put_uint(&key, v))
    }
}
