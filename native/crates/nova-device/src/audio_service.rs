//! OS audio service (`nova-audiod`): protocol, state and daemon loop.
//!
//! `nova-audiod` is the single owner of the violet sound card
//! (`sm6150-idp-snd-card`: LPASS/ADSP -> Bolero -> WCD9375 + TAS2563). It
//! waits for ADSP/LPASS to register the card, applies the verified WCD9375 /
//! TAS2563 mixer routes through `nova_device::audio`, and brokers PCM
//! playback/capture plus volume and route changes over a Unix socket.
//!
//! The protocol is line-based for control commands and switches to raw
//! S16_LE PCM frames after an `OPEN` reply on the same connection:
//!
//! ```text
//! PING                                    -> OK nova-audiod 0.1.0
//! STATUS                                  -> OK mock=0 card=1 playback=0 ...
//! ROUTE auto|headphone|speaker|mic|voice   -> OK <route> | ERR <code> <msg>
//! VOLUME GET                              -> OK <0..100>
//! VOLUME SET <0..100>                     -> OK <0..100>
//! OPEN playback|capture <rate> <channels> -> OK <rate> <channels>
//!                                            then raw PCM frames both ways
//! ```
//!
//! Error codes match the QEAF audio ABI (`-1` generic, `-2` permission,
//! `-3` argument, `-4` limit, `-5` state, `-6` id, `-7` I/O, `-8` again,
//! `-9` busy, `-10` not ready). Permissions are enforced by the QEAF host;
//! file permissions on `/run/nova/audio.sock` gate other local clients.

use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Write};
use std::os::fd::AsRawFd;
use std::os::unix::fs::PermissionsExt;
use std::os::unix::net::{UnixListener, UnixStream};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use crate::audio::{self, Mixer, Pcm};

pub const VERSION: &str = env!("CARGO_PKG_VERSION");
pub const DEFAULT_SOCKET: &str = "/run/nova/audio.sock";
pub const SOCKET_ENV: &str = "NOVA_AUDIO_SOCKET";
pub const BACKEND_ENV: &str = "NOVA_AUDIO_BACKEND";
pub const STATE_DIR_ENV: &str = "NV_VOLUME_STATE_DIR";
pub const ALT_STATE_DIR_ENV: &str = "NOVA_STATE_DIR";
pub const DEFAULT_STATE_DIR: &str = "/opt/state";

pub const MAX_IO: usize = 64 * 1024;
pub const RATE_MIN: u32 = 8_000;
pub const RATE_MAX: u32 = 192_000;
pub const CHANNELS_MIN: u32 = 1;
pub const CHANNELS_MAX: u32 = 8;

pub const DIR_PLAYBACK: u32 = 1;
pub const DIR_CAPTURE: u32 = 2;

pub const ROUTE_AUTO: u32 = 0;
pub const ROUTE_SPEAKER: u32 = 1;
pub const ROUTE_HEADPHONE: u32 = 2;
pub const ROUTE_MIC: u32 = 3;
pub const ROUTE_VOICE: u32 = 4;

pub const ERR_GENERIC: i32 = -1;
pub const ERR_PERM: i32 = -2;
pub const ERR_ARG: i32 = -3;
pub const ERR_LIMIT: i32 = -4;
pub const ERR_STATE: i32 = -5;
pub const ERR_ID: i32 = -6;
pub const ERR_IO: i32 = -7;
pub const ERR_AGAIN: i32 = -8;
pub const ERR_BUSY: i32 = -9;
pub const ERR_NOT_READY: i32 = -10;

/// Runtime configuration for the daemon (also parsed from CLI arguments).
#[derive(Debug, Clone)]
pub struct ServerConfig {
    pub socket: PathBuf,
    pub state_dir: PathBuf,
    pub mock: bool,
    pub wait_secs: u64,
}

impl ServerConfig {
    pub fn from_env() -> Self {
        let socket = std::env::var(SOCKET_ENV)
            .ok()
            .filter(|s| !s.trim().is_empty())
            .map(PathBuf::from)
            .unwrap_or_else(|| PathBuf::from(DEFAULT_SOCKET));
        let mock = std::env::var(BACKEND_ENV)
            .map(|v| matches!(v.trim(), "mock" | "null" | "fake"))
            .unwrap_or(false);
        ServerConfig {
            socket,
            state_dir: state_dir_from_env(),
            mock,
            wait_secs: 90,
        }
    }

