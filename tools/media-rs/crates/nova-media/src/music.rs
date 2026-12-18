//! Local-audio playback library (port of the C `nova-music-player`
//! library semantics): mpg123 remote mode for MP3, aplay PCM streaming
//! for WAV. UI-independent; the caller polls once per frame.

use std::fs::File;
use std::io::{BufRead, BufReader, Read, Seek, SeekFrom, Write};
use std::os::unix::process::CommandExt;
use std::process::{Child, ChildStdin, ChildStdout, Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicI32, Ordering};
use std::sync::mpsc::{channel, Receiver, Sender};
use std::sync::{Arc, Mutex};
use std::time::Duration;

extern "C" {
    fn kill(pid: i32, sig: i32) -> i32;
    fn setsid() -> i32;
}

const SIGSTOP: i32 = 19;
const SIGCONT: i32 = 18;
const SIGTERM: i32 = 15;
const SIGKILL: i32 = 9;

fn media_pcm_device() -> String {
    std::env::var("NOVA_MEDIA_PCM").unwrap_or_else(|_| "mediaplay".to_string())
}

#[derive(Clone, Copy, PartialEq)]
pub enum MusicState {
    Stopped,
    Playing,
    Paused,
}

#[derive(Clone, Copy, PartialEq)]
pub enum Repeat {
    Off,
    All,
    One,
}

enum Engine {
    Mp3 {
        child: Child,
        stdin: ChildStdin,
    },
    Wav {
        child: Child,
        pid: i32,
        stop: Arc<AtomicBool>,
    },
}

#[derive(Clone)]
enum Event {
    Mp3Pos(i64, i64),
    Mp3State(MusicState),
    Mp3Eof,
    Mp3Error(String),
    WavPos(i64),
    WavEof,
}

struct Inner {
    engine: Option<Engine>,
    rx: Option<Receiver<Event>>,
    paths: Vec<String>,
    index: i32,
    state: MusicState,
    pos_ms: i64,
    dur_ms: i64,
    volume: i32,
    repeat: Repeat,
    error: String,
    eof: bool,
    user_stop: bool,
    wav_rate: i32,
    wav_align: i32,
    vol_flag: Arc<AtomicI32>,
}

pub struct MusicPlayer {
    inner: Arc<Mutex<Inner>>,
}

fn write_all(w: &mut impl Write, buf: &[u8]) -> bool {
    w.write_all(buf).is_ok()
}

fn wait_child(child: &mut Child, force: bool) {
    let pid = child.id() as i32;
    unsafe {
        kill(pid, if force { SIGKILL } else { SIGTERM });
    }
    let deadline = std::time::Instant::now() + Duration::from_millis(300);
    loop {
        match child.try_wait() {
            Ok(Some(_)) | Err(_) => break,
            Ok(None) => {
                if std::time::Instant::now() >= deadline {
                    unsafe {
                        kill(pid, SIGKILL);
                    }
                    let _ = child.wait();
                    break;
                }
                std::thread::sleep(Duration::from_millis(10));
            }
        }
    }
}

impl Inner {
    fn stop_engine(&mut self) {
        if let Some(mut e) = self.engine.take() {
            match &mut e {
                Engine::Mp3 { child, stdin } => {
                    let _ = stdin.write_all(b"QUIT\n");
                    wait_child(child, false);
                }
                Engine::Wav { child, stop, .. } => {
                    stop.store(true, Ordering::Relaxed);
                    wait_child(child, false);
                }
            }
        }
        self.rx = None;
        self.state = MusicState::Stopped;
        self.eof = false;
    }

    fn set_error(&mut self, msg: String) {
        self.error = msg;
    }

    fn start_mp3(&mut self, path: &str) -> Result<(), String> {
        self.stop_engine();
        let pcm = media_pcm_device();
        let mut cmd = Command::new("mpg123");
        cmd.args(["-R", "-q", "-o", "alsa", "-a", &pcm])
            .stdin(Stdio::piped())
            .stdout(Stdio::piped());
        if let Ok(log) = std::fs::OpenOptions::new()
            .write(true)
            .create(true)
            .truncate(true)
            .open("/tmp/nova-music-child.log")
        {
            cmd.stderr(Stdio::from(log));
        } else {
            cmd.stderr(Stdio::null());
        }
        unsafe {
            cmd.pre_exec(|| {
                setsid();
                Ok(())
            });
        }
        let mut child = cmd.spawn().map_err(|e| format!("mpg123: {e}"))?;
        let stdin = child.stdin.take().unwrap();
        let stdout: ChildStdout = child.stdout.take().unwrap();
        let (tx, rx) = channel::<Event>();
        let tx2 = tx.clone();
        std::thread::spawn(move || mp3_reader(stdout, tx2));
        self.rx = Some(rx);
        self.engine = Some(Engine::Mp3 { child, stdin });
        // mp3_reader owns reading; write LOAD via stored stdin below.
        self.state = MusicState::Playing;
        self.user_stop = false;
        self.eof = false;
        self.pos_ms = 0;
        self.dur_ms = 0;
        let v0 = self.volume.clamp(0, 100);
        if let Some(Engine::Mp3 { stdin, .. }) = &mut self.engine {
            // mpg123 remote VOLUME changes the live scalefactor immediately.
            let _ = stdin.write_all(format!("VOLUME {v0}\n").as_bytes());
            let _ = stdin.write_all(format!("LOAD {path}\n").as_bytes());
        }
        let _ = tx;
        Ok(())
    }

