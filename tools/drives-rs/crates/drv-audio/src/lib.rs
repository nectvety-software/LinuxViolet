//! Audio stack for violet.
//!
//! * [`soundwire`] - SoundWire master/slave protocol used by the WCD9375.
//! * [`wcd9375`] - the codec: mixer paths (names taken from the stock
//!   `mixer_paths_idp.xml`) and MBHC headset detection.
//! * [`tas2563`] - the speaker amplifier on i2c4 (0x4c, reset GPIO 22).
//! * [`lpass`] - the ADSP audio front-end and LPASS macro register blocks.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

pub mod lpass;
pub mod soundwire;
pub mod tas2563;
pub mod wcd9375;

pub use wcd9375::{JackType, Wcd9375};
