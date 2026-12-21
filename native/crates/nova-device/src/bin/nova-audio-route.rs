//! `nova-audio-route` - Rust audio path control for the violet sound card.
//!
//!   nova-audio-route voice     TAS2563 speaker + WCD937x AMIC1 microphone
//!   nova-audio-route speaker   TAS2563 loudspeaker on PRI_MI2S
//!   nova-audio-route mic       WCD937x AMIC1 capture (ADC0/DEC0)
//!   nova-audio-route status    print the voice-related mixer controls
//!   nova-audio-route boot      wait for card, apply speaker + mic
//!
//! Replaces the legacy `tinymix` shell script with the ALSA control uAPI.

use nova_device::audio::{self, Mixer};

fn usage() -> &'static str {
    "nova-audio-route 0.1.0\n\
     usage: nova-audio-route voice|speaker|mic|status|boot\n\
     env: NOVA_MIC_ADC_GAIN (0..20, default 8), NOVA_MIC_DEC_GAIN (0..124, default 84),\n\
          NOVA_SPK_LEVEL (0..22, default 0)\n"
}

fn env_i32(name: &str, default: i32) -> i32 {
    std::env::var(name)
        .ok()
        .and_then(|v| v.trim().parse().ok())
        .unwrap_or(default)
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-audio-route {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    let mode = args.first().map(String::as_str).unwrap_or("voice");
    if !matches!(mode, "voice" | "speaker" | "mic" | "status" | "boot") {
        eprint!("{}", usage());
        std::process::exit(2);
    }
    if mode != "status" && !audio::wait_sound_card(60) {
        eprintln!("nova-audio-route: sm6150 sound card not found");
        std::process::exit(1);
    }
    let m = match Mixer::open_default() {
        Ok(m) => m,
        Err(e) => {
            eprintln!("nova-audio-route: mixer: {e}");
            std::process::exit(1);
        }
    };
    let adc = env_i32("NOVA_MIC_ADC_GAIN", 8);
    let dec = env_i32("NOVA_MIC_DEC_GAIN", 84);
    let level = env_i32("NOVA_SPK_LEVEL", 0);
    let warnings = match mode {
        "voice" | "boot" => {
            let mut w = audio::route_speaker(&m, level);
            w.extend(audio::route_mic(&m, adc, dec));
            w
        }
        "speaker" => audio::route_speaker(&m, level),
        "mic" => audio::route_mic(&m, adc, dec),
        "status" => {
            for l in audio::route_status(&m) {
                println!("{l}");
            }
            Vec::new()
        }
        _ => Vec::new(),
    };
    for w in &warnings {
        eprintln!("nova-audio-route: warning: {w}");
    }
    if mode != "status" {
        eprintln!(
            "nova-audio-route: applied {mode} ({} warning(s))",
            warnings.len()
        );
    }
}