    fn start_wav(&mut self, path: &str, start_ms: i64) -> Result<(), String> {
        self.stop_engine();
        let (data_off, data_size, rate, channels, align) = wav_parse(path)?;
        self.wav_rate = rate;
        self.wav_align = align;
        self.dur_ms = if rate > 0 && align > 0 {
            data_size * 1000 / (rate as i64 * align as i64)
        } else {
            0
        };
        let pcm = media_pcm_device();
        let mut cmd = Command::new("aplay");
        cmd.args([
            "-D",
            &pcm,
            "-t",
            "raw",
            "-f",
            "S16_LE",
            "-r",
            &rate.to_string(),
            "-c",
            &channels.to_string(),
        ])
        .stdin(Stdio::piped())
        .stdout(Stdio::null());
        if let Ok(log) = std::fs::OpenOptions::new()
            .write(true)
            .create(true)
            .truncate(true)
            .open("/tmp/nova-music-child.log")
        {
            cmd.stderr(Stdio::from(log));
        } else {
            cmd.stderr(Stdio::null());
        }
        unsafe {
            cmd.pre_exec(|| {
                setsid();
                Ok(())
            });
        }
        let mut child = cmd.spawn().map_err(|e| format!("aplay: {e}"))?;
        let stdin = child.stdin.take().unwrap();
        let pid = child.id() as i32;
        let stop = Arc::new(AtomicBool::new(false));
        self.engine = Some(Engine::Wav {
            child,
            pid,
            stop: stop.clone(),
        });
        self.state = MusicState::Playing;
        self.user_stop = false;
        self.eof = false;
        self.pos_ms = 0;
        let (tx, rx) = channel::<Event>();
        self.rx = Some(rx);
        let byte_rate = (rate as i64) * (align as i64);
        let start_byte = if byte_rate > 0 {
            (start_ms * byte_rate / 1000) as u64
        } else {
            0
        };
        let path_owned = path.to_string();
        let vol_flag = self.vol_flag.clone();
        std::thread::spawn(move || {
            wav_writer(path_owned, data_off, data_size, start_byte, vol_flag, stop, byte_rate, channels, tx, stdin)
        });
        Ok(())
    }

    fn start_track(&mut self, i: i32) -> Result<(), String> {
        if i < 0 || i as usize >= self.paths.len() {
            return Err("track index out of range".into());
        }
        let path = self.paths[i as usize].clone();
        self.index = i;
        self.error.clear();
        if path.to_ascii_lowercase().ends_with(".wav") {
            self.start_wav(&path, 0)
        } else {
            self.start_mp3(&path)
        }
    }
}

fn mp3_reader(stdout: ChildStdout, tx: Sender<Event>) {
    let reader = BufReader::new(stdout);
    for line in reader.lines() {
        let line = match line {
            Ok(l) => l,
            Err(_) => break,
        };
        if let Some(rest) = line.strip_prefix("@F ") {
            let nums: Vec<&str> = rest.split_whitespace().collect();
            if nums.len() >= 4 {
                if let (Ok(_frame), Ok(pos), Ok(remain)) = (
                    nums[0].parse::<i64>(),
                    nums[2].parse::<f64>(),
                    nums[3].parse::<f64>(),
                ) {
                    let _ = tx.send(Event::Mp3Pos(
                        (pos * 1000.0) as i64,
                        ((pos + remain) * 1000.0) as i64,
                    ));
                }
            }
        } else if let Some(rest) = line.strip_prefix("@P ") {
            match rest.trim() {
                "0" => {
                    let _ = tx.send(Event::Mp3Eof);
                }
                "1" => {
                    let _ = tx.send(Event::Mp3State(MusicState::Paused));
                }
                "2" => {
                    let _ = tx.send(Event::Mp3State(MusicState::Playing));
                }
                _ => {}
            }
        } else if line.starts_with("@E ") {
            let _ = tx.send(Event::Mp3Error(format!("mpg123: {}", line[3..].trim())));
            let _ = tx.send(Event::Mp3Eof);
        }
    }
    let _ = tx.send(Event::Mp3Eof);
}

