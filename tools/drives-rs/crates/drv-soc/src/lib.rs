//! SM6150 platform data for the Xiaomi Redmi Note 7 Pro (`violet`).
//!
//! This crate is pure data: addresses, interrupt numbers, PMIC peripherals,
//! OPP tables and board wiring.  Drivers depend on it instead of hardcoding
//! hardware numbers, and the HAL wires them together.
//!
//! ```text
//! drv-core  <-  drv-soc  <-  drv-display, drv-touch, drv-power, ...
//! ```

#![cfg_attr(not(any(test, feature = "std")), no_std)]

pub mod opp;
pub mod pmic;
pub mod sm6150;
pub mod violet;

pub use sm6150 as soc;
pub use violet as board;

/// Everything a driver needs to know about the machine it runs on.
#[derive(Debug, Clone, Copy)]
pub struct Platform {
    pub soc: &'static str,
    pub board: &'static str,
    pub model: &'static str,
}

/// The platform this crate describes.
pub const VIOLET: Platform = Platform {
    soc: sm6150::SOC_NAME,
    board: violet::CODENAME,
    model: violet::MODEL,
};

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn platform_identity() {
        assert_eq!(VIOLET.soc, "SM6150");
        assert_eq!(VIOLET.board, "violet");
        assert!(VIOLET.model.contains("Note 7 Pro"));
    }
}
