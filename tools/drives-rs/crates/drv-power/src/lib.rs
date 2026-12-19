//! Power subsystem for violet.
//!
//! * [`spmi`] - SPMI register-access framing and parity.
//! * [`charger`] - PM6150 SMB5 charger state machine and thermal mitigation.
//! * [`battery`] - capacity estimation (OCV + coulomb counting).
//! * [`gauge`] - PM6150 ADC-backed battery measurements.
//! * [`keys`] - power / volume keys through PON, RESIN and PM6150L GPIO.
//! * [`vibrator`] - PM6150 LDO haptics with amplitude control.
//! * [`flashlight`] - PM6150L flash/torch LED controller with thermal derating.
//! * [`sleep`] - deep sleep (RPMh sleep sets, PDC wake sources).

#![cfg_attr(not(any(test, feature = "std")), no_std)]

pub mod battery;
pub mod charger;
pub mod flashlight;
pub mod gauge;
pub mod keys;
pub mod sleep;
pub mod spmi;
pub mod vibrator;

pub use battery::BatteryModel;
pub use charger::{Charger, ChargerStatus, UsbType};
pub use keys::{Key, KeyDecoder, KeyEvent, RestartReason};
