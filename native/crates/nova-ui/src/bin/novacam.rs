//! `novacam` - camera app for the Nova Native display.
//!
//!   novacam [--device /dev/videoN]
//!       Live viewfinder from a V4L2 capture node (UVC webcam). Tap the
//!       shutter circle for a JPEG photo, tap the red circle to record an
//!       MP4 clip, tap SW to switch camera, long press to exit.
//!   novacam --list
//!       Print every V4L2 video node with driver/capabilities and whether
//!       FFmpeg export is available.
//!   novacam --ppm OUT | --photo OUT | --record SEC OUT [--device ...]
//!       Headless single frame (PPM/JPEG) or timed MP4 recording.
//!   novacam --raw FILE W H <rggb|bggr|grbg|gbrg> [--ppm OUT] [--jpg OUT]
//!       Shows/saves an ISP RAW10 capture (the path camctl writes).
//!
//! It talks to the kernel through the standard V4L2 interface (the driver
//! contract), so it works with any capture node the camera driver exposes.
//! Photos and MP4 video are encoded with the FFmpeg 9 runtime already
//! shipped for the media players (dlopen from /usr/lib/ffmpeg or
//! /opt/ffmpeg/lib); without it the app still previews and saves PPM.

use std::fs;
use std::io::Write;
use std::path::Path;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use nova_device::raw::{
    demosaic, rgb24_to_rgb565, scale_rgb24, unpack_raw10, write_ppm, Bayer,
};
use nova_device::v4l2::{list_devices, Capture, Frame};
use nova_ui::canvas::{rgb, Canvas};
use nova_ui::fb::Fb;
use nova_ui::ffmpeg;
use nova_ui::touch::{Touch, TouchEvent};

const W: usize = 720;
const H: usize = 1560;
const CTRL_H: i32 = 300;
const SHUTTER_R: i32 = 76;
const REC_R: i32 = 46;
const SW_R: i32 = 40;
const REC_FPS: u32 = 24;
const LONG_PRESS_MS: u128 = 900;

fn usage() -> &'static str {
    "novacam 0.2.0\n\
     usage: novacam [--device /dev/videoN]\n\
            novacam --list\n\
            novacam --ppm OUT [--device /dev/videoN]\n\
            novacam --photo OUT [--device /dev/videoN]\n\
            novacam --record SEC OUT [--device /dev/videoN]\n\
            novacam --raw FILE W H <rggb|bggr|grbg|gbrg> [--ppm OUT] [--jpg OUT]\n"
}

fn shutter_xy() -> (i32, i32) {
    (W as i32 / 2, H as i32 - 150)
}

fn rec_xy() -> (i32, i32) {
    (W as i32 - 110, H as i32 - 150)
}

fn sw_xy() -> (i32, i32) {
    (100, H as i32 - 150)
}

fn in_circle(x: i32, y: i32, cx: i32, cy: i32, r: i32) -> bool {
    let dx = x - cx;
    let dy = y - cy;
    dx * dx + dy * dy <= r * r
}

// ---------- timestamps and paths ----------

/// UTC civil date/time from the Unix epoch (no libc localtime needed).
fn civil_from_unix(secs: u64) -> (i64, u32, u32, u32, u32, u32) {
    let days = (secs / 86400) as i64;
    let rem = (secs % 86400) as u32;
    let z = days + 719468;
    let era = if z >= 0 { z } else { z - 146096 } / 146097;
    let doe = (z - era * 146097) as i64; // [0, 146096]
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; // [0, 399]
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    let y = if m <= 2 { y + 1 } else { y };
    let hh = rem / 3600;
    let mm = (rem % 3600) / 60;
    let ss = rem % 60;
    (y, m, d, hh, mm, ss)
}

fn stamp() -> String {
    let secs = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    let (y, mo, d, h, mi, s) = civil_from_unix(secs);
    format!("{y:04}{mo:02}{d:02}_{h:02}{mi:02}{s:02}")
}

fn media_dir(photo: bool) -> String {
    // /opt/storage/Pictures is a symlink to /opt/state/DCIM created by the
    // USB layer; fall back to the real directory when /opt/storage is absent.
    let candidates: [&str; 2] = if photo {
        ["/opt/storage/Pictures", "/opt/state/DCIM"]
    } else {
        ["/opt/storage/Videos", "/opt/state/DCIM"]
    };
    for c in candidates {
        if fs::create_dir_all(c).is_ok() && Path::new(c).is_dir() {
            return c.to_string();
        }
    }
    "/tmp".to_string()
}

fn unique_path(dir: &str, base: &str, ext: &str) -> String {
    let first = format!("{dir}/{base}.{ext}");
    if !Path::new(&first).exists() {
        return first;
    }
    for n in 1..1000 {
        let p = format!("{dir}/{base}_{n}.{ext}");
        if !Path::new(&p).exists() {
            return p;
        }
    }
    first
}

// ---------- device selection ----------

