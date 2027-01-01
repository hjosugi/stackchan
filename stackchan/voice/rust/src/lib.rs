//! Allocation-free logic for AKFW. Only the C ABI module handles raw pointers.
#![cfg_attr(target_os = "none", no_std)]
#![deny(unsafe_op_in_unsafe_fn)]

#[cfg(target_os = "none")]
#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    extern "C" {
        fn abort() -> !;
    }
    // SAFETY: The board and host C runtimes provide abort. Never unwind into C++.
    unsafe { abort() }
}

mod audio;
mod budget;
mod ffi;
