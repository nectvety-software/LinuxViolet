//! Display stack for violet.
//!
//! * [`dsi`] - MIPI DSI host controller, DCS packet encoding and D-PHY timing.
//! * [`panel`] - the Shenchao NT36672A 1080x2340 video-mode panel, with the
//!   init sequence ported from the working mainline driver.
//! * [`wled`] - PM6150L WLED5 backlight over SPMI.
//! * [`lcdb`] - PM6150L LCD bias (panel AVDD/AVEE).

#![cfg_attr(not(any(test, feature = "std")), no_std)]

pub mod dsi;
pub mod lcdb;
pub mod panel;
pub mod wled;

pub use dsi::{DsiConfig, DsiHost, DsiOps, PhyTiming, Timing};
pub use panel::{Nt36672a, PanelState};
