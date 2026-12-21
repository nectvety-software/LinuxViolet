//! USB gadget setup for the native initramfs.
//!
//! The configfs work lives in `nova_device::usb` so the init and the serial
//! console share one implementation of the mode contract.

use nova_device::usb::{self, UsbMode};
use nova_logging::Logger;

pub fn apply_mode(mode: UsbMode, at_boot: bool, logger: &Logger) {
    match usb::apply(mode, at_boot) {
        Ok(applied) => logger.info(&format!("usb mode: {}", applied.as_str())),
        Err(e) => logger.warn(&format!("usb mode {}: {e}", mode.as_str())),
    }
}