fn wav_writer(
    path: String,
    data_off: u64,
    data_size: i64,
    start_byte: u64,
    volume: Arc<AtomicI32>,
    stop: Arc<AtomicBool>,
    byte_rate: i64,
    channels: i32,
    tx: Sender<Event>,
    mut stdin: ChildStdin,
) {
    let mut f = match File::open(&path) {
        Ok(f) => f,
        Err(_) => {
            let _ = tx.send(Event::WavEof);
            return;
        }
    };
    if f.seek(SeekFrom::Start(data_off + start_byte)).is_err() {
        let _ = tx.send(Event::WavEof);
        return;
    }
    let mut remaining = data_size - start_byte as i64;
    let mut written: i64 = start_byte as i64;
    let mut buf = [0u8; 8192];
    let mut samples = [0i16; 4096];
    while remaining > 0 && !stop.load(Ordering::Relaxed) {
        let want = remaining.min(buf.len() as i64) as usize;
        let n = match f.read(&mut buf[..want]) {
            Ok(0) | Err(_) => break,
            Ok(n) => n,
        };
        let ns = n / 2;
        for i in 0..ns {
            samples[i] = i16::from_le_bytes([buf[2 * i], buf[2 * i + 1]]);
        }
        if crate::has_audio_processor() {
            // Live software gain from org.novalinux.media-volume.
            crate::process_audio(&mut samples[..ns], channels.max(1) as usize);
        } else {
            let vol = volume.load(Ordering::Relaxed).clamp(0, 100);
            if vol != 100 {
                for i in 0..ns {
                    samples[i] = ((samples[i] as i32 * vol) / 100) as i16;
                }
            }
        }
        let mut bytes = [0u8; 8192];
        for i in 0..ns {
            bytes[2 * i..2 * i + 2].copy_from_slice(&samples[i].to_le_bytes());
        }
        let ok = write_all(&mut stdin, &bytes[..ns * 2]);
        if !ok {
            break;
        }
        written += n as i64;
        remaining -= n as i64;
        if byte_rate > 0 {
            let _ = tx.send(Event::WavPos(written * 1000 / byte_rate));
        }
    }
    drop(stdin);
    let _ = tx.send(Event::WavEof);
}

fn wav_parse(path: &str) -> Result<(u64, i64, i32, i32, i32), String> {
    let mut f = File::open(path).map_err(|_| "WAV: cannot open file".to_string())?;
    let mut h = [0u8; 12];
    f.read_exact(&mut h).map_err(|_| "WAV: bad header".to_string())?;
    if &h[0..4] != b"RIFF" || &h[8..12] != b"WAVE" {
        return Err("WAV: not a WAV file".into());
    }
    let mut fmt_ok = false;
    let (mut rate, mut channels, mut align) = (0i32, 0i32, 0i32);
    let (mut data_off, mut data_size, mut got_data) = (0u64, 0i64, false);
    loop {
        let mut ck = [0u8; 8];
        if f.read_exact(&mut ck).is_err() {
            break;
        }
        let len = u32::from_le_bytes([ck[4], ck[5], ck[6], ck[7]]) as u64;
        if &ck[0..4] == b"fmt " {
            let mut fb = [0u8; 16];
            if len < 16 || f.read_exact(&mut fb).is_err() {
                break;
            }
            let mut consumed = 16u64;
            let mut format = u16::from_le_bytes([fb[0], fb[1]]) as i32;
            let nch = u16::from_le_bytes([fb[2], fb[3]]) as i32;
            let srate = u32::from_le_bytes([fb[4], fb[5], fb[6], fb[7]]) as i32;
            let block = u16::from_le_bytes([fb[12], fb[13]]) as i32;
            let bits = u16::from_le_bytes([fb[14], fb[15]]) as i32;
            if format == 0xFFFE && len >= 40 {
                let mut ext = [0u8; 24];
                if f.read_exact(&mut ext).is_err() {
                    break;
                }
                format = u16::from_le_bytes([ext[0], ext[1]]) as i32;
                consumed = 40;
            }
            if format == 1 && (1..=2).contains(&nch) && (8000..=192000).contains(&srate) && bits == 16 && block > 0 {
                rate = srate;
                channels = nch;
                align = block;
                fmt_ok = true;
            }
            if len > consumed {
                let skip = (len - consumed) + (len & 1);
                if f.seek(SeekFrom::Current(skip as i64)).is_err() {
                    break;
                }
            }
        } else if &ck[0..4] == b"data" {
            data_off = f.seek(SeekFrom::Current(0)).unwrap_or(0);
            data_size = len as i64;
            got_data = true;
            if f.seek(SeekFrom::Current(len as i64)).is_err() {
                break;
            }
        } else if f.seek(SeekFrom::Current((len + (len & 1)) as i64)).is_err() {
            break;
        }
    }
    if !fmt_ok {
        return Err("WAV: PCM 16-bit 1-2ch only".into());
    }
    if !got_data || data_size <= 0 {
        return Err("WAV: no data chunk".into());
    }
    Ok((data_off, data_size, rate, channels, align))
}

