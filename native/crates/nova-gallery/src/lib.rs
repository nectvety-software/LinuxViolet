//! Photon Gallery port for NovaLinux (Rust).
//!
//! Pha 1: lõi dữ liệu, theme, bố cục — không phụ thuộc display, chạy test được
//! trên host và cross-build aarch64-musl. Pha sau sẽ nối renderer DRM + TTF
//! và thay `/usr/bin/nova-gallery`.

pub mod app;
pub mod editor;
pub mod ffi;
pub mod json;
pub mod layout;
pub mod library;
pub mod model;
pub mod render;
pub mod sha256;
pub mod stitch;
pub mod theme;
