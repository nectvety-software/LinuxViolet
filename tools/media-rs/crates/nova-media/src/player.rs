//! Threaded local-video player built on the synchronous `Decoder`.
//!
//! A decode thread demuxes/decodes into bounded channels; an audio
//! thread resamples (libswresample, dlopened) to stereo s16 at
//! `rate * speed` and streams it to `aplay -D default` — the same OS
//! audio path (plug → softvol → dmix) as every other app, so the
//! system volume HUD controls playback volume. The master clock is
//! the audio position (decoded input samples / native rate); the UI
//! presents video frames whose pts is due against that clock.

use crate::convert;
use crate::ff::{self, sys, Ffmpeg};
use crate::video::{AudioFrameData, Decoder, PacketOut, StreamInfo, VideoFrameData};
use std::io::Write;
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{channel, Receiver, Sender, SyncSender};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

extern "C" {
    fn kill(pid: i32, sig: i32) -> i32;
    fn setsid() -> i32;
}
const SIGSTOP: i32 = 19;
const SIGCONT: i32 = 18;
const SIGTERM: i32 = 15;
const SIGKILL: i32 = 9;

#[derive(Clone, Copy, PartialEq)]
pub enum PlayState {
    Stopped,
    Playing,
    Paused,
}

enum Cmd {
    Seek(i64),
    Stop,
}

enum AudioCmd {
    Restart(i64), // seek target us
    Stop,
}

struct Shared {
    state: PlayState,
    pos_us: i64,
    dur_us: i64,
    speed_pct: i32,
    error: String,
    ended: bool,
    epoch: u64,
    aplay_pid: i32,
    has_audio: bool,
    loop_: bool,
    rotation: i32,
}

pub struct VideoPlayer {
    shared: Arc<Mutex<Shared>>,
    cmd_tx: Sender<Cmd>,
    audio_ctrl: Sender<AudioCmd>,
    frame_rx: Receiver<(u64, VideoFrameData)>,
    stop_flag: Arc<AtomicBool>,
    decode_join: Option<std::thread::JoinHandle<()>>,
    audio_join: Option<std::thread::JoinHandle<()>>,
    info: StreamInfo,
    started_at: Instant,
    first_pts_us: i64,
}

fn channel_mask(channels: i32) -> u64 {
    match channels {
        1 => 0x4,        // AV_CH_FRONT_CENTER
        2 => 0x3,        // FL|FR
        6 => 0x3F,       // 5.1
        n if n > 0 => (1u64 << n) - 1,
        _ => 0x3,
    }
}

fn make_layout(channels: i32) -> sys::AVChannelLayout {
    let mut l: sys::AVChannelLayout = unsafe { std::mem::zeroed() };
    l.nb_channels = channels;
    unsafe { l.u.mask = channel_mask(channels) };
    l.order = 0; // AV_CHANNEL_ORDER_NATIVE
    l
}

struct AplayOut {
    child: Child,
    stdin: ChildStdin,
    pid: i32,
    rate: i32,
    swr_rate: i32,
}

fn spawn_aplay(rate: i32) -> Result<AplayOut, String> {
    let pcm = std::env::var("NOVA_MEDIA_PCM").unwrap_or_else(|_| "mediaplay".to_string());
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
        "2",
    ])
    .stdin(Stdio::piped())
    .stdout(Stdio::null());
    if let Ok(log) = std::fs::OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(true)
        .open("/tmp/nova-video-child.log")
    {
        cmd.stderr(Stdio::from(log));
    } else {
        cmd.stderr(Stdio::null());
    }
    unsafe {
        use std::os::unix::process::CommandExt;
        cmd.pre_exec(|| {
            setsid();
            Ok(())
        });
    }
    let mut child = cmd.spawn().map_err(|e| format!("aplay: {e}"))?;
    let stdin = child.stdin.take().unwrap();
    let pid = child.id() as i32;
    Ok(AplayOut { child, stdin, pid, rate, swr_rate: rate })
}

