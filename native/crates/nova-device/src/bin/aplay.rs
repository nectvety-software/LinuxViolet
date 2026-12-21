//! `aplay` - drop-in playback CLI for the Nova Native image.
//!
//! Replaces the Alpine `alsa-utils` binary for the argument subset used by
//! Nova AI voice, media-rs, Music and Nova Shell:
//!
//!   aplay [-q] [-D DEV] file.wav
//!   aplay [-q] [-D DEV] -t raw -f S16_LE -r RATE -c CHANNELS
//!   ... | aplay -D mediaplay -t raw -f S16_LE -r 48000 -c 2
//!
//! Audio goes straight to the kernel ALSA uAPI (`/dev/snd/pcmC0D0p`) through
//! `nova_device::audio::Pcm`; the -D device name is accepted for CLI
//! compatibility (dmix/plug are not needed, apps do their own volume).

use std::fs::File;
use std::io::{self, Read};

use nova_device::audio::{Pcm, Wav};

/// Per-stream level from `/opt/state/volume_state`, mirroring the legacy
/// `asound.conf` softvol controls (`default` -> media, `ring`, `alarm`).
/// `mediaplay` is intentionally unscaled: the native media player applies
/// its own linear software volume. Returns None when no state exists yet.
fn stream_level(stream: &str) -> Option<u32> {
    let text = std::fs::read_to_string("/opt/state/volume_state").ok();
    if let Some(text) = text {
        let mut muted = false;
        let mut found = None;
        for line in text.lines() {
            if let Some((k, v)) = line.split_once('=') {
                let v = v.trim();
                match k.trim() {
                    "muted" => muted = v == "1",
                    "media" if stream == "media" => {
                        found = v.parse::<i32>().ok().map(|x| x.clamp(0, 100) as u32)
                    }
                    "ring" if stream == "ring" => {
                        found = v.parse::<i32>().ok().map(|x| x.clamp(0, 100) as u32)
                    }
                    "alarm" if stream == "alarm" => {
                        found = v.parse::<i32>().ok().map(|x| x.clamp(0, 100) as u32)
                    }
                    _ => {}
                }
            }
        }
        if muted && stream != "alarm" {
            return Some(0);
        }
        if let Some(level) = found {
            return Some(level);
        }
    }
    // Legacy per-stream state files (written before volume_state existed).
    let legacy = match stream {
        "ring" => "/opt/state/volume_ring",
        "alarm" => "/opt/state/volume_alarm",
        _ => "/opt/state/volume",
    };
    std::fs::read_to_string(legacy)
        .ok()
        .and_then(|s| s.trim().parse::<i32>().ok())
        .map(|x| x.clamp(0, 100) as u32)
}

/// Scales interleaved S16_LE samples by `level`/100 (0 = silence).
fn scale_s16(buf: &mut [u8], frames: usize, frame_bytes: usize, level: u32) {
    if level >= 100 {
        return;
    }
    if level == 0 {
        buf[..frames * frame_bytes].fill(0);
        return;
    }
    let samples = frames * frame_bytes / 2;
    for i in 0..samples {
        let off = i * 2;
        let s = i16::from_le_bytes([buf[off], buf[off + 1]]) as i32;
        let scaled = ((s * level as i32) / 100).clamp(i16::MIN as i32, i16::MAX as i32);
        buf[off..off + 2].copy_from_slice(&(scaled as i16).to_le_bytes());
    }
}

fn usage() -> &'static str {
    "aplay 0.1.0 (Nova Native, raw ALSA uAPI)\n\
     usage: aplay [-q] [-D DEV] [-t raw|wav] [-f S16_LE] [-r RATE] [-c CH] [-d SEC]\n\
                  [FILE]\n\
     Reads FILE (or stdin for -t raw) and plays it on /dev/snd/pcmC0D0p.\n"
}

