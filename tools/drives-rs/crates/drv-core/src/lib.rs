//! Core primitives shared by every driver in the stack.
//!
//! This crate knows nothing about any particular SoC or operating system: it
//! only defines the bus traits a driver talks through, the register/bitfield
//! helpers it builds on, and the small amount of synchronisation a kernel
//! needs.  Everything here is `no_std` and host-testable.

#![cfg_attr(not(any(test, feature = "std")), no_std)]
#![deny(unsafe_op_in_unsafe_fn)]

pub mod bus;
pub mod dma;
pub mod error;
pub mod irq;
pub mod mmio;
pub mod qmi;
pub mod reg;
pub mod sync;
pub mod time;

pub use error::{Error, Result};
pub use mmio::Mmio;
pub use reg::Field;