fn kill_reap(child: &mut Child) {
    let pid = child.id() as i32;
    unsafe {
        // A SIGSTOPped aplay (paused) ignores SIGTERM until continued.
        kill(pid, SIGCONT);
        kill(pid, SIGTERM);
    }
    let deadline = Instant::now() + Duration::from_millis(200);
    loop {
        match child.try_wait() {
            Ok(Some(_)) | Err(_) => break,
            Ok(None) => {
                if Instant::now() >= deadline {
                    unsafe {
                        kill(pid, SIGKILL);
                    }
                    let _ = child.wait();
                    break;
                }
                std::thread::sleep(Duration::from_millis(5));
            }
        }
    }
}

fn pause_child_if_paused(shared: &Arc<Mutex<Shared>>, pid: i32) {
    if pid > 0 && shared.lock().unwrap().state == PlayState::Paused {
        unsafe {
            kill(pid, SIGSTOP);
        }
    }
}

fn audio_thread(
    rx: Receiver<AudioFrameData>,
    ctrl: Receiver<AudioCmd>,
    shared: Arc<Mutex<Shared>>,
    native_rate: i32,
    native_channels: i32,
    stop: Arc<AtomicBool>,
) {
    let ff = match ff::load() {
        Ok(f) => f,
        Err(_) => return,
    };
    let mut swr: *mut sys::SwrContext = std::ptr::null_mut();
    let mut out: Option<AplayOut> = None;
    let mut cur_speed = 100i32;
    let mut decoded_samples: i64 = 0; // at native rate, since seek base
    let mut base_us: i64 = 0;

    let open_out = |ff: &Ffmpeg,
                    swr: &mut *mut sys::SwrContext,
                    speed: i32|
     -> Result<AplayOut, String> {
        unsafe {
            if !swr.is_null() {
                let mut s = *swr;
                (ff.swr_free)(&mut s);
                *swr = std::ptr::null_mut();
            }
            // Speed playback: keep the aplay output rate fixed at the
            // native rate and produce more/fewer samples with swresample
            // (out_rate = native * 100 / speed). Playing out_rate samples
            // directly (as the old code did) cancelled the speed change and
            // always played at 1x; this shortens/lengthens real duration
            // like a standard pitch-shifting speed control.
            let swr_rate = ((native_rate as i64 * 100) / speed.max(1) as i64)
                .clamp(8000, 192000) as i32;
            let in_layout = make_layout(native_channels);
            let out_layout = make_layout(2);
            let rc = (ff.swr_alloc_set_opts2)(
                swr,
                &out_layout,
                ff::SF_S16,
                swr_rate,
                &in_layout,
                ff::SF_S16,
                native_rate,
                std::ptr::null_mut(),
            );
            if rc < 0 {
                return Err(format!("swr opts: {}", ff::strerror(ff, rc)));
            }
            let rc = (ff.swr_init)(*swr);
            if rc < 0 {
                return Err(format!("swr init: {}", ff::strerror(ff, rc)));
            }
            let mut o = spawn_aplay(native_rate)?;
            o.swr_rate = swr_rate;
            Ok(o)
        }
    };

    'outer: loop {
        // Drain control first.
        match ctrl.try_recv() {
            Ok(AudioCmd::Restart(target_us)) => {
                base_us = target_us;
                decoded_samples = 0;
                if let Some(mut o) = out.take() {
                    kill_reap(&mut o.child);
                }
                match open_out(ff, &mut swr, cur_speed) {
                    Ok(o) => {
                        {
                            let mut g = shared.lock().unwrap();
                            g.aplay_pid = o.pid;
                            g.pos_us = target_us;
                        }
                        pause_child_if_paused(&shared, o.pid);
                        out = Some(o);
                    }
                    Err(e) => {
                        let mut g = shared.lock().unwrap();
                        g.error = e;
                        break 'outer;
                    }
                }
                continue 'outer;
            }
            Ok(AudioCmd::Stop) => break 'outer,
            Err(_) => {}
        }
        let speed = shared.lock().unwrap().speed_pct;
        if speed != cur_speed {
            cur_speed = speed;
            if let Some(mut o) = out.take() {
                kill_reap(&mut o.child);
            }
            match open_out(ff, &mut swr, cur_speed) {
                Ok(o) => {
                    shared.lock().unwrap().aplay_pid = o.pid;
                    pause_child_if_paused(&shared, o.pid);
                    out = Some(o);
                }
                Err(_) => break 'outer,
            }
        }
        if stop.load(Ordering::Relaxed) {
            break 'outer;
        }
        let chunk = match rx.recv_timeout(Duration::from_millis(30)) {
            Ok(c) => c,
            Err(std::sync::mpsc::RecvTimeoutError::Timeout) => continue 'outer,
            Err(std::sync::mpsc::RecvTimeoutError::Disconnected) => break 'outer,
        };
        if out.is_none() {
            match open_out(ff, &mut swr, cur_speed) {
                Ok(o) => {
                    shared.lock().unwrap().aplay_pid = o.pid;
                    pause_child_if_paused(&shared, o.pid);
                    out = Some(o);
                }
                Err(e) => {
                    shared.lock().unwrap().error = e;
                    break 'outer;
                }
            }
        }
        let o = out.as_mut().unwrap();
        // Resample native interleaved s16 -> stereo at out_rate.
        let in_samples = (chunk.samples.len() / native_channels.max(1) as usize) as i32;
        let cap = ((in_samples as i64 * o.swr_rate as i64) / native_rate.max(1) as i64 + 1024) as usize;
        let mut obuf = vec![0i16; cap * 2];
        let mut out_ptrs: [*mut u8; 1] = [obuf.as_mut_ptr() as *mut u8];
        let in_plane: [*const u8; 1] = [chunk.samples.as_ptr() as *const u8];
        let got = unsafe {
            (ff.swr_convert)(
                swr,
                out_ptrs.as_mut_ptr(),
                cap as i32,
                in_plane.as_ptr(),
                in_samples,
            )
        };
        if got < 0 {
            continue 'outer;
        }
        if got > 0 {
            // Live Media volume from org.novalinux.media-volume: scale the
            // interleaved stereo S16 chunk in place before sending to aplay.
            let samples = unsafe {
                std::slice::from_raw_parts_mut(obuf.as_mut_ptr(), got as usize * 2)
            };
            crate::process_audio(samples, 2);
        }
        let bytes =
            unsafe { std::slice::from_raw_parts(obuf.as_ptr() as *const u8, got as usize * 4) };
        if o.stdin.write_all(bytes).is_err() {
            if let Some(mut dead) = out.take() {
                kill_reap(&mut dead.child);
            }
            continue 'outer;
        }
        decoded_samples += in_samples as i64;
        if native_rate > 0 {
            let pos = base_us + decoded_samples * 1_000_000 / native_rate as i64;
            shared.lock().unwrap().pos_us = pos;
        }
    }
    if let Some(mut o) = out.take() {
        kill_reap(&mut o.child);
    }
    unsafe {
        if !swr.is_null() {
            let mut s = swr;
            (ff.swr_free)(&mut s);
        }
    }
}