impl MusicPlayer {
    pub fn new() -> MusicPlayer {
        MusicPlayer {
            inner: Arc::new(Mutex::new(Inner {
                engine: None,
                rx: None,
                paths: Vec::new(),
                index: -1,
                state: MusicState::Stopped,
                pos_ms: 0,
                dur_ms: 0,
                volume: 100,
                repeat: Repeat::Off,
                error: String::new(),
                eof: false,
                user_stop: false,
                wav_rate: 0,
                wav_align: 0,
                vol_flag: Arc::new(AtomicI32::new(100)),
            })),
        }
    }

    pub fn set_playlist(&mut self, paths: Vec<String>) {
        let mut g = self.inner.lock().unwrap();
        g.stop_engine();
        g.paths = paths;
        g.index = if g.paths.is_empty() { -1 } else { 0 };
        g.pos_ms = 0;
        g.dur_ms = 0;
        g.error.clear();
    }

    pub fn play(&self, index: i32) -> Result<(), String> {
        let mut g = self.inner.lock().unwrap();
        let i = if index < 0 {
            if g.index < 0 { 0 } else { g.index }
        } else {
            index
        };
        if g.paths.is_empty() {
            return Err("empty playlist".into());
        }
        let i = i.min(g.paths.len() as i32 - 1);
        g.start_track(i)
    }

    pub fn pause(&self) {
        let mut g = self.inner.lock().unwrap();
        match &mut g.engine {
            Some(Engine::Mp3 { stdin, .. }) => {
                let _ = stdin.write_all(b"PAUSE\n");
                g.state = MusicState::Paused;
            }
            Some(Engine::Wav { pid, .. }) => {
                unsafe {
                    kill(*pid, SIGSTOP);
                }
                g.state = MusicState::Paused;
            }
            None => {}
        }
    }

    pub fn resume(&self) {
        let mut g = self.inner.lock().unwrap();
        match &mut g.engine {
            Some(Engine::Mp3 { stdin, .. }) => {
                let _ = stdin.write_all(b"PAUSE\n");
                g.state = MusicState::Playing;
            }
            Some(Engine::Wav { pid, .. }) => {
                unsafe {
                    kill(*pid, SIGCONT);
                }
                g.state = MusicState::Playing;
            }
            None => {}
        }
    }

    pub fn toggle(&self) {
        let st = {
            let g = self.inner.lock().unwrap();
            g.state
        };
        match st {
            MusicState::Playing => self.pause(),
            MusicState::Paused => self.resume(),
            MusicState::Stopped => {
                let _ = self.play(-1);
            }
        }
    }

    pub fn stop(&self) {
        let mut g = self.inner.lock().unwrap();
        g.user_stop = true;
        g.stop_engine();
        g.pos_ms = 0;
    }

    pub fn next(&self) -> Result<(), String> {
        let mut g = self.inner.lock().unwrap();
        if g.paths.is_empty() {
            return Err("empty playlist".into());
        }
        let n = g.paths.len() as i32;
        let i = ((g.index.max(0) + 1) % n) as i32;
        g.start_track(i)
    }

    pub fn prev(&self) -> Result<(), String> {
        let mut g = self.inner.lock().unwrap();
        if g.paths.is_empty() {
            return Err("empty playlist".into());
        }
        let n = g.paths.len() as i32;
        let i = ((g.index.max(0) - 1).rem_euclid(n)) as i32;
        g.start_track(i)
    }

