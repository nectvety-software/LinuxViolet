//! Firmware containers used by the violet boot chain.
//!
//! * [`elf`] - the ELF32/ELF64 program-header reader everything else builds on.
//! * [`mdt`] - Qualcomm split firmware images (`adsp.mdt` + `adsp.b00..bNN`),
//!   the format of the ADSP, CDSP, modem and Wi-Fi firmware on this device.
//! * [`bdf`] - WCN3990 board data (`bdwlan.bin`).
//! * [`manifest`] - which firmware violet needs, where it comes from and what
//!   it drives.
//!
//! Everything is `no_std` and works on borrowed slices: the HAL maps the
//! firmware partition once and hands slices to the drivers.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

pub mod bdf;
pub mod elf;
pub mod manifest;
pub mod mdt;

pub use elf::Elf;
pub use mdt::Mdt;

/// Firmware loading error, mapped onto the shared driver error type.
pub type Result<T> = drv_core::Result<T>;
