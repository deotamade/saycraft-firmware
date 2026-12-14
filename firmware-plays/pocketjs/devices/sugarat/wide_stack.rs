// SPDX-License-Identifier: Apache-2.0
//! Builds a [`Ui`] on a task whose stack lives in PSRAM.
//!
//! The Xtensa constructor uses about 33 KiB of stack. The display task has
//! 16 KiB and the voice worker reserves another 32 KiB of internal RAM.

use alloc::boxed::Box;
#[cfg(target_arch = "xtensa")]
use core::{
    ffi::c_void,
    ptr,
    sync::atomic::{AtomicPtr, Ordering},
};
use pocketjs_core::Ui;

/// ESP-IDF specifies task stack sizes in bytes.
#[cfg(target_arch = "xtensa")]
const BUILDER_STACK_BYTES: u32 = 64 * 1024;

#[cfg(target_arch = "xtensa")]
mod sys {
    use core::ffi::c_void;

    /// `MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT` from `esp_heap_caps.h`.
    pub const STACK_CAPS: u32 = (1 << 10) | (1 << 2);
    pub const PD_PASS: i32 = 1;
    /// `tskNO_AFFINITY` from `task.h`.
    pub const NO_AFFINITY: i32 = 0x7fff_ffff;

    unsafe extern "C" {
        // `xTaskCreateWithCaps` is a static inline wrapper around this.
        pub fn xTaskCreatePinnedToCoreWithCaps(
            code: unsafe extern "C" fn(*mut c_void),
            name: *const u8,
            stack_depth: u32,
            arg: *mut c_void,
            priority: u32,
            handle: *mut *mut c_void,
            core: i32,
            caps: u32,
        ) -> i32;
        pub fn vTaskDeleteWithCaps(handle: *mut c_void);
        pub fn vTaskDelay(ticks: u32);
    }
}

/// Shared between the caller and the builder task. The caller owns it and the
/// builder writes `ui` exactly once before it stops running.
#[cfg(target_arch = "xtensa")]
struct Job {
    ui: AtomicPtr<Ui>,
}

#[cfg(target_arch = "xtensa")]
unsafe extern "C" fn build(arg: *mut c_void) {
    let ui = Box::into_raw(Box::new(Ui::new()));
    unsafe { (*arg.cast::<Job>()).ui.store(ui, Ordering::Release) };
    unsafe {
        // `vTaskDeleteWithCaps` parks this task and lets a clean-up task free
        // its PSRAM stack, so the caller never has to wait for it.
        sys::vTaskDeleteWithCaps(core::ptr::null_mut());
    }
}

/// Returns a fresh `Ui` or fails if the builder task cannot be allocated.
#[cfg(target_arch = "xtensa")]
pub fn new_ui() -> Option<Box<Ui>> {
    let job = Job {
        ui: AtomicPtr::new(ptr::null_mut()),
    };
    let created = unsafe {
        sys::xTaskCreatePinnedToCoreWithCaps(
            build,
            c"pocket_ui".as_ptr(),
            BUILDER_STACK_BYTES,
            ptr::from_ref(&job).cast_mut().cast(),
            1,
            ptr::null_mut(),
            sys::NO_AFFINITY,
            sys::STACK_CAPS,
        )
    };
    if created != sys::PD_PASS {
        return None;
    }
    loop {
        let ui = job.ui.load(Ordering::Acquire);
        if !ui.is_null() {
            return Some(unsafe { Box::from_raw(ui) });
        }
        unsafe { sys::vTaskDelay(1) };
    }
}

/// Returns a fresh `Ui` built directly, for host tests.
#[cfg(not(target_arch = "xtensa"))]
pub fn new_ui() -> Option<Box<Ui>> {
    Some(Box::new(Ui::new()))
}