impl VideoPlayer {
    pub fn open(path: &str) -> Result<VideoPlayer, String> {
        let probe = Decoder::open(path)?;
        let info0 = probe.info().clone();
        drop(probe);
        let has_audio = info0.audio_index >= 0 && info0.audio_sample_rate > 0;
        let shared = Arc::new(Mutex::new(Shared {
            state: PlayState::Playing,
            pos_us: 0,
            dur_us: info0.duration_us,
            speed_pct: 100,
            error: String::new(),
            ended: false,
            epoch: 0,
            aplay_pid: -1,
            has_audio,
            loop_: false,
            rotation: info0.rotation,
        }));
        let (cmd_tx, cmd_rx) = channel::<Cmd>();
        let (audio_ctrl_tx, audio_ctrl_rx) = channel::<AudioCmd>();
        let (aframe_tx, aframe_rx) = std::sync::mpsc::sync_channel::<AudioFrameData>(48);
        let (vframe_tx, vframe_rx) = std::sync::mpsc::sync_channel::<(u64, VideoFrameData)>(6);
        let stop_flag = Arc::new(AtomicBool::new(false));

        let sh2 = shared.clone();
        let stop2 = stop_flag.clone();
        let path_owned = path.to_string();
        let decode_join = std::thread::spawn(move || {
            decode_thread(path_owned, cmd_rx, aframe_tx, vframe_tx, sh2, stop2);
        });

        let audio_join = if has_audio {
            let sh3 = shared.clone();
            let stop3 = stop_flag.clone();
            let rate = info0.audio_sample_rate;
            // channel count is learned from the first chunk; the audio
            // thread assumes the stream's layout from chunk data — the
            // probe chunk below is avoided by peeking channels from the
            // decoder info through the first received chunk instead.
            Some(std::thread::spawn(move || {
                audio_thread_lazy(aframe_rx, audio_ctrl_rx, sh3, rate, stop3);
            }))
        } else {
            None
        };

        Ok(VideoPlayer {
            shared,
            cmd_tx,
            audio_ctrl: audio_ctrl_tx,
            frame_rx: vframe_rx,
            stop_flag,
            decode_join: Some(decode_join),
            audio_join,
            info: info0,
            started_at: Instant::now(),
            first_pts_us: -1,
        })
    }

