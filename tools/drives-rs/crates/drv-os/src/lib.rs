//! NovaLinux user-space bridge for the violet Rust driver/firmware stack.
//!
//! Layers:
//! * [`hal`] - 27-feature `drv-hal` registry mapped to live Linux kernel
//!   interfaces (`/sys`, `/dev`, `/proc`) for a read-only census.
//! * [`firmware`] - Qualcomm ELF/MDT and WCN3990 board-data parsers built on
//!   `drv-fw`, plus the violet firmware manifest and `.bNN` verification.
//! * [`protocols`] - NMEA 0183, SMS PDU, consumer IR and QMI codecs shared
//!   with language runtimes and distributed services.
//! * [`models`] - battery/charger/rotation/cpufreq/storage models and sysfs
//!   bridges built on the `drv-*` crates.
//! * [`ffi`] - stable C ABI and `qeaf_drives_api()` for language runtimes.

pub mod ffi;
pub mod firmware;
pub mod hal;
pub mod models;
pub mod protocols;
#[cfg(unix)]
pub mod modem;
#[cfg(unix)]
pub mod qrtr;
#[cfg(unix)]
pub mod sensors;

pub mod json;

/// Version of the `drv-os` C ABI (independent from QEAF ABI v2-v9).
pub const API_VERSION: u32 = 1;
