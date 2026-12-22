//! Sensor stack for violet.
//!
//! The phone's sensor suite (accelerometer, gyroscope, magnetometer,
//! proximity, ambient light, hall effect) is behind the Sensor Service on the
//! ADSP/SLPI, reached over QMI.
//!
//! * [`ssc`] - SSC client protocol and sensor event decoding.
//! * [`rotation`] - screen auto-rotation policy, ported from the existing C
//!   `display_orientation.c` with identical deadband and dominance rules.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

pub mod rotation;
pub mod ssc;
pub mod ssc_proto;

pub use rotation::{Orientation, OrientationPolicy};
pub use ssc::{SensorEvent, SensorKind, SscClient, SscTransport, Vec3};