    pub fn info(&self) -> StreamInfo {
        let mut i = self.info.clone();
        i.rotation = self.shared.lock().unwrap().rotation;
        i
    }

    pub fn rotation(&self) -> i32 {
        self.shared.lock().unwrap().rotation
    }

    pub fn state(&self) -> PlayState {
        self.shared.lock().unwrap().state
    }

    pub fn has_audio(&self) -> bool {
        self.shared.lock().unwrap().has_audio
    }

    pub fn duration_us(&self) -> i64 {
        let d = self.shared.lock().unwrap().dur_us;
        if d > 0 {
            d
        } else {
            self.info.duration_us
        }
    }

    pub fn ended(&self) -> bool {
        self.shared.lock().unwrap().ended
    }

    pub fn error(&self) -> String {
        self.shared.lock().unwrap().error.clone()
    }

    pub fn speed_pct(&self) -> i32 {
        self.shared.lock().unwrap().speed_pct
    }

    /// Current playback position. With audio this is the audio clock;
    /// without, the wallclock since play multiplied by speed plus the
    /// last frame pts anchor (kept simple: decode thread stamps pts).
    pub fn position_us(&self) -> i64 {
        self.shared.lock().unwrap().pos_us
    }

    pub fn pause(&self) {
        let mut g = self.shared.lock().unwrap();
        if g.state == PlayState::Playing {
            g.state = PlayState::Paused;
            if g.aplay_pid > 0 {
                unsafe {
                    kill(g.aplay_pid, SIGSTOP);
                }
            }
        }
    }

    pub fn resume(&self) {
        let mut g = self.shared.lock().unwrap();
        if g.state == PlayState::Paused {
            g.state = PlayState::Playing;
            if g.aplay_pid > 0 {
                unsafe {
                    kill(g.aplay_pid, SIGCONT);
                }
            }
        }
    }

    pub fn toggle_play_pause(&self) {
        match self.state() {
            PlayState::Playing => self.pause(),
            PlayState::Paused => self.resume(),
            PlayState::Stopped => self.seek_us(0),
        }
    }

    pub fn seek_us(&self, target_us: i64) {
        {
            let mut g = self.shared.lock().unwrap();
            g.epoch += 1;
            g.ended = false;
            g.pos_us = target_us;
            if g.state == PlayState::Stopped {
                g.state = PlayState::Playing;
            }
        }
        let _ = self.cmd_tx.send(Cmd::Seek(target_us));
        let _ = self.audio_ctrl.send(AudioCmd::Restart(target_us));
    }

    pub fn set_speed_pct(&self, pct: i32) {
        self.shared.lock().unwrap().speed_pct = pct.clamp(25, 400);
    }

    pub fn set_loop(&self, on: bool) {
        self.shared.lock().unwrap().loop_ = on;
    }

    /// Next decoded frame in presentation order. Unlike the old
    /// implementation this does not drain and discard future frames:
    /// the UI keeps a small queue and selects the newest frame whose
    /// pts is due against the audio/wallclock, dropping only late ones.
    pub fn poll_frame(&mut self) -> Option<VideoFrameData> {
        let epoch = self.shared.lock().unwrap().epoch;
        loop {
            match self.frame_rx.try_recv() {
                Ok((ep, f)) => {
                    if ep != epoch {
                        continue;
                    }
                    if self.first_pts_us < 0 {
                        self.first_pts_us = f.pts_us;
                    }
                    return Some(f);
                }
                Err(_) => return None,
            }
        }
    }

