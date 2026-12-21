//! `volume-set` - Rust replacement for the legacy Alpine-era shell script.
//!
//! The shell/nova-volume helper pushes the central OS volume state through
//! `/usr/bin/volume-set <stream> <level>`. The legacy script configured an
//! ALSA-lib softvol plugin; the native image talks to the ALSA uAPI directly
//! (`aplay` scales S16 samples from `/opt/state/volume_state`), so this
//! binary keeps the CLI contract and state files, maintains the fixed
//! headphone PA headroom and the call gains, and always exits 0 when the
//! sound card is absent (like the old script's ignored tinymix failures).

use std::fs;
use std::path::Path;

fn clamp_level(v: i32) -> u32 {
    v.clamp(0, 100) as u32
}

fn parse_level(s: &str, default: u32) -> u32 {
    s.trim().parse::<i32>().map(clamp_level).unwrap_or(default)
}

fn state_get_key(key: &str) -> Option<u32> {
    let text = fs::read_to_string("/opt/state/volume_state").ok()?;
    let mut found = None;
    for line in text.lines() {
        if let Some((k, v)) = line.split_once('=') {
            if k.trim() == key {
                found = v.trim().parse::<i32>().ok().map(clamp_level);
            }
        }
    }
    found
}

fn legacy_get(name: &str) -> Option<u32> {
    let text = fs::read_to_string(format!("/opt/state/{name}")).ok()?;
    text.trim().parse::<i32>().ok().map(clamp_level)
}

fn write_state(name: &str, level: u32) {
    if Path::new("/opt/state").is_dir() {
        let _ = fs::write(format!("/opt/state/{name}"), format!("{level}\n"));
    }
}

fn apply_mixer(stream: &str, level: u32) {
    let Ok(m) = nova_device::audio::Mixer::open_default() else {
        return;
    };
    // Fixed headphone PA headroom (same value the legacy volume-set wrote).
    let _ = m.set("HPHL Volume", &[16]);
    let _ = m.set("HPHR Volume", &[16]);
    if stream == "call" {
        let vg = (level as i32 * 13 / 100).max(0);
        let _ = m.set("Voice Rx Gain", &[vg, vg, vg]);
        let _ = m.set("Voip Rx Gain", &[vg, vg, vg]);
    }
}

fn apply_stream(stream: &str, level: u32) {
    let file = match stream {
        "ring" => "volume_ring",
        "alarm" => "volume_alarm",
        "call" => "volume_call",
        _ => "volume",
    };
    write_state(file, level);
    apply_mixer(stream, level);
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("volume-set {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if args.is_empty() {
        // Restore media, ring and alarm from the central state (falling back
        // to the legacy per-stream files), like the old script's no-arg mode.
        let media = state_get_key("media")
            .or_else(|| legacy_get("volume"))
            .unwrap_or(50);
        let ring = state_get_key("ring")
            .or_else(|| legacy_get("volume_ring"))
            .unwrap_or(50);
        let alarm = state_get_key("alarm")
            .or_else(|| legacy_get("volume_alarm"))
            .unwrap_or(50);
        apply_stream("media", media);
        apply_stream("ring", ring);
        apply_stream("alarm", alarm);
        return;
    }
    let (stream, level) = match args[0].as_str() {
        "media" | "ring" | "alarm" | "call" => {
            let lv = args.get(1).map(|s| parse_level(s, 50)).unwrap_or(50);
            (args[0].as_str(), lv)
        }
        other => ("media", parse_level(other, 50)),
    };
    apply_stream(stream, level);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn level_parsing_clamps_and_defaults() {
        assert_eq!(parse_level("50", 10), 50);
        assert_eq!(parse_level("-4", 10), 0);
        assert_eq!(parse_level("250", 10), 100);
        assert_eq!(parse_level("bogus", 10), 10);
    }
}
