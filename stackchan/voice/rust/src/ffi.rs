//! Shared ABI with scv_audio.h and scv_budget_policy.h. C++ owns storage and I/O.
use crate::{
    audio,
    budget::{self, Period, State, Stop},
};
use core::slice;

const _: () = assert!(core::mem::size_of::<State>() == 32);
const _: () = assert!(core::mem::size_of::<Period>() == 16);

#[no_mangle]
pub extern "C" fn scv_audio_len(samples: usize, encoded: bool) -> usize {
    audio::encoded_len(samples, encoded).unwrap_or(0)
}

/// # Safety
/// pcm must hold samples * 2 initialized bytes. Output must be a separate
/// writable allocation containing at least capacity bytes. Neither may be
/// accessed concurrently. Both buffers stay with the C++ caller.
#[no_mangle]
pub unsafe extern "C" fn scv_audio_write(
    pcm: *const u8,
    samples: usize,
    output: *mut u8,
    capacity: usize,
    encoded: bool,
) -> usize {
    let Some(len) = audio::encoded_len(samples, encoded) else {
        return 0;
    };
    if pcm.is_null() || output.is_null() || capacity < len {
        return 0;
    }
    // SAFETY: The preconditions above hold for the recorder and the PSRAM buffer.
    // encoded_len bounded both lengths before any slice or multiplication.
    let input = unsafe { slice::from_raw_parts(pcm, samples * 2) };
    let dst = unsafe { slice::from_raw_parts_mut(output, len) };
    audio::write(input, dst, encoded).unwrap_or(0)
}

/// # Safety
/// pcm points to samples initialized, aligned i16 values for this call.
#[no_mangle]
pub unsafe extern "C" fn scv_audio_energy(pcm: *const i16, samples: usize) -> u64 {
    if pcm.is_null() || audio::encoded_len(samples, false).is_none() {
        return 0;
    }
    // SAFETY: The caller supplies the recording chunk. Length is checked above.
    audio::sum_squares(unsafe { slice::from_raw_parts(pcm, samples) })
}

// Budget objects are non-null, aligned and borrowed for the duration of each
// call. Mutable data is either local to the main loop or protected by usageMutex.
#[no_mangle]
pub extern "C" fn scv_budget_period(out: &mut Period, now: i64, day: u32, minute: u32) {
    *out = budget::period(now, day, minute).unwrap_or_default();
}

#[no_mangle]
pub extern "C" fn scv_budget_valid(s: &State) -> bool {
    s.valid()
}

#[no_mangle]
pub extern "C" fn scv_budget_advance(s: &mut State, p: &Period) -> Stop {
    s.advance(*p)
}

#[no_mangle]
pub extern "C" fn scv_budget_hold() -> u32 {
    budget::HOLD
}

#[no_mangle]
pub extern "C" fn scv_budget_check(
    s: &State,
    weekly: u32,
    monthly_usd: f64,
    abacus: bool,
    usd_hold: f64,
) -> Stop {
    s.check(weekly, monthly_usd, abacus, usd_hold)
}

#[no_mangle]
pub extern "C" fn scv_budget_bill(
    s: &mut State,
    abacus: bool,
    usd_hold: f64,
    usd: f64,
    credits: f64,
) {
    s.bill(abacus, usd_hold, usd, credits);
}