/// V4L2 capture devices that can actually stream video. UVC nodes
/// (driver `uvcvideo`) are preferred; Qualcomm `cam-*` control nodes are
/// skipped for auto-selection because the Spectra pipeline is driven by
/// `camctl`, not by V4L2 streaming.
/// Nodes that advertise capture+streaming but are not cameras: the hardware
/// rotator and the video codecs. `VIDIOC_S_FMT` on them answers EINVAL, which
/// used to abort the app at startup with "/dev/video2: Invalid argument".
fn is_camera_node(driver: &str, card: &str) -> bool {
    let d = driver.to_ascii_lowercase();
    let c = card.to_ascii_lowercase();
    const NOT_CAMERA: [&str; 7] =
        ["rotator", "vidc", "venc", "vdec", "venus", "mdss", "m2m"];
    !NOT_CAMERA.iter().any(|n| d.contains(n) || c.contains(n))
}

fn capture_devices() -> Vec<String> {
    let mut devs = list_devices();
    devs.retain(|d| d.can_capture() && is_camera_node(&d.driver, &d.card));
    devs.sort_by_key(|d| {
        let drv = d.driver.to_ascii_lowercase();
        if drv.contains("uvc") {
            0
        } else if !drv.contains("cam") {
            1
        } else {
            2
        }
    });
    devs.into_iter().map(|d| d.path).collect()
}

fn run_list() {
    println!("ffmpeg: {}", match ffmpeg::load() {
        Ok(_) => "ok".to_string(),
        Err(e) => format!("unavailable ({e})"),
    });
    let devs = list_devices();
    println!("v4l2 devices: {}", devs.len());
    for d in &devs {
        let drv = d.driver.to_ascii_lowercase();
        let kind = if drv.contains("uvc") {
            "uvc"
        } else if drv.contains("cam") {
            "internal(spectra)"
        } else {
            "other"
        };
        println!(
            "  {}  driver={}  card=\"{}\"  caps=0x{:x}{}{}  [{}]",
            d.path,
            d.driver,
            d.card,
            d.capabilities,
            if d.can_capture() { " capture" } else { "" },
            if d.capabilities & 0x0400_0000 != 0 { " streaming" } else { "" },
            kind
        );
    }
    if !devs.iter().any(|d| d.driver.to_ascii_lowercase().contains("uvc")) {
        println!(
            "note: no UVC camera found; internal Spectra nodes are listed above, \
             capture uses camctl (see docs/camera.md)"
        );
    }
}

fn open_first(device: Option<&str>) -> Result<(Capture, String), String> {
    let candidates: Vec<String> = match device {
        Some(d) => vec![d.to_string()],
        None => capture_devices(),
    };
    if candidates.is_empty() {
        return Err(
            "no V4L2 capture device (plug a UVC webcam; internal camera needs camctl)".into(),
        );
    }
    let mut last_err = String::new();
    for dev in candidates {
        match Capture::open(&dev, 1280, 720) {
            Ok(cap) => return Ok((cap, dev)),
            Err(e) => last_err = format!("{dev}: {e}"),
        }
    }
    Err(last_err)
}

// ---------- frame conversion ----------

struct RgbCache {
    seq: u32,
    w: usize,
    h: usize,
    rgb: Vec<u8>,
    valid: bool,
}

impl RgbCache {
    fn new() -> Self {
        RgbCache { seq: 0, w: 0, h: 0, rgb: Vec::new(), valid: false }
    }

    fn invalidate(&mut self) {
        self.valid = false;
    }
}

/// Ensures `cache` holds RGB24 for `frame` (YUYV/RGB565 converted locally,
/// MJPEG decoded with FFmpeg when available).
fn ensure_rgb(frame: &Frame, cache: &mut RgbCache) -> bool {
    if cache.valid && cache.seq == frame.sequence {
        return true;
    }
    cache.valid = false;
    let converted = if let Some(rgb) = frame.rgb24() {
        Some((rgb, frame.width as usize, frame.height as usize))
    } else if frame.is_mjpeg() {
        ffmpeg::decode_mjpeg(&frame.data)
            .ok()
            .map(|(rgb, w, h)| (rgb, w as usize, h as usize))
    } else {
        None
    };
    if let Some((rgb, w, h)) = converted {
        cache.seq = frame.sequence;
        cache.w = w;
        cache.h = h;
        cache.rgb = rgb;
        cache.valid = true;
    }
    cache.valid
}

// ---------- photos ----------

/// Writes the frame as a JPEG under `dir`/`base` (or PPM if JPEG encoding
/// is not available). Returns the path actually written.
fn save_photo_to(
    frame: &Frame,
    rgb: &RgbCache,
    dir: &str,
    base: &str,
) -> Result<String, String> {
    if frame.is_mjpeg() && frame.data.len() >= 2 && frame.data[0] == 0xFF && frame.data[1] == 0xD8 {
        let path = unique_path(dir, base, "jpg");
        fs::write(&path, &frame.data).map_err(|e| format!("{path}: {e}"))?;
        return Ok(path);
    }
    if !rgb.valid {
        return Err("khong co khung hinh RGB".into());
    }
    match ffmpeg::encode_jpeg(&rgb.rgb, rgb.w, rgb.h) {
        Ok(jpg) => {
            let path = unique_path(dir, base, "jpg");
            fs::write(&path, &jpg).map_err(|e| format!("{path}: {e}"))?;
            Ok(path)
        }
        Err(e) => {
            // Still keep the shot as a lossless PPM when FFmpeg is absent.
            let path = unique_path(dir, base, "ppm");
            write_ppm(&path, &rgb.rgb, rgb.w, rgb.h).map_err(|e| format!("{path}: {e}"))?;
            println!("novacam: JPEG unavailable ({e}); saved {path}");
            Ok(path)
        }
    }
}