    /// Parses `[--socket PATH] [--state-dir DIR] [--mock] [--wait SECS]`.
    /// Returns `None` for --help/--version after printing the text.
    pub fn parse(args: &[String]) -> Result<Option<Self>, String> {
        let mut cfg = Self::from_env();
        let mut i = 0;
        while i < args.len() {
            match args[i].as_str() {
                "--help" | "-h" => {
                    print!("{}", usage());
                    return Ok(None);
                }
                "--version" | "-V" => {
                    println!("nova-audiod {VERSION}");
                    return Ok(None);
                }
                "--mock" => cfg.mock = true,
                "--socket" => {
                    i += 1;
                    let v = args.get(i).ok_or("--socket needs a path")?;
                    cfg.socket = PathBuf::from(v);
                }
                "--state-dir" => {
                    i += 1;
                    let v = args.get(i).ok_or("--state-dir needs a path")?;
                    cfg.state_dir = PathBuf::from(v);
                }
                "--wait" => {
                    i += 1;
                    let v = args.get(i).ok_or("--wait needs seconds")?;
                    cfg.wait_secs = v.parse().map_err(|_| format!("bad --wait value {v}"))?;
                }
                other => return Err(format!("unknown argument {other}")),
            }
            i += 1;
        }
        Ok(Some(cfg))
    }
}

pub fn usage() -> &'static str {
    "nova-audiod 0.1.0 - OS audio service for WCD9375/LPASS/TAS2563\n\
     usage: nova-audiod [--socket PATH] [--state-dir DIR] [--mock]\n\
                        [--wait SECS] [--version]\n\
     env: NOVA_AUDIO_SOCKET, NOVA_AUDIO_BACKEND=mock, NV_VOLUME_STATE_DIR\n"
}

/// State directory used by the central volume state (`volume_state`).
pub fn state_dir_from_env() -> PathBuf {
    for key in [STATE_DIR_ENV, ALT_STATE_DIR_ENV] {
        if let Ok(v) = std::env::var(key) {
            if !v.trim().is_empty() {
                return PathBuf::from(v);
            }
        }
    }
    PathBuf::from(DEFAULT_STATE_DIR)
}

pub fn route_name(route: u32) -> Option<&'static str> {
    match route {
        ROUTE_AUTO => Some("auto"),
        ROUTE_SPEAKER => Some("speaker"),
        ROUTE_HEADPHONE => Some("headphone"),
        ROUTE_MIC => Some("mic"),
        ROUTE_VOICE => Some("voice"),
        _ => None,
    }
}

pub fn parse_route(name: &str) -> Option<u32> {
    match name {
        "auto" => Some(ROUTE_AUTO),
        "speaker" => Some(ROUTE_SPEAKER),
        "headphone" => Some(ROUTE_HEADPHONE),
        "mic" => Some(ROUTE_MIC),
        "voice" => Some(ROUTE_VOICE),
        _ => None,
    }
}

/* ---------- central volume state ---------- */

/// Reads the effective media state `(level, muted)` from `volume_state`,
/// falling back to the legacy `volume` file and then 50%.
pub fn read_volume_state(state_dir: &Path) -> (u32, bool) {
    let mut level: Option<u32> = None;
    let mut muted = false;
    if let Ok(text) = fs::read_to_string(state_dir.join("volume_state")) {
        for line in text.lines() {
            let Some((k, v)) = line.split_once('=') else { continue };
            let v = v.trim();
            match k.trim() {
                "media" => level = v.parse::<i32>().ok().map(|x| x.clamp(0, 100) as u32),
                "muted" => muted = v.parse::<i32>().map(|x| x != 0).unwrap_or(false),
                _ => {}
            }
        }
    }
    let level = level
        .or_else(|| {
            fs::read_to_string(state_dir.join("volume"))
                .ok()
                .and_then(|s| s.trim().parse::<i32>().ok())
                .map(|x| x.clamp(0, 100) as u32)
        })
        .unwrap_or(50);
    (level, muted)
}

pub fn effective_volume(state_dir: &Path) -> u32 {
    let (level, muted) = read_volume_state(state_dir);
    if muted {
        0
    } else {
        level
    }
}

fn parse_state_lines(text: &str) -> Vec<(String, String)> {
    let mut out = Vec::new();
    for line in text.lines() {
        if let Some((k, v)) = line.split_once('=') {
            let k = k.trim();
            if !k.is_empty() {
                out.push((k.to_string(), v.trim().to_string()));
            }
        }
    }
    out
}

fn state_get(lines: &[(String, String)], key: &str) -> Option<String> {
    lines
        .iter()
        .rev()
        .find(|(k, _)| k == key)
        .map(|(_, v)| v.clone())
}

fn state_set(lines: &mut Vec<(String, String)>, key: &str, value: String) {
    let mut found = false;
    lines.retain_mut(|(k, v)| {
        if k == key {
            if found {
                return false;
            }
            *v = value.clone();
            found = true;
        }
        true
    });
    if !found {
        lines.push((key.to_string(), value));
    }
}

fn lock_file(path: &Path) -> io::Result<File> {
    let f = OpenOptions::new()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .open(path)?;
    loop {
        // SAFETY: valid open file descriptor; LOCK_EX takes no pointer.
        let rc = unsafe { libc::flock(f.as_raw_fd(), libc::LOCK_EX) };
        if rc == 0 {
            return Ok(f);
        }
        let e = io::Error::last_os_error();
        if e.kind() != io::ErrorKind::Interrupted {
            return Err(e);
        }
    }
}

