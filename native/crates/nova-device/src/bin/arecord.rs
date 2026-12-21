//! `arecord` - drop-in capture CLI for the Nova Native image.
//!
//! Replaces the Alpine `alsa-utils` binary for Nova AI voice and keyboard
//! dictation:
//!
//!   arecord -D hw:0,0 -f S16_LE -r 16000 -c 1 -t wav -d N out.wav
//!
//! Records through the kernel ALSA uAPI (`/dev/snd/pcmC0D0c`) via
//! `nova_device::audio::Pcm`, writing a standard PCM16 WAV header (or raw
//! PCM with -t raw). Recording stops after `-d SECONDS` or on SIGTERM/SIGINT.

use std::fs::File;
use std::io::{BufWriter, Seek, SeekFrom, Write};
use std::sync::atomic::{AtomicBool, Ordering};

use nova_device::audio::Pcm;

static STOP: AtomicBool = AtomicBool::new(false);

extern "C" fn on_signal(_sig: libc::c_int) {
    STOP.store(true, Ordering::Relaxed);
}

fn usage() -> &'static str {
    "arecord 0.1.0 (Nova Native, raw ALSA uAPI)\n\
     usage: arecord [-q] [-D DEV] [-f S16_LE] [-r RATE] [-c CH] [-t wav|raw]\n\
                    [-d SECONDS] [FILE]\n\
     Records from /dev/snd/pcmC0D0c; FILE defaults to stdout.\n"
}

fn wav_header(rate: u32, channels: u16, data_len: u32) -> [u8; 44] {
    let mut h = [0u8; 44];
    let block = channels * 2;
    let byte_rate = rate * block as u32;
    h[0..4].copy_from_slice(b"RIFF");
    h[4..8].copy_from_slice(&(36u32.saturating_add(data_len)).to_le_bytes());
    h[8..12].copy_from_slice(b"WAVE");
    h[12..16].copy_from_slice(b"fmt ");
    h[16..20].copy_from_slice(&16u32.to_le_bytes());
    h[20..22].copy_from_slice(&1u16.to_le_bytes()); // PCM
    h[22..24].copy_from_slice(&channels.to_le_bytes());
    h[24..28].copy_from_slice(&rate.to_le_bytes());
    h[28..32].copy_from_slice(&byte_rate.to_le_bytes());
    h[32..34].copy_from_slice(&block.to_le_bytes());
    h[34..36].copy_from_slice(&16u16.to_le_bytes());
    h[36..40].copy_from_slice(b"data");
    h[40..44].copy_from_slice(&data_len.to_le_bytes());
    h
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("arecord {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if args.iter().any(|a| a == "-h" || a == "--help") {
        print!("{}", usage());
        return;
    }
    let mut rate = 16_000u32;
    let mut channels = 1u16;
    let mut raw = false;
    let mut secs: Option<f64> = None;
    let mut file: Option<String> = None;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "-q" | "--quiet" | "-v" | "--verbose" | "-N" | "--nonblock" => {}
            "-D" | "--device" => {
                i += 1;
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
            "-t" | "--file-type" => {
                i += 1;
                raw = args.get(i).map(|s| s == "raw").unwrap_or(false);
            }
            "-d" | "--duration" => {
                i += 1;
                secs = args.get(i).and_then(|s| s.parse().ok());
            }
            a if a.starts_with("--file-type=") => {
                raw = a.split_once('=').map(|(_, v)| v == "raw").unwrap_or(false);
            }
            a if a.starts_with("--rate=") => {
                rate = a
                    .split_once('=')
                    .and_then(|(_, v)| v.parse().ok())
                    .unwrap_or(rate);
            }
            a if a.starts_with("--channels=") => {
                channels = a
                    .split_once('=')
                    .and_then(|(_, v)| v.parse().ok())
                    .unwrap_or(channels);
            }
            a if a.starts_with("--duration=") => {
                secs = a.split_once('=').and_then(|(_, v)| v.parse().ok());
            }
            a if a.starts_with('-') => {}
            a => file = Some(a.to_string()),
        }
        i += 1;
    }
    if channels == 0 {
        channels = 1;
    }
    let frame_bytes = 2 * channels as usize;

    // Install graceful stop handlers so a pending WAV is finalized.
    // SAFETY: on_signal only stores to an AtomicBool (async-signal-safe).
    unsafe {
        let h: extern "C" fn(libc::c_int) = on_signal;
        libc::signal(libc::SIGTERM, h as usize as libc::sighandler_t);
        libc::signal(libc::SIGINT, h as usize as libc::sighandler_t);
    }

    let mut pcm = match Pcm::open_capture() {
        Ok(p) => p,
        Err(e) => {
            eprintln!("arecord: pcm: {e}");
            std::process::exit(1);
        }
    };
    if let Err(e) = pcm.set_params(rate, channels as u32) {
        eprintln!("arecord: hw params: {e}");
        std::process::exit(1);
    }
    if let Err(e) = pcm.prepare() {
        eprintln!("arecord: prepare: {e}");
        std::process::exit(1);
    }

    let path = file.unwrap_or_else(|| "-".to_string());
    let mut out: Box<dyn Write> = if path == "-" {
        Box::new(BufWriter::new(std::io::stdout()))
    } else {
        match File::create(&path) {
            Ok(f) => Box::new(BufWriter::new(f)),
            Err(e) => {
                eprintln!("arecord: {path}: {e}");
                std::process::exit(1);
            }
        }
    };
    let wav = !raw;
    if wav {
        if let Err(e) = out.write_all(&wav_header(rate, channels, 0)) {
            eprintln!("arecord: header: {e}");
            std::process::exit(1);
        }
    }

    let max_frames = secs
        .filter(|s| *s > 0.0)
        .map(|s| (s * rate as f64) as usize);
    let chunk_frames = pcm.period_frames.max(256);
    let mut buf = vec![0u8; chunk_frames * frame_bytes];
    let mut total_frames = 0usize;
    let mut data_bytes = 0u32;
    let mut failed = false;
    loop {
        if STOP.load(Ordering::Relaxed) {
            break;
        }
        if let Some(max) = max_frames {
            if total_frames >= max {
                break;
            }
        }
        let n = match pcm.read_frames(&mut buf) {
            Ok(0) => break,
            Ok(n) => n,
            Err(e) => {
                eprintln!("arecord: read: {e}");
                failed = true;
                break;
            }
        };
        let mut frames = n.min(chunk_frames);
        if let Some(max) = max_frames {
            frames = frames.min(max - total_frames);
        }
        let bytes = frames * frame_bytes;
        if let Err(e) = out.write_all(&buf[..bytes]) {
            eprintln!("arecord: write: {e}");
            failed = true;
            break;
        }
        total_frames += frames;
        data_bytes = data_bytes.saturating_add(bytes as u32);
    }
    let _ = out.flush();
    drop(out);

    if wav && path != "-" {
        if let Ok(mut f) = File::options().read(true).write(true).open(&path) {
            let mut h = wav_header(rate, channels, data_bytes);
            let _ = f.seek(SeekFrom::Start(0));
            let _ = f.write_all(&mut h);
            let _ = f.flush();
        }
    }
    let _ = pcm.drop_pcm();
    if failed {
        std::process::exit(1);
    }
}