// ---------- UI drawing ----------

fn blit_preview(canvas: &mut Canvas, src: &[u8], sw: usize, sh: usize) {
    if sw == 0 || sh == 0 || src.len() < sw * sh * 3 {
        return;
    }
    let area_h = (H as i32 - CTRL_H) as usize;
    let aw = W;
    let ah = area_h;
    let (dw, dh) = if sw * ah > sh * aw {
        (aw, (sh * aw / sw).max(1))
    } else {
        ((sw * ah / sh).max(1), ah)
    };
    let scaled = scale_rgb24(src, sw, sh, dw, dh);
    let px = rgb24_to_rgb565(&scaled);
    let ox = (W - dw) / 2;
    let oy = (area_h - dh) / 2;
    for row in 0..dh {
        let dst = (oy + row) * W + ox;
        let src_row = &px[row * dw..(row + 1) * dw];
        canvas.px[dst..dst + dw].copy_from_slice(src_row);
    }
}

struct Hud<'a> {
    shots: u32,
    videos: u32,
    rec_secs: Option<u64>,
    toast: Option<&'a str>,
    device_info: String,
    multi: bool,
    ffmpeg_ok: bool,
}

fn draw_ui(canvas: &mut Canvas, preview: Option<(&[u8], usize, usize)>, hud: &Hud) {
    canvas.clear(rgb(8, 10, 14));
    if let Some((src, sw, sh)) = preview {
        blit_preview(canvas, src, sw, sh);
    } else {
        canvas.text_centered(
            W as i32 / 2,
            (H as i32 - CTRL_H) / 2 - 20,
            3,
            rgb(120, 132, 150),
            "Dang tim camera...",
        );
    }

    // Top bar overlay.
    canvas.fill_rect(0, 0, W as i32, 56, rgb(10, 12, 18));
    canvas.text(20, 14, 3, rgb(235, 240, 250), "Camera");
    let info = hud.device_info.as_str();
    let iw = Canvas::text_width(1, info);
    canvas.text((W as i32 - iw - 16).max(150), 20, 1, rgb(150, 165, 185), info);
    if let Some(secs) = hud.rec_secs {
        let t = format!("REC {:02}:{:02}", secs / 60, secs % 60);
        let tw = Canvas::text_width(2, &t);
        canvas.rounded_rect(W as i32 - tw - 28, 62, tw + 20, 34, 10, rgb(190, 30, 40));
        canvas.text(W as i32 - tw - 18, 70, 2, rgb(255, 255, 255), &t);
    }

    // Control area.
    let cy = H as i32 - 150;
    canvas.fill_rect(0, H as i32 - CTRL_H, W as i32, CTRL_H, rgb(8, 10, 14));

    // Shutter circle.
    let (sx, sy) = shutter_xy();
    canvas.rounded_rect(
        sx - SHUTTER_R,
        sy - SHUTTER_R,
        SHUTTER_R * 2,
        SHUTTER_R * 2,
        SHUTTER_R,
        rgb(235, 240, 250),
    );
    canvas.rounded_rect(
        sx - SHUTTER_R + 12,
        sy - SHUTTER_R + 12,
        SHUTTER_R * 2 - 24,
        SHUTTER_R * 2 - 24,
        SHUTTER_R - 12,
        if hud.rec_secs.is_some() { rgb(60, 66, 80) } else { rgb(235, 240, 250) },
    );

    // Record button.
    let (rx, ry) = rec_xy();
    canvas.rounded_rect(rx - REC_R, ry - REC_R, REC_R * 2, REC_R * 2, REC_R, rgb(30, 34, 44));
    if hud.rec_secs.is_some() {
        let sq = 26;
        canvas.rounded_rect(rx - sq, ry - sq, sq * 2, sq * 2, 8, rgb(225, 45, 55));
        canvas.rounded_rect(rx - sq + 9, ry - sq + 9, (sq - 9) * 2, (sq - 9) * 2, 4, rgb(255, 255, 255));
    } else {
        canvas.rounded_rect(rx - REC_R + 8, ry - REC_R + 8, (REC_R - 8) * 2, (REC_R - 8) * 2, REC_R - 8, rgb(225, 45, 55));
    }
    canvas.text_centered(rx, cy + REC_R + 14, 1, rgb(150, 165, 185), "VIDEO");

    // Camera switch button.
    if hud.multi {
        let (wx, wy) = sw_xy();
        canvas.rounded_rect(wx - SW_R, wy - SW_R, SW_R * 2, SW_R * 2, SW_R, rgb(30, 34, 44));
        canvas.text_centered(wx, wy - 8, 2, rgb(235, 240, 250), "SW");
        canvas.text_centered(wx, cy + SW_R + 14, 1, rgb(150, 165, 185), "DOI CAM");
    }

    // Status text.
    let line1 = format!(
        "Anh: {}   Video: {}   {}",
        hud.shots,
        hud.videos,
        if hud.ffmpeg_ok { "JPEG/MP4 san sang" } else { "khong co FFmpeg" }
    );
    canvas.text(24, H as i32 - 262, 1, rgb(170, 182, 200), &line1);
    canvas.text(
        24,
        H as i32 - 244,
        1,
        rgb(110, 122, 140),
        "Cham tron: chup anh - Cham do: quay MP4 - Giu: thoat",
    );

    if let Some(msg) = hud.toast {
        let tw = Canvas::text_width(1, msg).min(W as i32 - 48);
        let bx = (W as i32 - tw - 24) / 2;
        canvas.rounded_rect(bx, H as i32 - CTRL_H - 52, tw + 24, 36, 10, rgb(28, 32, 42));
        canvas.text(bx + 12, H as i32 - CTRL_H - 43, 1, rgb(240, 244, 250), msg);
    }
}

