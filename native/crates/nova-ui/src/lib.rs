//! Minimal framebuffer UI for the Nova Native initramfs.
//!
//! Draws a small launcher (services, log, reboot, power off) on the DRM fbdev
//! emulation and reads the touchscreen directly from evdev. Host previews use
//! `nova-ui --preview out.ppm`, which never opens a device.

pub mod app;
pub mod canvas;
pub mod ffmpeg;
pub mod fb;
mod font8x8;
pub mod touch;