    pub fn seek_ms(&self, position_ms: i64) -> Result<(), String> {
        let mut g = self.inner.lock().unwrap();
        if position_ms < 0 || g.paths.is_empty() || g.index < 0 {
            return Err("seek: no track".into());
        }
        let pos = if g.dur_ms > 0 {
            position_ms.min(g.dur_ms)
        } else {
            position_ms
        };
        let is_wav = g
            .paths
            .get(g.index as usize)
            .map(|p| p.to_ascii_lowercase().ends_with(".wav"))
            .unwrap_or(false);
        let was_paused = g.state == MusicState::Paused;
        if is_wav {
            let path = g.paths[g.index as usize].clone();
            g.start_wav(&path, pos)?;
            if was_paused {
                if let Some(Engine::Wav { pid, .. }) = &g.engine {
                    unsafe {
                        kill(*pid, SIGSTOP);
                    }
                }
                g.state = MusicState::Paused;
            }
            Ok(())
        } else {
            match &mut g.engine {
                Some(Engine::Mp3 { stdin, .. }) => {
                    let _ = stdin.write_all(format!("JUMP {:.3}s\n", pos as f64 / 1000.0).as_bytes());
                    if was_paused {
                        let _ = stdin.write_all(b"PAUSE\n");
                    }
                    g.pos_ms = pos;
                    Ok(())
                }
                _ => Err("seek: engine stopped".into()),
            }
        }
    }

    pub fn set_repeat(&self, r: Repeat) {
        self.inner.lock().unwrap().repeat = r;
    }

    pub fn set_volume(&self, percent: i32) {
        // MP3: mpg123 remote VOLUME command takes effect immediately.
        // WAV: the writer reads vol_flag / the live media-volume hook.
        let v = percent.clamp(0, 100);
        let mut g = self.inner.lock().unwrap();
        g.volume = v;
        g.vol_flag.store(v, Ordering::Relaxed);
        if let Some(Engine::Mp3 { stdin, .. }) = &mut g.engine {
            let _ = stdin.write_all(format!("VOLUME {v}\n").as_bytes());
        }
    }

    pub fn state(&self) -> MusicState {
        self.inner.lock().unwrap().state
    }
    pub fn position_ms(&self) -> i64 {
        self.inner.lock().unwrap().pos_ms
    }
    pub fn duration_ms(&self) -> i64 {
        self.inner.lock().unwrap().dur_ms
    }
    pub fn index(&self) -> i32 {
        self.inner.lock().unwrap().index
    }
    pub fn path(&self, i: i32) -> Option<String> {
        let g = self.inner.lock().unwrap();
        g.paths.get(i as usize).cloned()
    }
    pub fn error(&self) -> String {
        self.inner.lock().unwrap().error.clone()
    }

    /// Drain backend events; advance the playlist on EOF. Call at frame
    /// rate (10-50 Hz).
    pub fn poll(&self) {
        let mut advance: Option<i32> = None;
        {
            let mut g = self.inner.lock().unwrap();
            let mut events = Vec::new();
            if let Some(rx) = &g.rx {
                loop {
                    match rx.try_recv() {
                        Ok(ev) => events.push(ev),
                        Err(_) => break,
                    }
                }
            }
            for ev in events {
                match ev {
                    Event::Mp3Pos(pos, dur) => {
                        g.pos_ms = pos;
                        if dur > 0 {
                            g.dur_ms = dur;
                        }
                    }
                    Event::Mp3State(st) => {
                        g.state = st;
                    }
                    Event::Mp3Error(msg) => {
                        g.error = msg;
                        g.eof = true;
                    }
                    Event::Mp3Eof => {
                        g.eof = true;
                    }
                    Event::WavPos(pos) => {
                        g.pos_ms = pos;
                    }
                    Event::WavEof => {
                        g.eof = true;
                    }
                }
            }
            // Reap a finished WAV aplay promptly.
            if let Some(Engine::Wav { child, .. }) = &mut g.engine {
                if let Ok(Some(_)) = child.try_wait() {
                    g.eof = true;
                }
            }
            if g.eof && !g.user_stop && g.engine.is_some() {
                let n = g.paths.len() as i32;
                if n > 0 {
                    advance = Some(match g.repeat {
                        Repeat::One => g.index,
                        Repeat::All => (g.index + 1).rem_euclid(n),
                        Repeat::Off => {
                            if g.index + 1 < n {
                                g.index + 1
                            } else {
                                g.state = MusicState::Stopped;
                                g.stop_engine();
                                -1
                            }
                        }
                    });
                }
            }
        }
        if let Some(i) = advance {
            if i >= 0 {
                let mut g = self.inner.lock().unwrap();
                let _ = g.start_track(i);
            }
        }
    }
}

impl Drop for MusicPlayer {
    fn drop(&mut self) {
        let mut g = self.inner.lock().unwrap();
        g.user_stop = true;
        g.stop_engine();
    }
}