/// Updates the central Media level in `volume_state` atomically under the
/// same `volume.lock` used by `nova-volume.c`, preserving the other streams,
/// selection and DND fields. Returns the clamped level.
pub fn set_media_volume(state_dir: &Path, level: i32) -> io::Result<u32> {
    let level = level.clamp(0, 100) as u32;
    fs::create_dir_all(state_dir)?;
    let _lock = lock_file(&state_dir.join("volume.lock"))?;
    let state_path = state_dir.join("volume_state");
    let old = fs::read_to_string(&state_path).unwrap_or_default();
    let mut lines = parse_state_lines(&old);
    let legacy_media = fs::read_to_string(state_dir.join("volume"))
        .ok()
        .and_then(|s| s.trim().parse::<i32>().ok())
        .map(|x| x.clamp(0, 100) as u32)
        .unwrap_or(50);
    let media_default = state_get(&lines, "media")
        .and_then(|v| v.parse::<i32>().ok())
        .map(|x| x.clamp(0, 100) as u32)
        .unwrap_or(legacy_media);
    for (key, default) in [
        ("seq", "0".to_string()),
        ("media", media_default.to_string()),
        ("ring", "50".to_string()),
        ("alarm", "50".to_string()),
        ("call", media_default.to_string()),
        ("selected", "0".to_string()),
        ("muted", "0".to_string()),
        ("dnd", "0".to_string()),
    ] {
        if state_get(&lines, key).is_none() {
            lines.push((key.to_string(), default));
        }
    }
    let seq = state_get(&lines, "seq")
        .and_then(|v| v.parse::<u64>().ok())
        .unwrap_or(0)
        .saturating_add(1);
    state_set(&mut lines, "seq", seq.to_string());
    state_set(&mut lines, "media", level.to_string());
    if level > 0 {
        state_set(&mut lines, "muted", "0".to_string());
    }
    // Keep the canonical keys first for nova-volume.c and old helpers.
    let mut ordered: Vec<(String, String)> = Vec::new();
    for key in ["seq", "media", "ring", "alarm", "call", "selected", "muted", "dnd"] {
        if let Some(v) = state_get(&lines, key) {
            ordered.push((key.to_string(), v));
        }
    }
    for (k, v) in &lines {
        if !ordered.iter().any(|(ok, _)| ok == k) {
            ordered.push((k.clone(), v.clone()));
        }
    }
    let mut text = String::new();
    for (k, v) in &ordered {
        text.push_str(k);
        text.push('=');
        text.push_str(v);
        text.push('\n');
    }
    let tmp = state_dir.join(format!(".volume_state.tmp.{}", std::process::id()));
    fs::write(&tmp, text.as_bytes())?;
    fs::rename(&tmp, &state_path)?;
    // Legacy per-stream mirror read by native `aplay`/old helpers.
    let legacy_tmp = state_dir.join(format!(".volume.tmp.{}", std::process::id()));
    fs::write(&legacy_tmp, format!("{level}\n").as_bytes())?;
    fs::rename(&legacy_tmp, state_dir.join("volume"))?;
    Ok(level)
}

/* ---------- shared daemon state ---------- */

struct DeviceState {
    mixer: Option<Mixer>,
    playback_routed: bool,
    capture_routed: bool,
}

struct Shared {
    config: ServerConfig,
    playback_busy: AtomicBool,
    capture_busy: AtomicBool,
    ready: Mutex<bool>,
    ready_cv: Condvar,
    device: Mutex<DeviceState>,
    route_label: Mutex<String>,
    volume_cache: Mutex<Option<(Instant, u32)>>,
}

impl Shared {
    fn new(config: ServerConfig) -> Arc<Self> {
        let mock = config.mock;
        Arc::new(Shared {
            config,
            playback_busy: AtomicBool::new(false),
            capture_busy: AtomicBool::new(false),
            ready: Mutex::new(mock),
            ready_cv: Condvar::new(),
            device: Mutex::new(DeviceState {
                mixer: None,
                playback_routed: mock,
                capture_routed: mock,
            }),
            route_label: Mutex::new("auto".to_string()),
            volume_cache: Mutex::new(None),
        })
    }

    fn is_ready(&self) -> bool {
        *self.ready.lock().unwrap()
    }

    fn wait_ready(&self, timeout: Duration) -> bool {
        let mut ready = self.ready.lock().unwrap();
        if *ready {
            return true;
        }
        let deadline = Instant::now() + timeout;
        loop {
            let now = Instant::now();
            if now >= deadline {
                return *ready;
            }
            let (guard, _) = self.ready_cv.wait_timeout(ready, deadline - now).unwrap();
            ready = guard;
            if *ready {
                return true;
            }
        }
    }

    fn mark_ready(&self) {
        let mut ready = self.ready.lock().unwrap();
        *ready = true;
        self.ready_cv.notify_all();
    }

