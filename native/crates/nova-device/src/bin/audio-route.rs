//! `audio-route` - boot-time headphone/base audio path for the native image.
//!
//! Replaces the legacy `/usr/bin/audio-route` shell + `tinymix` with a native
//! ALSA-uAPI Rust binary. Runs as a service after PID 1 has requested ADSP
//! boot; waits for the sm6150 card to register, then applies the WCD937x
//! headphone path and the PRI_MI2S route used by the TAS2563 amplifier.

use nova_device::audio::{self, Mixer};

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("audio-route {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if !audio::wait_sound_card(90) {
        eprintln!("audio-route: sm6150 sound card not found");
        std::process::exit(1);
    }
    let m = match Mixer::open_default() {
        Ok(m) => m,
        Err(e) => {
            eprintln!("audio-route: mixer: {e}");
            std::process::exit(1);
        }
    };
    let level: i32 = std::env::var("NOVA_SPK_LEVEL")
        .ok()
        .and_then(|v| v.trim().parse().ok())
        .unwrap_or(0);
    let mut warnings = audio::route_headphone(&m);
    warnings.extend(audio::route_speaker(&m, level));
    for w in &warnings {
        eprintln!("audio-route: warning: {w}");
    }
    println!(
        "audio-route: headphone + speaker path applied ({} warning(s))",
        warnings.len()
    );
}