    pub fn stop(mut self) {
        self.shutdown();
    }

    fn shutdown(&mut self) {
        self.stop_flag.store(true, Ordering::Relaxed);
        let _ = self.cmd_tx.send(Cmd::Stop);
        let _ = self.audio_ctrl.send(AudioCmd::Stop);
        // Wake a SIGSTOPped aplay first so the audio thread's pipe
        // writes can complete and the thread can observe the stop.
        let pid = self.shared.lock().unwrap().aplay_pid;
        if pid > 0 {
            unsafe {
                kill(pid, SIGCONT);
            }
        }
        if let Some(j) = self.decode_join.take() {
            let _ = j.join();
        }
        if let Some(j) = self.audio_join.take() {
            let _ = j.join();
        }
        if pid > 0 {
            unsafe {
                kill(pid, SIGTERM);
            }
        }
    }
}

impl Drop for VideoPlayer {
    fn drop(&mut self) {
        self.shutdown();
    }
}

fn audio_thread_lazy(
    rx: Receiver<AudioFrameData>,
    ctrl: Receiver<AudioCmd>,
    shared: Arc<Mutex<Shared>>,
    native_rate: i32,
    stop: Arc<AtomicBool>,
) {
    // Peek the first chunk to learn the channel count, then hand off to
    // the standard audio thread with a prepended channel.
    let (tx, rx2) = channel::<AudioFrameData>();
    let first = rx.recv_timeout(Duration::from_secs(10));
    match first {
        Ok(chunk) => {
            let ch = chunk.channels;
            let _ = tx.send(chunk);
            std::thread::spawn(move || {
                for c in rx.iter() {
                    if tx.send(c).is_err() {
                        break;
                    }
                }
            });
            audio_thread(rx2, ctrl, shared, native_rate, ch, stop);
        }
        Err(_) => {
            // No audio ever arrived (or stop requested); just drain ctrl.
            let _ = ctrl.recv_timeout(Duration::from_millis(200));
        }
    }
}


/// Bounded-channel send that aborts when `stop` is set (try_send spin,
/// since SyncSender::send_timeout is not available on this toolchain).
fn send_or_stop<T>(tx: &SyncSender<T>, mut item: T, stop: &AtomicBool) -> bool {
    loop {
        if stop.load(Ordering::Relaxed) {
            return false;
        }
        match tx.try_send(item) {
            Ok(()) => return true,
            Err(std::sync::mpsc::TrySendError::Full(v)) => {
                item = v;
                // Keep the decode loop responsive so audio packets between
                // video frames are not delayed by a full video queue.
                std::thread::sleep(Duration::from_millis(4));
            }
            Err(std::sync::mpsc::TrySendError::Disconnected(_)) => return false,
        }
    }
}