// ---------- live app ----------

struct RecState {
    rec: ffmpeg::Mp4Recorder,
    path: String,
    start: Instant,
    next_due: Instant,
    last_seq: u32,
    pushed: u64,
}

/// Shown when no usable capture node exists: explains the situation and
/// leaves on a tap or after 20 s so the app never looks hung.
fn show_no_camera(fb: &mut Fb, touch: &mut Touch, msg: &str) {
    let mut canvas = Canvas::new(W, H, rgb(8, 10, 14));
    canvas.fill_rect(0, 0, W as i32, 56, rgb(10, 12, 18));
    canvas.text(20, 14, 3, rgb(235, 240, 250), "Camera");
    let cx = W as i32 / 2;
    canvas.text_centered(cx, H as i32 / 2 - 40, 3, rgb(235, 240, 250), "Không có camera");
    let mut y = H as i32 / 2 + 10;
    for line in wrap_text(msg, 46) {
        canvas.text_centered(cx, y, 1, rgb(170, 182, 200), &line);
        y += 26;
    }
    canvas.text_centered(cx, H as i32 - 120, 1, rgb(150, 165, 185), "Chạm để đóng");
    fb.present(&canvas);
    let deadline = Instant::now() + Duration::from_secs(20);
    while Instant::now() < deadline {
        let mut tapped = false;
        if let Ok(events) = touch.drain() {
            for ev in events {
                if matches!(ev, TouchEvent::Down(..) | TouchEvent::Up(..)) {
                    tapped = true;
                }
            }
        }
        if tapped {
            return;
        }
        std::thread::sleep(Duration::from_millis(50));
    }
}

/// Split `msg` into lines of at most `width` characters on word boundaries.
fn wrap_text(msg: &str, width: usize) -> Vec<String> {
    let mut out = Vec::new();
    let mut line = String::new();
    for word in msg.split_whitespace() {
        if !line.is_empty() && line.chars().count() + 1 + word.chars().count() > width {
            out.push(std::mem::take(&mut line));
        }
        if !line.is_empty() {
            line.push(' ');
        }
        line.push_str(word);
    }
    if !line.is_empty() {
        out.push(line);
    }
    out
}

