//! Nova Browser Core — a lightweight, non-Chromium web engine in Rust for
//! LinuxViolet (Xiaomi Redmi Note 7 Pro / violet, ARM64).
//!
//! Layers:
//! - `browser`  session, tabs, navigation history (no engine internals)
//! - `network`  async HTTP(S) client, cookies, cache
//! - `engine`   HTML DOM, CSS cascade, layout, rendering, JavaScript bridge
//! - `graphics` software rasterizer + image decoding
//! - `platform` LinuxViolet display/input integration
//! - `security` origin policy, permission model, CSP
//! - `storage`  bookmarks, history, downloads
//! - `ffi`      stable C ABI for the launcher and QEAF runtime

pub mod browser;
pub mod engine;
pub mod ffi;
pub mod graphics;
pub mod network;
pub mod platform;
pub mod security;
pub mod storage;

pub const VERSION: &str = env!("CARGO_PKG_VERSION");