    fn cached_volume(&self) -> u32 {
        let mut cache = self.volume_cache.lock().unwrap();
        if let Some((at, v)) = *cache {
            if at.elapsed() < Duration::from_millis(150) {
                return v;
            }
        }
        let v = effective_volume(&self.config.state_dir);
        *cache = Some((Instant::now(), v));
        v
    }

    fn invalidate_volume(&self) {
        *self.volume_cache.lock().unwrap() = None;
    }

    fn status_line(&self) -> String {
        let card = if self.config.mock {
            0
        } else if self.is_ready() {
            1
        } else {
            0
        };
        let (level, muted) = read_volume_state(&self.config.state_dir);
        let effective = if muted { 0 } else { level };
        let route = self.route_label.lock().unwrap().clone();
        format!(
            "mock={} card={} playback={} capture={} route={} volume={} muted={}",
            self.config.mock as u8,
            card,
            self.playback_busy.load(Ordering::Acquire) as u8,
            self.capture_busy.load(Ordering::Acquire) as u8,
            route,
            effective,
            muted as u8
        )
    }
}

struct BusyGuard<'a>(&'a AtomicBool);

impl Drop for BusyGuard<'_> {
    fn drop(&mut self) {
        self.0.store(false, Ordering::Release);
    }
}

fn acquire_busy(flag: &AtomicBool) -> Option<BusyGuard<'_>> {
    flag.compare_exchange(false, true, Ordering::AcqRel, Ordering::Acquire)
        .ok()
        .map(|_| BusyGuard(flag))
}

/* ---------- routing ---------- */

fn apply_route_locked(shared: &Shared, route: u32) -> Result<(), i32> {
    let label = route_name(route).ok_or(ERR_ARG)?;
    if shared.config.mock {
        *shared.route_label.lock().unwrap() = label.to_string();
        return Ok(());
    }
    if !shared.wait_ready(Duration::from_secs(5)) {
        return Err(ERR_NOT_READY);
    }
    let mut dev = shared.device.lock().unwrap();
    let Some(mixer) = dev.mixer.as_ref() else {
        return Err(ERR_NOT_READY);
    };
    let mut warnings = Vec::new();
    match route {
        ROUTE_AUTO | ROUTE_HEADPHONE => {
            warnings.extend(audio::route_headphone(mixer));
            if route == ROUTE_AUTO {
                warnings.extend(audio::route_speaker(mixer, 0));
            }
            dev.playback_routed = true;
        }
        ROUTE_SPEAKER => {
            warnings.extend(audio::route_speaker(mixer, 0));
            dev.playback_routed = true;
        }
        ROUTE_MIC => {
            warnings.extend(audio::route_mic(mixer, 8, 84));
            dev.capture_routed = true;
        }
        ROUTE_VOICE => {
            warnings.extend(audio::route_speaker(mixer, 0));
            warnings.extend(audio::route_mic(mixer, 8, 84));
            dev.playback_routed = true;
            dev.capture_routed = true;
        }
        _ => return Err(ERR_ARG),
    }
    for w in &warnings {
        eprintln!("nova-audiod: route {label}: warning: {w}");
    }
    *shared.route_label.lock().unwrap() = label.to_string();
    Ok(())
}

fn ensure_playback_route(shared: &Shared) -> Result<(), i32> {
    if shared.config.mock {
        return Ok(());
    }
    let mut dev = shared.device.lock().unwrap();
    if dev.playback_routed {
        return Ok(());
    }
    let Some(mixer) = dev.mixer.as_ref() else {
        return Err(ERR_NOT_READY);
    };
    let mut warnings = audio::route_headphone(mixer);
    warnings.extend(audio::route_speaker(mixer, 0));
    for w in &warnings {
        eprintln!("nova-audiod: playback route: warning: {w}");
    }
    dev.playback_routed = true;
    Ok(())
}

fn ensure_capture_route(shared: &Shared) -> Result<(), i32> {
    if shared.config.mock {
        return Ok(());
    }
    let mut dev = shared.device.lock().unwrap();
    if dev.capture_routed {
        return Ok(());
    }
    let Some(mixer) = dev.mixer.as_ref() else {
        return Err(ERR_NOT_READY);
    };
    let warnings = audio::route_mic(mixer, 8, 84);
    for w in &warnings {
        eprintln!("nova-audiod: capture route: warning: {w}");
    }
    dev.capture_routed = true;
    Ok(())
}

fn init_alsa_device(shared: Arc<Shared>) {
    if !audio::wait_sound_card(shared.config.wait_secs) {
        eprintln!("nova-audiod: sm6150 sound card not found");
        return;
    }
    let mixer = match Mixer::open_default() {
        Ok(m) => m,
        Err(e) => {
            eprintln!("nova-audiod: mixer: {e}");
            return;
        }
    };
    let mut warnings = audio::route_headphone(&mixer);
    warnings.extend(audio::route_speaker(&mixer, 0));
    for w in &warnings {
        eprintln!("nova-audiod: boot route: warning: {w}");
    }
    let mut dev = shared.device.lock().unwrap();
    dev.mixer = Some(mixer);
    dev.playback_routed = true;
    *shared.route_label.lock().unwrap() = "auto".to_string();
    drop(dev);
    shared.mark_ready();
    eprintln!("nova-audiod: sm6150 card ready (WCD9375/TAS2563 routes applied)");
}

