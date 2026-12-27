//! `qeaf_kernel` — host-testable Rust logic shared with the AArch64 bare-metal
//! `kernel-qeaf` binary.
//!
//! Every module here is pure `no_std` and unit-tested on the host; hardware
//! MMIO lives in `src/main.rs` and its hardware-only submodules.

#![cfg_attr(not(test), no_std)]

pub use qeaf_boot_protocol as boot;
pub use qeaf_cpio as cpio;
pub use qeaf_fastboot as fastboot;
pub use qeaf_fdt as fdt;
pub use qeaf_sha256 as sha256;
pub use qeaf_sparse as sparse;

#[cfg(target_os = "none")]
pub use drv_usb;

pub mod block;
#[cfg(target_os = "none")]
pub mod arch;
#[cfg(target_os = "none")]
pub mod early_screen;
pub mod bt_fw;
pub mod crash_reboot;
pub mod fastboot_backend;
pub mod font;
pub mod gpt;
pub mod paging;
pub mod elf;
pub mod buddy;
pub mod ui_touch;
pub mod syscall;
pub mod vfs;
pub mod vm;
pub mod pmic_reboot;
pub mod ringlog;
pub mod spmi_fmt;
pub mod trb;
pub mod usb_gadget;
pub mod usb_log_dump;
pub mod usb_trace;
pub mod watchdog;