fn run_live(device: Option<&str>, ppm: Option<&str>) -> Result<(), String> {
    let devices: Vec<String> = match device {
        Some(d) => vec![d.to_string()],
        None => capture_devices(),
    };
    if devices.is_empty() {
        let msg = "Không tìm thấy camera. Cắm webcam UVC để dùng viewfinder, hoặc dùng camctl cho camera trong máy (xem docs/camera.md).";
        if let (Ok(mut fb), Ok(mut touch)) = (Fb::open(), Touch::open()) {
            show_no_camera(&mut fb, &mut touch, msg);
            return Ok(());
        }
        return Err(msg.into());
    }
    let mut di = 0usize;
    let mut cap = open_index(&devices, &mut di)?;
    println!(
        "novacam: {} {}x{} format 0x{:x}",
        devices[di],
        cap.width(),
        cap.height(),
        cap.pixel_format()
    );

    let ffmpeg_ok = ffmpeg::available();
    let mut canvas = Canvas::new(W, H, rgb(8, 10, 14));
    let mut fb = Fb::open().ok();
    let mut touch = Touch::open().ok();
    let mut shots = 0u32;
    let mut videos = 0u32;
    let mut rec: Option<RecState> = None;
    let mut cache = RgbCache::new();
    let mut last_frame: Option<Frame> = None;
    let mut toast: Option<(String, Instant)> = None;
    let mut press: Option<(Instant, i32, i32)> = None;
    let start = Instant::now();
    let running = true;

    let say = |toast: &mut Option<(String, Instant)>, msg: String| {
        println!("novacam: {msg}");
        *toast = Some((msg, Instant::now() + Duration::from_secs(3)));
    };

    while running {
        let frame_res = cap.grab(60);
        match frame_res {
            Err(e) => {
                if let Some(rs) = rec.take() {
                    let _ = finish_rec(rs);
                }
                say(&mut toast, format!("Mat camera: {e}"));
                // Try to reopen the same node once; if it fails, exit.
                match open_index(&devices, &mut di) {
                    Ok(c) => {
                        cap = c;
                        cache.invalidate();
                        last_frame = None;
                    }
                    Err(e2) => return Err(format!("camera disconnected: {e2}")),
                }
            }
            Ok(None) => {}
            Ok(Some(frame)) => {
                if let Some(out) = ppm {
                    if ensure_rgb(&frame, &mut cache) {
                        return write_ppm(out, &cache.rgb, cache.w, cache.h)
                            .map_err(|e| e.to_string());
                    }
                    return fs::write(out, &frame.data).map_err(|e| e.to_string());
                }
                let have_rgb = ensure_rgb(&frame, &mut cache);
                if !have_rgb && frame.is_mjpeg() {
                    // Preview stays on the previous frame; only warn once.
                    if toast.is_none() {
                        say(&mut toast, "Khong giai ma duoc MJPEG".into());
                    }
                }

                // Feed the recorder at a steady frame rate.
                if let Some(rs) = rec.as_mut() {
                    let now = Instant::now();
                    if have_rgb && now >= rs.next_due && rs.last_seq != frame.sequence {
                        let rw = rs.rec.width();
                        let rh = rs.rec.height();
                        let pushed = if cache.w == rw && cache.h == rh {
                            rs.rec.push_rgb(&cache.rgb)
                        } else {
                            let scaled = scale_rgb24(&cache.rgb, cache.w, cache.h, rw, rh);
                            rs.rec.push_rgb(&scaled)
                        };
                        match pushed {
                            Ok(()) => {
                                rs.last_seq = frame.sequence;
                                rs.pushed += 1;
                                let dur = Duration::from_micros(1_000_000 / REC_FPS as u64);
                                rs.next_due += dur;
                                if rs.next_due < now {
                                    rs.next_due = now + dur;
                                }
                            }
                            Err(e) => {
                                let rs = rec.take().unwrap();
                                let _ = rs.rec.finish();
                                let _ = fs::remove_file(&rs.path);
                                say(&mut toast, format!("Loi quay video: {e}"));
                            }
                        }
                    }
                }

                last_frame = Some(frame);
            }
        }

        // Long press exits.
        if let Some((t0, _, _)) = press {
            if t0.elapsed().as_millis() >= LONG_PRESS_MS {
                break;
            }
        }

        // Touch input.
        if let Some(t) = touch.as_mut() {
            for ev in t.drain().unwrap_or_default() {
                match ev {
                    TouchEvent::Down(x, y) => press = Some((Instant::now(), x, y)),
                    TouchEvent::Move(x, y) => {
                        if let Some((t0, px, py)) = press {
                            let dx = x - px;
                            let dy = y - py;
                            if dx * dx + dy * dy > 48 * 48 {
                                press = Some((t0, x, y));
                            }
                        }
                    }
                    TouchEvent::Up(x, y) => {
                        let held = press.take().map(|(t0, _, _)| t0.elapsed());
                        let quick = held.map(|d| d.as_millis() < LONG_PRESS_MS).unwrap_or(true);
                        if !quick {
                            continue;
                        }
                        let (sx, sy) = shutter_xy();
                        let (rx, ry) = rec_xy();
                        let (wx, wy) = sw_xy();
                        if in_circle(x, y, sx, sy, SHUTTER_R + 8) {
                            if let Some(frame) = last_frame.as_ref() {
                                if ensure_rgb(frame, &mut cache) {
                                    let dir = media_dir(true);
                                    let base = format!("IMG_{}", stamp());
                                    match save_photo_to(frame, &cache, &dir, &base) {
                                        Ok(path) => {
                                            shots += 1;
                                            let name = Path::new(&path)
                                                .file_name()
                                                .map(|s| s.to_string_lossy().into_owned())
                                                .unwrap_or(path);
                                            say(&mut toast, format!("Da luu {name}"));
                                        }
                                        Err(e) => say(&mut toast, format!("Chup anh loi: {e}")),
                                    }
                                } else {
                                    say(&mut toast, "Khung hinh chua san sang".into());
                                }
                            } else {
                                say(&mut toast, "Chua co khung hinh".into());
                            }
                        } else if in_circle(x, y, rx, ry, REC_R + 10) {
                            if let Some(rs) = rec.take() {
                                match finish_rec(rs) {
                                    Ok((path, n)) => {
                                        videos += 1;
                                        let name = Path::new(&path)
                                            .file_name()
                                            .map(|s| s.to_string_lossy().into_owned())
                                            .unwrap_or(path);
                                        say(&mut toast, format!("Da luu {name} ({n} khung)"));
                                    }
                                    Err(e) => say(&mut toast, format!("Loi video: {e}")),
                                }
                            } else if !ffmpeg_ok {
                                say(&mut toast, "Khong co FFmpeg: khong quay duoc MP4".into());
                            } else if let Some(frame) = last_frame.as_ref() {
                                if ensure_rgb(frame, &mut cache) {
                                    let dir = media_dir(false);
                                    let path = unique_path(&dir, &format!("VID_{}", stamp()), "mp4");
                                    let name = Path::new(&path)
                                        .file_name()
                                        .map(|s| s.to_string_lossy().into_owned())
                                        .unwrap_or_else(|| path.clone());
                                    let rw = (cache.w & !1).max(16);
                                    let rh = (cache.h & !1).max(16);
                                    match ffmpeg::Mp4Recorder::open(&path, rw, rh, REC_FPS) {
                                        Ok(mut r) => {
                                            // Include the frame on screen as the first frame.
                                            let scaled = if cache.w == rw && cache.h == rh {
                                                cache.rgb.clone()
                                            } else {
                                                scale_rgb24(&cache.rgb, cache.w, cache.h, rw, rh)
                                            };
                                            match r.push_rgb(&scaled) {
                                                Ok(()) => {
                                                    let now = Instant::now();
                                                    let dur = Duration::from_micros(
                                                        1_000_000 / REC_FPS as u64,
                                                    );
                                                    rec = Some(RecState {
                                                        rec: r,
                                                        path: path.clone(),
                                                        start: now,
                                                        next_due: now + dur,
                                                        last_seq: frame.sequence,
                                                        pushed: 1,
                                                    });
                                                    say(&mut toast, format!("Dang quay {name}"));
                                                }
                                                Err(e) => {
                                                    let _ = r.finish();
                                                    let _ = fs::remove_file(&path);
                                                    say(&mut toast, format!("Khong quay duoc: {e}"));
                                                }
                                            }
                                        }
                                        Err(e) => say(&mut toast, format!("Khong mo duoc MP4: {e}")),
                                    }
                                }
                            } else {
                                say(&mut toast, "Chua co khung hinh".into());
                            }
                        } else if devices.len() > 1 && in_circle(x, y, wx, wy, SW_R + 10) {
                            if let Some(rs) = rec.take() {
                                let _ = finish_rec(rs);
                            }
                            cap = open_index(&devices, &mut di)?;
                            cache.invalidate();
                            last_frame = None;
                            let dev = devices[di].clone();
                            say(&mut toast, format!("Doi cam: {dev}"));
                        }
                    }
                }
            }
        }

        // Render.
        let rec_secs = rec.as_ref().map(|rs| rs.start.elapsed().as_secs());
        let (dw, dh) = (cap.width(), cap.height());
        let dev_info = format!("{} {}x{}", devices[di], dw, dh);
        let toast_msg = toast
            .as_ref()
            .filter(|(_, until)| Instant::now() < *until)
            .map(|(m, _)| m.clone());
        let hud = Hud {
            shots,
            videos,
            rec_secs,
            toast: toast_msg.as_deref(),
            device_info: dev_info,
            multi: devices.len() > 1,
            ffmpeg_ok,
        };
        let preview = if cache.valid {
            Some((cache.rgb.as_slice(), cache.w, cache.h))
        } else {
            None
        };
        draw_ui(&mut canvas, preview, &hud);
        if let Some(fb) = fb.as_mut() {
            fb.present(&canvas);
        }

        // Headless run: no display and no touch, stop after a few seconds.
        if fb.is_none() && start.elapsed() > Duration::from_secs(3) {
            if let Some(rs) = rec.take() {
                let _ = finish_rec(rs);
            }
            return Ok(());
        }
    }

    if let Some(rs) = rec.take() {
        let _ = finish_rec(rs);
    }
    Ok(())
}