fn decode_thread(
    path: String,
    cmd_rx: Receiver<Cmd>,
    aframe_tx: SyncSender<AudioFrameData>,
    vframe_tx: SyncSender<(u64, VideoFrameData)>,
    shared: Arc<Mutex<Shared>>,
    stop: Arc<AtomicBool>,
) {
    let mut dec = match Decoder::open(&path) {
        Ok(d) => d,
        Err(e) => {
            let mut g = shared.lock().unwrap();
            g.error = e;
            g.state = PlayState::Stopped;
            g.ended = true;
            return;
        }
    };
    let mut held_video: Option<(u64, VideoFrameData)> = None;
    let mut decode_once = false;
    let mut discard_before_us: i64 = -1;
    'decode: loop {
        if stop.load(Ordering::Relaxed) {
            break;
        }
        // Non-blocking command drain (seek/stop) before pulling more.
        let mut seeked = false;
        loop {
            match cmd_rx.try_recv() {
                Ok(Cmd::Seek(target)) => {
                    if let Err(e) = dec.seek_us(target) {
                        shared.lock().unwrap().error = e;
                    }
                    held_video = None;
                    decode_once = true;
                    // avformat seeks to the preceding keyframe; drop the
                    // preroll frames/audio until the requested target so
                    // A/V sync and paused preview start at the seek point.
                    discard_before_us = target.saturating_sub(25_000);
                    seeked = true;
                }
                Ok(Cmd::Stop) => {
                    held_video = None;
                    break 'decode;
                }
                Err(_) => break,
            }
        }
        if seeked {
            continue;
        }
        // Deliver a held video frame without blocking the command loop:
        // while the UI queue is full we keep polling seek/stop above.
        if let Some((ep, f)) = held_video.take() {
            match vframe_tx.try_send((ep, f)) {
                Ok(()) => {}
                Err(std::sync::mpsc::TrySendError::Full(item)) => {
                    held_video = Some(item);
                    std::thread::sleep(Duration::from_millis(4));
                    continue;
                }
                Err(std::sync::mpsc::TrySendError::Disconnected(_)) => break 'decode,
            }
        }
        // While paused, keep polling commands without decoding ahead.
        // A seek while paused sets decode_once so the target frame is
        // decoded for the paused preview.
        let state = shared.lock().unwrap().state;
        if state == PlayState::Paused && !decode_once {
            std::thread::sleep(Duration::from_millis(8));
            continue;
        }
        match dec.next() {
            Ok(PacketOut::Video(f)) => {
                if discard_before_us >= 0
                    && f.pts_us >= 0
                    && f.pts_us < discard_before_us
                {
                    continue;
                }
                if f.rotation != 0 {
                    let mut g = shared.lock().unwrap();
                    if g.rotation != f.rotation {
                        g.rotation = f.rotation;
                    }
                }
                let epoch = shared.lock().unwrap().epoch;
                decode_once = false;
                held_video = Some((epoch, f));
            }
            Ok(PacketOut::Audio(a)) => {
                // While paused-preview decoding, do not feed the stopped
                // aplay: preroll audio would block its pipe and stall the
                // decoder before the target video frame is reached.
                if shared.lock().unwrap().state == PlayState::Paused && decode_once {
                    continue;
                }
                if discard_before_us >= 0
                    && a.pts_us >= 0
                    && a.pts_us < discard_before_us
                {
                    continue;
                }
                let _ = send_or_stop(&aframe_tx, a, &stop);
            }
            Ok(PacketOut::Eof) => {
                decode_once = false;
                let loop_ = shared.lock().unwrap().loop_;
                if loop_ {
                    let _ = dec.seek_us(0);
                    let mut g = shared.lock().unwrap();
                    g.epoch += 1;
                    g.pos_us = 0;
                    discard_before_us = -1;
                    continue;
                }
                {
                    let mut g = shared.lock().unwrap();
                    g.state = PlayState::Stopped;
                    g.ended = true;
                }
                // Keep the decoder alive after EOF: the UI's replay/seek
                // sends Cmd::Seek once the state flips back to Stopped.
                let mut resume_seek: Option<i64> = None;
                loop {
                    if stop.load(Ordering::Relaxed) {
                        break;
                    }
                    match cmd_rx.recv_timeout(Duration::from_millis(30)) {
                        Ok(Cmd::Seek(target)) => {
                            resume_seek = Some(target);
                            break;
                        }
                        Ok(Cmd::Stop) => break,
                        Err(std::sync::mpsc::RecvTimeoutError::Timeout) => continue,
                        Err(std::sync::mpsc::RecvTimeoutError::Disconnected) => break,
                    }
                }
                match resume_seek {
                    Some(target) => {
                        if let Err(e) = dec.seek_us(target) {
                            shared.lock().unwrap().error = e;
                        }
                        discard_before_us = target.saturating_sub(25_000);
                        let mut g = shared.lock().unwrap();
                        g.ended = false;
                        if g.state == PlayState::Stopped {
                            g.state = PlayState::Playing;
                        }
                        drop(g);
                        continue 'decode;
                    }
                    None => break 'decode,
                }
            }
            Err(e) => {
                let mut g = shared.lock().unwrap();
                g.error = e;
                g.state = PlayState::Stopped;
                g.ended = true;
                break;
            }
        }
    }
    dec.close();
    drop(aframe_tx);
    drop(vframe_tx);
}

/// Convenience re-export so UI crates can size their conversion buffers.
pub fn is_supported_format(fmt: i32) -> bool {
    convert::subsample(fmt).0 > 0 && crate::video::format_supported(fmt)
}