/* ---------- PCM scaling ---------- */

fn scale_s16(buf: &mut [u8], gain: u32) {
    if gain >= 100 {
        return;
    }
    if gain == 0 {
        buf.fill(0);
        return;
    }
    for s in buf.chunks_exact_mut(2) {
        let v = i16::from_le_bytes([s[0], s[1]]) as i32;
        let scaled = (v * gain as i32 / 100).clamp(i16::MIN as i32, i16::MAX as i32);
        s.copy_from_slice(&(scaled as i16).to_le_bytes());
    }
}

/* ---------- protocol I/O ---------- */

fn read_line_limited(stream: &mut UnixStream, max: usize) -> io::Result<Option<String>> {
    let mut out = Vec::new();
    let mut byte = [0u8; 1];
    loop {
        match stream.read(&mut byte) {
            Ok(0) => {
                if out.is_empty() {
                    return Ok(None);
                }
                break;
            }
            Ok(_) => {
                if byte[0] == b'\n' {
                    break;
                }
                if byte[0] != b'\r' {
                    if out.len() >= max {
                        return Err(io::Error::new(
                            io::ErrorKind::InvalidData,
                            "line too long",
                        ));
                    }
                    out.push(byte[0]);
                }
            }
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Err(e) => {
                if out.is_empty() {
                    return Err(e);
                }
                break;
            }
        }
    }
    Ok(Some(String::from_utf8_lossy(&out).trim().to_string()))
}

fn write_reply(stream: &mut UnixStream, result: Result<String, (i32, &str)>) -> io::Result<()> {
    match result {
        Ok(msg) => {
            if msg.is_empty() {
                stream.write_all(b"OK\n")
            } else {
                stream.write_all(format!("OK {msg}\n").as_bytes())
            }
        }
        Err((code, msg)) => stream.write_all(format!("ERR {code} {msg}\n").as_bytes()),
    }
}

/* ---------- stream handlers ---------- */

fn handle_playback(mut stream: UnixStream, shared: Arc<Shared>, rate: u32, channels: u32) {
    let Some(_busy) = acquire_busy(&shared.playback_busy) else {
        let _ = write_reply(&mut stream, Err((ERR_BUSY, "playback busy")));
        return;
    };
    if !shared.config.mock && !shared.wait_ready(Duration::from_secs(5)) {
        let _ = write_reply(&mut stream, Err((ERR_NOT_READY, "sound card not ready")));
        return;
    }
    if let Err(code) = ensure_playback_route(&shared) {
        let _ = write_reply(&mut stream, Err((code, "playback route")));
        return;
    }
    let _ = stream.set_read_timeout(None);
    let _ = stream.set_write_timeout(None);
    let frame_bytes = 2usize * channels as usize;

    if shared.config.mock {
        if write_reply(&mut stream, Ok(format!("{rate} {channels}"))).is_err() {
            return;
        }
        let mut buf = vec![0u8; 16 * 1024];
        loop {
            match stream.read(&mut buf) {
                Ok(0) => break,
                Ok(_) => {}
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(_) => break,
            }
        }
        return;
    }

    let mut pcm = match Pcm::open_playback() {
        Ok(p) => p,
        Err(e) => {
            eprintln!("nova-audiod: playback open: {e}");
            let _ = write_reply(&mut stream, Err((ERR_IO, "cannot open playback")));
            return;
        }
    };
    if let Err(e) = pcm.set_params(rate, channels) {
        eprintln!("nova-audiod: playback hw params {rate}/{channels}: {e}");
        let _ = write_reply(&mut stream, Err((ERR_ARG, "unsupported pcm format")));
        return;
    }
    if let Err(e) = pcm.prepare() {
        eprintln!("nova-audiod: playback prepare: {e}");
        let _ = write_reply(&mut stream, Err((ERR_IO, "prepare failed")));
        return;
    }
    if write_reply(&mut stream, Ok(format!("{rate} {channels}"))).is_err() {
        let _ = pcm.drop_pcm();
        return;
    }

    let chunk_frames = pcm.period_frames.max(256);
    let chunk_bytes = chunk_frames * frame_bytes;
    let mut buf = vec![0u8; chunk_bytes];
    let mut io_failed = false;
    loop {
        let mut got = 0usize;
        while got < chunk_bytes {
            match stream.read(&mut buf[got..]) {
                Ok(0) => break,
                Ok(n) => got += n,
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(_) => {
                    io_failed = true;
                    break;
                }
            }
        }
        let frames = got / frame_bytes;
        if frames == 0 {
            break;
        }
        let gain = shared.cached_volume();
        scale_s16(&mut buf[..frames * frame_bytes], gain);
        let mut off_frames = 0usize;
        while off_frames < frames {
            let start = off_frames * frame_bytes;
            let slice = &mut buf[start..frames * frame_bytes];
            match pcm.write_frames(slice) {
                Ok(0) => break,
                Ok(n) => off_frames += n,
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(e) => {
                    eprintln!("nova-audiod: playback write: {e}");
                    io_failed = true;
                    break;
                }
            }
        }
        if io_failed || got < chunk_bytes {
            break;
        }
    }
    if io_failed {
        let _ = pcm.drop_pcm();
    } else {
        let _ = pcm.drain();
    }
}