fn play_stream<R: Read>(
    mut reader: R,
    rate: u32,
    channels: u32,
    max_secs: Option<f64>,
    level: Option<u32>,
) -> io::Result<()> {
    let mut pcm = Pcm::open_playback()?;
    pcm.set_params(rate, channels)?;
    pcm.prepare()?;
    let frame_bytes = 2 * channels as usize;
    let max_frames = max_secs
        .filter(|s| *s > 0.0)
        .map(|s| (s * rate as f64) as usize);
    let chunk_frames = pcm.period_frames.max(256);
    let mut buf = vec![0u8; chunk_frames * frame_bytes];
    let mut total_frames = 0usize;
    loop {
        let mut filled = 0usize;
        while filled < buf.len() {
            match reader.read(&mut buf[filled..]) {
                Ok(0) => break,
                Ok(n) => filled += n,
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(e) => return Err(e),
            }
        }
        if filled < frame_bytes {
            break;
        }
        let mut frames = filled / frame_bytes;
        if let Some(max) = max_frames {
            if total_frames >= max {
                break;
            }
            frames = frames.min(max - total_frames);
        }
        if let Some(gain) = level {
            scale_s16(&mut buf, frames, frame_bytes, gain);
        }
        // Stream one PCM period at a time (bounded by period_frames so the
        // driver never gets a write larger than the buffer).
        let mut off_frames = 0usize;
        while off_frames < frames {
            let take = (frames - off_frames).min(chunk_frames);
            let start = off_frames * frame_bytes;
            let mut part = buf[start..start + take * frame_bytes].to_vec();
            let written = pcm.write_frames(&mut part)?;
            if written == 0 {
                break;
            }
            off_frames += written;
        }
        total_frames += off_frames;
        if filled < buf.len() {
            break;
        }
    }
    pcm.drain()?;
    Ok(())
}

fn play_wav_file(path: &str, level: Option<u32>) -> io::Result<()> {
    let raw = std::fs::read(path)?;
    let wav = Wav::parse(&raw).map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
    play_stream(
        io::Cursor::new(wav.data),
        wav.rate,
        wav.channels as u32,
        None,
        level,
    )
}

fn play_raw_file(
    path: &str,
    rate: u32,
    channels: u32,
    secs: Option<f64>,
    level: Option<u32>,
) -> io::Result<()> {
    let f = File::open(path)?;
    play_stream(f, rate, channels, secs, level)
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("aplay {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if args.iter().any(|a| a == "-h" || a == "--help") {
        print!("{}", usage());
        return;
    }
    let mut raw = false;
    let mut rate = 48_000u32;
    let mut channels = 2u32;
    let mut secs: Option<f64> = None;
    let mut file: Option<String> = None;
    let mut device: Option<String> = None;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "-q" | "--quiet" | "-v" | "--verbose" | "-m" | "--mmap" | "-N" | "--nonblock" => {}
            "-D" | "--device" => {
                i += 1;
                device = args.get(i).cloned();
            }
            "-t" | "--file-type" => {
                i += 1;
                raw = args.get(i).map(|s| s == "raw").unwrap_or(false);
            }
            "-f" | "--format" => {
                i += 1;
            }
            "-r" | "--rate" => {
                i += 1;
                if let Some(v) = args.get(i).and_then(|s| s.parse().ok()) {
                    rate = v;
                }
            }
            "-c" | "--channels" => {
                i += 1;
                if let Some(v) = args.get(i).and_then(|s| s.parse().ok()) {
                    channels = v;
                }
            }
            "-d" | "--duration" => {
                i += 1;
                secs = args.get(i).and_then(|s| s.parse().ok());
            }
            a if a.starts_with("--device=")
                || a.starts_with("--rate=")
                || a.starts_with("--channels=")
                || a.starts_with("--duration=")
                || a.starts_with("--file-type=") =>
            {
                if let Some((k, v)) = a.split_once('=') {
                    match k {
                        "--device" => device = Some(v.to_string()),
                        "--file-type" => raw = v == "raw",
                        "--rate" => rate = v.parse().unwrap_or(rate),
                        "--channels" => channels = v.parse().unwrap_or(channels),
                        "--duration" => secs = v.parse().ok(),
                        _ => {}
                    }
                }
            }
            a if a.starts_with('-') => {
                // Ignore unknown ALSA flags; still allow the file argument.
            }
            a => file = Some(a.to_string()),
        }
        i += 1;
    }
    let stream = match device.as_deref() {
        None | Some("default") | Some("softvol") => Some("media"),
        Some("ring") => Some("ring"),
        Some("alarm") => Some("alarm"),
        // mediaplay is scaled by the media player itself; hw:0,0 is raw.
        _ => None,
    };
    let level = stream.and_then(stream_level);
    let result = match file {
        Some(path) => {
            if raw {
                play_raw_file(&path, rate, channels, secs, level)
            } else {
                play_wav_file(&path, level)
            }
        }
        None => {
            if !raw {
                eprintln!("aplay: no WAV file (use -t raw to read PCM from stdin)");
                std::process::exit(2);
            }
            // Stream stdin; limit handled by play_stream. Drain any remaining
            // pipe promptly after the duration expires.
            let stdin = io::stdin();
            let res = play_stream(stdin.lock(), rate, channels, secs, level);
            if res.is_ok() {
                // A duration-limited raw stream may still have a writer on
                // the other end; exit without waiting for its EOF.
                std::process::exit(0);
            }
            res
        }
    };
    if let Err(e) = result {
        eprintln!("aplay: {e}");
        std::process::exit(1);
    }
}