fn open_index(devices: &[String], di: &mut usize) -> Result<Capture, String> {
    let n = devices.len();
    let mut last = String::new();
    for k in 0..n {
        let i = (*di + k) % n;
        match Capture::open(&devices[i], 1280, 720) {
            Ok(c) => {
                *di = i;
                return Ok(c);
            }
            Err(e) => last = format!("{}: {e}", devices[i]),
        }
    }
    Err(last)
}

fn finish_rec(rs: RecState) -> Result<(String, u64), String> {
    let frames = rs.rec.finish()?;
    Ok((rs.path, frames))
}

// ---------- headless modes ----------

fn grab_one(device: Option<&str>, timeout_ms: u64) -> Result<Frame, String> {
    let (mut cap, dev) = open_first(device)?;
    let start = Instant::now();
    loop {
        match cap.grab(200) {
            Ok(Some(f)) => {
                println!(
                    "novacam: {dev} {}x{} format 0x{:x} seq {}",
                    f.width, f.height, f.pixel_format, f.sequence
                );
                return Ok(f);
            }
            Ok(None) => {
                if start.elapsed() > Duration::from_millis(timeout_ms) {
                    return Err(format!("timeout waiting for a frame from {dev}"));
                }
            }
            Err(e) => return Err(format!("{dev}: {e}")),
        }
    }
}

fn run_ppm(device: Option<&str>, out: &str) -> Result<(), String> {
    let frame = grab_one(device, 5000)?;
    match frame.rgb24() {
        Some(rgb) => write_ppm(out, &rgb, frame.width as usize, frame.height as usize)
            .map_err(|e| format!("{out}: {e}"))?,
        None if frame.is_mjpeg() => {
            let (rgb, w, h) = ffmpeg::decode_mjpeg(&frame.data)?;
            write_ppm(out, &rgb, w as usize, h as usize).map_err(|e| format!("{out}: {e}"))?;
        }
        None => fs::write(out, &frame.data).map_err(|e| format!("{out}: {e}"))?,
    }
    println!("novacam: saved {out}");
    Ok(())
}