fn handle_capture(mut stream: UnixStream, shared: Arc<Shared>, rate: u32, channels: u32) {
    let Some(_busy) = acquire_busy(&shared.capture_busy) else {
        let _ = write_reply(&mut stream, Err((ERR_BUSY, "capture busy")));
        return;
    };
    if !shared.config.mock && !shared.wait_ready(Duration::from_secs(5)) {
        let _ = write_reply(&mut stream, Err((ERR_NOT_READY, "sound card not ready")));
        return;
    }
    if let Err(code) = ensure_capture_route(&shared) {
        let _ = write_reply(&mut stream, Err((code, "capture route")));
        return;
    }
    let _ = stream.set_read_timeout(None);
    let _ = stream.set_write_timeout(None);
    let frame_bytes = 2usize * channels as usize;

    if shared.config.mock {
        if write_reply(&mut stream, Ok(format!("{rate} {channels}"))).is_err() {
            return;
        }
        let zeros = [0u8; 4096];
        loop {
            if stream.write_all(&zeros).is_err() {
                break;
            }
            thread::sleep(Duration::from_millis(1));
        }
        return;
    }

    let mut pcm = match Pcm::open_capture() {
        Ok(p) => p,
        Err(e) => {
            eprintln!("nova-audiod: capture open: {e}");
            let _ = write_reply(&mut stream, Err((ERR_IO, "cannot open capture")));
            return;
        }
    };
    if let Err(e) = pcm.set_params(rate, channels) {
        eprintln!("nova-audiod: capture hw params {rate}/{channels}: {e}");
        let _ = write_reply(&mut stream, Err((ERR_ARG, "unsupported pcm format")));
        return;
    }
    if let Err(e) = pcm.prepare() {
        eprintln!("nova-audiod: capture prepare: {e}");
        let _ = write_reply(&mut stream, Err((ERR_IO, "prepare failed")));
        return;
    }
    if write_reply(&mut stream, Ok(format!("{rate} {channels}"))).is_err() {
        let _ = pcm.drop_pcm();
        return;
    }

    let chunk_frames = pcm.period_frames.max(256);
    let mut buf = vec![0u8; chunk_frames * frame_bytes];
    loop {
        let n = match pcm.read_frames(&mut buf) {
            Ok(0) => break,
            Ok(n) => n.min(chunk_frames),
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Err(e) => {
                eprintln!("nova-audiod: capture read: {e}");
                break;
            }
        };
        if stream.write_all(&buf[..n * frame_bytes]).is_err() {
            break;
        }
    }
    let _ = pcm.drop_pcm();
}

/* ---------- control handler ---------- */

fn handle_client(mut stream: UnixStream, shared: Arc<Shared>) {
    let _ = stream.set_read_timeout(Some(Duration::from_secs(3)));
    let _ = stream.set_write_timeout(Some(Duration::from_secs(5)));
    let line = match read_line_limited(&mut stream, 256) {
        Ok(Some(line)) if !line.is_empty() => line,
        _ => return,
    };
    let mut words = line.split_whitespace();
    let cmd = words.next().unwrap_or("");
    let result: Result<String, (i32, &str)> = match cmd {
        "PING" => Ok(format!("nova-audiod {VERSION}")),
        "STATUS" => Ok(shared.status_line()),
        "ROUTE" => match words.next().and_then(parse_route) {
            Some(route) => match apply_route_locked(&shared, route) {
                Ok(()) => Ok(route_name(route).unwrap_or("auto").to_string()),
                Err(code) => Err((code, "route failed")),
            },
            None => Err((ERR_ARG, "usage: ROUTE auto|headphone|speaker|mic|voice")),
        },
        "VOLUME" => match words.next() {
            Some("GET") => {
                let v = effective_volume(&shared.config.state_dir);
                Ok(v.to_string())
            }
            Some("SET") => match words.next().and_then(|v| v.parse::<i32>().ok()) {
                Some(level) if (0..=100).contains(&level) => {
                    match set_media_volume(&shared.config.state_dir, level) {
                        Ok(v) => {
                            shared.invalidate_volume();
                            Ok(v.to_string())
                        }
                        Err(e) => {
                            eprintln!("nova-audiod: volume state: {e}");
                            Err((ERR_IO, "volume state write failed"))
                        }
                    }
                }
                _ => Err((ERR_ARG, "VOLUME SET needs 0..100")),
            },
            _ => Err((ERR_ARG, "usage: VOLUME GET|SET <level>")),
        },
        "OPEN" => {
            let direction = words.next().unwrap_or("");
            let rate = words.next().and_then(|v| v.parse::<u32>().ok());
            let channels = words.next().and_then(|v| v.parse::<u32>().ok());
            let (rate, channels) = match (rate, channels) {
                (Some(r), Some(c))
                    if (RATE_MIN..=RATE_MAX).contains(&r)
                        && (CHANNELS_MIN..=CHANNELS_MAX).contains(&c) =>
                {
                    (r, c)
                }
                _ => {
                    let _ = write_reply(&mut stream, Err((ERR_ARG, "bad OPEN arguments")));
                    return;
                }
            };
            match direction {
                "playback" => handle_playback(stream, shared, rate, channels),
                "capture" => handle_capture(stream, shared, rate, channels),
                _ => {
                    let _ = write_reply(&mut stream, Err((ERR_ARG, "bad stream direction")));
                }
            }
            return;
        }
        _ => Err((ERR_ARG, "unknown command")),
    };
    let _ = write_reply(&mut stream, result);
}

