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
pub mod session;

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

// ---------------- optional audio gain hook for media players ----------
/// Process interleaved S16 samples in place (samples, channels).  The UI
/// crate installs `org.novalinux.media-volume`'s live PCM gain here so the
/// UI-independent media library does not need to link UI code.
pub type AudioProcessor = fn(&mut [i16], usize);

fn processor_slot() -> &'static std::sync::Mutex<Option<AudioProcessor>> {
    static SLOT: std::sync::OnceLock<std::sync::Mutex<Option<AudioProcessor>>> =
        std::sync::OnceLock::new();
    SLOT.get_or_init(|| std::sync::Mutex::new(None))
}

pub fn set_audio_processor(processor: Option<AudioProcessor>) {
    if let Ok(mut g) = processor_slot().lock() {
        *g = processor;
    }
}

pub(crate) fn has_audio_processor() -> bool {
    processor_slot().lock().map(|g| g.is_some()).unwrap_or(false)
}

pub(crate) fn process_audio(samples: &mut [i16], channels: usize) {
    let proc = processor_slot().lock().ok().and_then(|g| *g);
    if let Some(f) = proc {
        f(samples, channels);
    }
}