fn run_photo(device: Option<&str>, out: &str) -> Result<(), String> {
    let frame = grab_one(device, 5000)?;
    let mut cache = RgbCache::new();
    let ok_rgb = ensure_rgb(&frame, &mut cache);
    if !ok_rgb {
        return Err("cannot convert frame (unsupported pixel format)".into());
    }
    let base = match out.rsplit_once('.') {
        Some((b, e)) if e.eq_ignore_ascii_case("jpg") || e.eq_ignore_ascii_case("jpeg") => {
            b.to_string()
        }
        _ => out.to_string(),
    };
    let path = if frame.is_mjpeg()
        && frame.data.len() >= 2
        && frame.data[0] == 0xFF
        && frame.data[1] == 0xD8
        && out.ends_with(".jpg")
    {
        fs::write(out, &frame.data).map_err(|e| format!("{out}: {e}"))?;
        out.to_string()
    } else if let Ok(jpg) = ffmpeg::encode_jpeg(&cache.rgb, cache.w, cache.h) {
        let p = format!("{base}.jpg");
        fs::write(&p, &jpg).map_err(|e| format!("{p}: {e}"))?;
        p
    } else {
        let p = format!("{base}.ppm");
        write_ppm(&p, &cache.rgb, cache.w, cache.h).map_err(|e| format!("{p}: {e}"))?;
        p
    };
    let size = fs::metadata(&path).map(|m| m.len()).unwrap_or(0);
    println!("novacam: saved {path} ({size} bytes)");
    Ok(())
}

fn run_record(device: Option<&str>, secs: f64, out: &str) -> Result<(), String> {
    let (mut cap, dev) = open_first(device)?;
    let first = {
        let start = Instant::now();
        loop {
            match cap.grab(200) {
                Ok(Some(f)) => break f,
                Ok(None) => {
                    if start.elapsed() > Duration::from_secs(5) {
                        return Err(format!("timeout waiting for a frame from {dev}"));
                    }
                }
                Err(e) => return Err(format!("{dev}: {e}")),
            }
        }
    };
    let mut cache = RgbCache::new();
    if !ensure_rgb(&first, &mut cache) {
        return Err("cannot convert first frame to RGB".into());
    }
    let rw = (cache.w & !1).max(16);
    let rh = (cache.h & !1).max(16);
    let mut rec = ffmpeg::Mp4Recorder::open(out, rw, rh, REC_FPS)?;
    let dur = Duration::from_micros(1_000_000 / REC_FPS as u64);
    let start = Instant::now();
    let total = Duration::from_secs_f64(secs.max(0.1));
    let deadline = start + total;
    let mut next_due = start;
    let mut pushed: u64 = 0;
    let mut cur_seq = first.sequence;
    let mut last_seq = u32::MAX;
    loop {
        let now = Instant::now();
        if now >= deadline {
            break;
        }
        if cache.valid && now >= next_due && cur_seq != last_seq {
            let rgb = if cache.w == rw && cache.h == rh {
                cache.rgb.clone()
            } else {
                scale_rgb24(&cache.rgb, cache.w, cache.h, rw, rh)
            };
            rec.push_rgb(&rgb)?;
            pushed += 1;
            last_seq = cur_seq;
            next_due += dur;
            if next_due < now {
                next_due = now + dur;
            }
        }
        if now + Duration::from_millis(5) < deadline {
            match cap.grab(60) {
                Ok(Some(f)) => {
                    let seq = f.sequence;
                    if ensure_rgb(&f, &mut cache) {
                        cur_seq = seq;
                    }
                }
                Ok(None) => {}
                Err(e) => return Err(format!("{dev}: {e}")),
            }
        }
    }
    let frames = rec.finish()?;
    let size = fs::metadata(out).map(|m| m.len()).unwrap_or(0);
    println!(
        "novacam: saved {out} ({size} bytes, {frames} frames @ {REC_FPS} fps, pushed {pushed})"
    );
    Ok(())
}