/* ---------- server loop ---------- */

/// Runs the daemon until `shutdown` becomes true. Binds `config.socket`
/// immediately; in ALSA mode the background init thread waits for the sound
/// card and applies routes without blocking control queries.
pub fn run_server(config: ServerConfig, shutdown: Arc<AtomicBool>) -> io::Result<()> {
    if let Some(parent) = config.socket.parent() {
        fs::create_dir_all(parent)?;
    }
    let _ = fs::remove_file(&config.socket);
    let listener = UnixListener::bind(&config.socket)?;
    let _ = fs::set_permissions(&config.socket, fs::Permissions::from_mode(0o666));
    listener.set_nonblocking(true)?;

    let shared = Shared::new(config.clone());
    if !config.mock {
        let init_shared = shared.clone();
        thread::spawn(move || init_alsa_device(init_shared));
    }
    eprintln!(
        "nova-audiod: listening on {} ({})",
        config.socket.display(),
        if config.mock { "mock" } else { "alsa WCD9375/LPASS" }
    );
    while !shutdown.load(Ordering::Acquire) {
        match listener.accept() {
            Ok((stream, _)) => {
                let shared = shared.clone();
                thread::spawn(move || handle_client(stream, shared));
            }
            Err(e) if e.kind() == io::ErrorKind::WouldBlock => {
                thread::sleep(Duration::from_millis(20));
            }
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Err(e) => {
                eprintln!("nova-audiod: accept: {e}");
                thread::sleep(Duration::from_millis(100));
            }
        }
    }
    let _ = fs::remove_file(&config.socket);
    Ok(())
}

/* ---------- client helpers (tests / Rust tools) ---------- */

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Reply {
    Ok(String),
    Err(i32, String),
}

/// Sends one control command and parses the `OK`/`ERR` reply line.
pub fn request(socket: &Path, command: &str) -> io::Result<Reply> {
    let mut stream = UnixStream::connect(socket)?;
    stream.set_read_timeout(Some(Duration::from_secs(10)))?;
    stream.set_write_timeout(Some(Duration::from_secs(5)))?;
    stream.write_all(command.as_bytes())?;
    stream.write_all(b"\n")?;
    let line = read_line_limited(&mut stream, 512)?
        .ok_or_else(|| io::Error::new(io::ErrorKind::UnexpectedEof, "no reply"))?;
    let mut parts = line.splitn(3, ' ');
    match parts.next() {
        Some("OK") => Ok(Reply::Ok(parts.collect::<Vec<_>>().join(" "))),
        Some("ERR") => {
            let code = parts
                .next()
                .and_then(|s| s.parse::<i32>().ok())
                .unwrap_or(ERR_GENERIC);
            let msg = parts.next().unwrap_or("").to_string();
            Ok(Reply::Err(code, msg))
        }
        _ => Err(io::Error::new(io::ErrorKind::InvalidData, "malformed reply")),
    }
}

