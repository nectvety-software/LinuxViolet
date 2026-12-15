//! NovaLinux native media library.
//!
//! Two playback paths live here, deliberately separate from the web:
//!
//! * Local files on the device use these native backends — music via
//!   mpg123/aplay (`music`), video via FFmpeg libraries dlopened from
//!   the Chromium chroot (`video`, musl builds only).
//! * Media inside web pages uses the browser's JS/HTML5 stack and
//!   never touches this library.

pub mod meta;
pub mod music;

#[cfg(target_env = "musl")]
pub mod convert;
#[cfg(target_env = "musl")]
pub mod ff;
#[cfg(target_env = "musl")]
pub mod player;
#[cfg(target_env = "musl")]
pub mod video;

#[cfg(target_env = "musl")]
pub use player::{PlayState, VideoPlayer};
pub use meta::{read_meta, Meta};
pub use music::{MusicPlayer, MusicState, Repeat};