fn run_raw(
    file: &str,
    w: usize,
    h: usize,
    bayer: Bayer,
    ppm: Option<&str>,
    jpg: Option<&str>,
) -> Result<(), String> {
    let data = fs::read(file).map_err(|e| format!("{file}: {e}"))?;
    let mosaic = unpack_raw10(&data);
    if mosaic.len() < w * h {
        return Err(format!("raw too short: {} < {}", mosaic.len(), w * h));
    }
    let rgb24 = demosaic(&mosaic[..w * h], w, h, bayer);
    if let Some(out) = ppm {
        write_ppm(out, &rgb24, w, h).map_err(|e| e.to_string())?;
        println!("novacam: saved {out}");
    }
    if let Some(out) = jpg {
        let jpg_data = ffmpeg::encode_jpeg(&rgb24, w, h)?;
        let mut f = fs::File::create(out).map_err(|e| format!("{out}: {e}"))?;
        f.write_all(&jpg_data).map_err(|e| format!("{out}: {e}"))?;
        println!("novacam: saved {out} ({} bytes)", jpg_data.len());
    }
    if ppm.is_some() || jpg.is_some() {
        return Ok(());
    }
    let mut canvas = Canvas::new(W, H, rgb(8, 10, 14));
    let scaled = scale_rgb24(&rgb24, w, h, W, H);
    let px = rgb24_to_rgb565(&scaled);
    canvas.px.copy_from_slice(&px);
    let mut fb = Fb::open().map_err(|e| format!("display: {e}"))?;
    fb.present(&canvas);
    Ok(())
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("novacam {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    let mut device: Option<String> = None;
    let mut ppm: Option<String> = None;
    let mut jpg: Option<String> = None;
    let mut photo: Option<String> = None;
    let mut list = false;
    let mut record: Option<(f64, String)> = None;
    let mut raw: Option<(String, usize, usize, Bayer)> = None;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--device" => {
                i += 1;
                device = args.get(i).cloned();
            }
            "--list" => list = true,
            "--ppm" => {
                i += 1;
                ppm = args.get(i).cloned();
            }
            "--jpg" => {
                i += 1;
                jpg = args.get(i).cloned();
            }
            "--photo" => {
                i += 1;
                photo = args.get(i).cloned();
            }
            "--record" => {
                let secs: f64 = args.get(i + 1).and_then(|s| s.parse().ok()).unwrap_or(0.0);
                let out = args.get(i + 2).cloned().unwrap_or_default();
                if secs <= 0.0 || out.is_empty() {
                    eprintln!("novacam: --record needs SECONDS and OUT");
                    std::process::exit(2);
                }
                record = Some((secs, out));
                i += 2;
            }
            "--raw" => {
                let file = args.get(i + 1).cloned().unwrap_or_default();
                let w: usize = args.get(i + 2).and_then(|s| s.parse().ok()).unwrap_or(0);
                let h: usize = args.get(i + 3).and_then(|s| s.parse().ok()).unwrap_or(0);
                let bayer = args
                    .get(i + 4)
                    .and_then(|s| Bayer::parse(s))
                    .unwrap_or(Bayer::Rggb);
                raw = Some((file, w, h, bayer));
                i += 4;
            }
            other => {
                eprintln!("novacam: unknown argument {other}");
                print!("{}", usage());
                std::process::exit(2);
            }
        }
        i += 1;
    }
    if list {
        run_list();
        return;
    }
    let result = if let Some((file, w, h, bayer)) = raw {
        if w == 0 || h == 0 {
            Err("--raw needs width and height".to_string())
        } else {
            run_raw(&file, w, h, bayer, ppm.as_deref(), jpg.as_deref())
        }
    } else if let Some(out) = photo {
        run_photo(device.as_deref(), &out)
    } else if let Some((secs, out)) = record {
        run_record(device.as_deref(), secs, &out)
    } else if ppm.is_some() {
        run_ppm(device.as_deref(), ppm.as_deref().unwrap_or(""))
    } else {
        run_live(device.as_deref(), ppm.as_deref())
    };
    if let Err(e) = result {
        eprintln!("novacam: {e}");
        std::process::exit(1);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn non_camera_nodes_are_not_offered_as_viewfinders() {
        // What the device actually exposes on violet today.
        assert!(!is_camera_node("sde_rotator", "sde_rotator"));
        assert!(!is_camera_node("msm_vidc_driver", "msm_vidc_vdec"));
        assert!(!is_camera_node("msm_vidc_driver", "msm_vidc_venc"));
        // Real capture devices stay eligible.
        assert!(is_camera_node("uvcvideo", "HD Webcam"));
        assert!(is_camera_node("cam-vfe", "cam-vfe"));
    }

    #[test]
    fn wrap_text_breaks_on_words() {
        let lines = wrap_text("one two three four", 8);
        assert_eq!(lines, vec!["one two".to_string(), "three".to_string(), "four".to_string()]);
    }

    #[test]
    fn civil_date_conversion() {
        // 2026-12-23 08:15:30 UTC = 1798013730
        let (y, mo, d, h, mi, s) = civil_from_unix(1798013730);
        assert_eq!((y, mo, d, h, mi, s), (2026, 12, 23, 8, 15, 30));
        assert_eq!(civil_from_unix(0), (1970, 1, 1, 0, 0, 0));
    }

    #[test]
    fn circle_hit_test() {
        assert!(in_circle(360, 1410, 360, 1410, 10));
        assert!(!in_circle(380, 1410, 360, 1410, 10));
    }

    #[test]
    fn rgb_cache_handles_yuyv_frame() {
        // 2x2 white YUYV frame -> rgb24 cache.
        let mut f = Frame {
            width: 2,
            height: 2,
            pixel_format: nova_device::v4l2::FMT_YUYV,
            sequence: 7,
            data: vec![235, 128, 235, 128, 235, 128, 235, 128],
        };
        let mut c = RgbCache::new();
        assert!(ensure_rgb(&f, &mut c));
        assert_eq!((c.w, c.h), (2, 2));
        assert_eq!(c.rgb.len(), 12);
        // Cached for the same sequence.
        assert!(ensure_rgb(&f, &mut c));
        // New sequence with unknown format invalidates the cache.
        f.sequence = 8;
        f.pixel_format = 0xdead_beef;
        assert!(!ensure_rgb(&f, &mut c));
    }

    #[test]
    fn unique_photo_path_avoids_overwrite() {
        let dir = std::env::temp_dir().join(format!("novacam-test-{}", std::process::id()));
        let _ = fs::create_dir_all(&dir);
        let ds = dir.to_string_lossy().to_string();
        let p1 = unique_path(&ds, "IMG_test", "jpg");
        fs::write(&p1, b"x").unwrap();
        let p2 = unique_path(&ds, "IMG_test", "jpg");
        assert_ne!(p1, p2);
        assert!(p2.ends_with("IMG_test_1.jpg"));
        let _ = fs::remove_dir_all(&dir);
    }
}