/// Opens a PCM stream, returning the connection after the server accepted
/// `OPEN` (the caller can immediately send/receive raw S16_LE frames).
pub fn open_stream(
    socket: &Path,
    direction: &str,
    rate: u32,
    channels: u32,
) -> io::Result<UnixStream> {
    let mut stream = UnixStream::connect(socket)?;
    stream.set_read_timeout(Some(Duration::from_secs(10)))?;
    stream.write_all(format!("OPEN {direction} {rate} {channels}\n").as_bytes())?;
    let line = read_line_limited(&mut stream, 512)?
        .ok_or_else(|| io::Error::new(io::ErrorKind::UnexpectedEof, "no open reply"))?;
    if line.starts_with("OK") {
        stream.set_read_timeout(None)?;
        Ok(stream)
    } else {
        Err(io::Error::new(io::ErrorKind::ConnectionRefused, line))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    static NEXT_ID: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(1);

    fn temp_dir(tag: &str) -> PathBuf {
        let id = NEXT_ID.fetch_add(1, Ordering::Relaxed);
        let dir = std::env::temp_dir().join(format!(
            "nova-audiod-{tag}-{}-{id}",
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn start_mock(tag: &str) -> (ServerConfig, Arc<AtomicBool>, PathBuf) {
        let dir = temp_dir(tag);
        let cfg = ServerConfig {
            socket: dir.join("audio.sock"),
            state_dir: dir.join("state"),
            mock: true,
            wait_secs: 1,
        };
        let shutdown = Arc::new(AtomicBool::new(false));
        let socket = cfg.socket.clone();
        let stop = shutdown.clone();
        let server_cfg = cfg.clone();
        thread::spawn(move || {
            let _ = run_server(server_cfg, stop);
        });
        let deadline = Instant::now() + Duration::from_secs(3);
        while !socket.exists() && Instant::now() < deadline {
            thread::sleep(Duration::from_millis(10));
        }
        assert!(socket.exists(), "mock server did not bind");
        (cfg, shutdown, dir)
    }

    #[test]
    fn media_volume_state_preserves_fields_and_is_atomic() {
        let dir = temp_dir("vol");
        fs::write(
            dir.join("volume_state"),
            "seq=4\nmedia=30\nring=40\nalarm=70\ncall=25\nselected=1\nmuted=1\ndnd=1\nextra=keep\n",
        )
        .unwrap();
        let level = set_media_volume(&dir, 62).unwrap();
        assert_eq!(level, 62);
        let text = fs::read_to_string(dir.join("volume_state")).unwrap();
        assert!(text.contains("seq=5\n"));
        assert!(text.contains("media=62\n"));
        assert!(text.contains("ring=40\n"));
        assert!(text.contains("selected=1\n"));
        assert!(text.contains("dnd=1\n"));
        assert!(text.contains("muted=0\n"));
        assert!(text.contains("extra=keep\n"));
        assert_eq!(fs::read_to_string(dir.join("volume")).unwrap(), "62\n");
        assert_eq!(read_volume_state(&dir), (62, false));
        // Clamp and explicit zero does not unmute other fields.
        assert_eq!(set_media_volume(&dir, 250).unwrap(), 100);
        assert_eq!(set_media_volume(&dir, -3).unwrap(), 0);
        assert_eq!(effective_volume(&dir), 0);
    }

    #[test]
    fn mock_server_control_and_streams() {
        let (cfg, shutdown, dir) = start_mock("mock");
        let sock = cfg.socket.as_path();
        assert!(matches!(request(sock, "PING").unwrap(), Reply::Ok(ref s) if s.starts_with("nova-audiod")));
        let status = match request(sock, "STATUS").unwrap() {
            Reply::Ok(s) => s,
            other => panic!("unexpected {other:?}"),
        };
        assert!(status.contains("mock=1"));
        assert!(status.contains("route=auto"));
        assert_eq!(request(sock, "ROUTE speaker").unwrap(), Reply::Ok("speaker".into()));
        assert_eq!(request(sock, "ROUTE nope").unwrap().unwrap_err_code(), ERR_ARG);
        assert_eq!(request(sock, "VOLUME SET 61").unwrap(), Reply::Ok("61".into()));
        assert_eq!(request(sock, "VOLUME GET").unwrap(), Reply::Ok("61".into()));
        assert!(effective_volume(&cfg.state_dir) == 61);

        // Playback stream accepts PCM; a second playback is refused as busy.
        let mut pcm = open_stream(sock, "playback", 48_000, 2).unwrap();
        let second = request(sock, "OPEN playback 48000 2").unwrap();
        assert_eq!(second, Reply::Err(ERR_BUSY, "playback busy".into()));
        pcm.write_all(&vec![0x11u8; 4096]).unwrap();
        pcm.shutdown(std::net::Shutdown::Both).unwrap();
        drop(pcm);
        // Wait for the server thread to notice EOF and release the slot.
        let deadline = Instant::now() + Duration::from_secs(2);
        let mut reopened = false;
        while Instant::now() < deadline {
            if let Ok(stream) = open_stream(sock, "playback", 48_000, 2) {
                drop(stream);
                reopened = true;
                break;
            }
            thread::sleep(Duration::from_millis(10));
        }
        assert!(reopened, "playback busy flag was not released");

        // Capture stream produces S16_LE silence.
        let mut cap = open_stream(sock, "capture", 16_000, 1).unwrap();
        let mut buf = [0xFFu8; 64];
        cap.read_exact(&mut buf).unwrap();
        assert!(buf.iter().all(|b| *b == 0));
        drop(cap);

        shutdown.store(true, Ordering::Release);
        thread::sleep(Duration::from_millis(80));
        assert!(!cfg.socket.exists());
        let _ = fs::remove_dir_all(&dir);
    }

    trait ReplyExt {
        fn unwrap_err_code(self) -> i32;
    }
    impl ReplyExt for Reply {
        fn unwrap_err_code(self) -> i32 {
            match self {
                Reply::Err(code, _) => code,
                other => panic!("expected error, got {other:?}"),
            }
        }
    }
}
