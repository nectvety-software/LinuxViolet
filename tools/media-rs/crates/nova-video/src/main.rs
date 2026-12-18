//! nova-video — native local-video player UI (Rust).
//!
//! Decoding/threading lives in the `nova-media` library (FFmpeg
//! libraries dlopened from the Chromium chroot); this binary owns the
//! DRM panel: aspect-fit/pinch-zoom/pan transform, bilinear YUV→RGB
//! conversion through `nova-media::convert` (zoom stays smooth, no
//! bitmap pixelation), and touch controls in the reference style:
//! tap toggles the chrome, double-tap left/right seeks ∓10 s, the
//! bottom bar scrubs, the speed button cycles 0.5×–2×, controls
//! auto-hide after 3 s. Local files only — web video in the browser
//! uses JS/HTML5, not this binary.

mod plyr;

use nova_media::convert::{convert, display_size, View};
use nova_media::session::MediaSession;
use nova_media::video::VideoFrameData;
use nova_media::{ff, PlayState, VideoPlayer};
use std::collections::VecDeque;
use std::fs::File;
use std::io::Read;
use std::time::{Duration, Instant};

extern "C" {
    fn raise(sig: i32) -> i32;
    fn sync();
}
const SIGSTOP: i32 = 19;

fn media_audio_process(samples: &mut [i16], channels: usize) {
    browser_ui::media_volume_process_s16(samples, channels);
}

fn dp(v: i32) -> i32 {
    browser_ui::dp(v)
}
fn w() -> i32 {
    browser_ui::w()
}
fn h() -> i32 {
    browser_ui::h()
}
fn tx(x: i32, y: i32, s: i32, c: u32, t: &str) {
    browser_ui::text(x, y, s - 1, c, t);
}
fn tw(s: i32, t: &str) -> i32 {
    browser_ui::textw(s - 1, t)
}
fn trunc(t: &str, s: i32, maxpx: i32) -> String {
    browser_ui::truncate(s - 1, t, maxpx)
}

const INK: u32 = 0xFFFFFF;
const SUB: u32 = 0xC8CCD2;
const RED: u32 = 0xFF5252;
const SPEED_PCTS: [i32; 6] = [50, 75, 100, 125, 150, 200];

fn fmt_us(us: i64) -> String {
    let s = (us.max(0) / 1_000_000) as i64;
    format!("{}:{:02}", s / 60, s % 60)
}

fn base_name(p: &str) -> &str {
    p.rsplit('/').next().unwrap_or(p)
}

struct App {
    player: VideoPlayer,
    title: String,
    frame: Option<VideoFrameData>,
    queue: VecDeque<VideoFrameData>,
    rgb: Vec<u8>,
    video_dirty: bool,
    video_rect: Option<(i32, i32, i32, i32)>,
    need_clear: bool,
    zoom: f32,
    pan_x: f32,
    pan_y: f32,
    pinch_base: i32,
    pinch_start_zoom: f32,
    ui_visible: bool,
    last_interact: Instant,
    speed_idx: usize,
    // no-audio wallclock anchor
    anchor_at: Instant,
    anchor_pos: i64,
    paused_pos: i64,
    clock_started: bool,
    want_paused_frame: bool,
    last_tap: Option<(Instant, i32)>,
    flash: Option<(String, Instant)>,
    drag_prev: Option<(i32, i32)>,
    running: bool,
    dirty: bool,
    session: Option<MediaSession>,
    pub_key: String,
    pub_at: Instant,
    vol_active: bool,
    plyr: plyr::Player,
    last_ui_redraw: Instant,
    last_plyr_sync: Instant,
    last_plyr_pos_ms: u32,
    last_error: String,
    was_playing: bool,
    plyr_ended: bool,
    stat_draws: u64,
    stat_convs: u64,
    stat_conv_ns: u128,
    stat_draw_ns: u128,
    stat_presented: u64,
    stat_drops: u64,
}

impl App {
    /// Publish the playing video's metadata/state to the system media daemon
    /// so Control Center shows the now-playing card only while it is active.
    fn publish_media(&mut self, force: bool) {
        let st = self.player.state();
        let playing_now = st == PlayState::Playing;
        if self.vol_active != playing_now {
            self.vol_active = playing_now;
            browser_ui::media_volume_set_active(playing_now);
        }
        let st_str = match st {
            PlayState::Playing => "play",
            PlayState::Paused => "pause",
            PlayState::Stopped => "stop",
        };
        if st == PlayState::Stopped {
            if let Some(mut s) = self.session.take() {
                s.state("stop", 0);
                s.close();
            }
            self.pub_key = "stop".into();
            return;
        }
        let mut title = self.title.clone();
        if let Some(dot) = title.rfind('.') {
            if dot > 0 {
                title.truncate(dot);
            }
        }
        if title.trim().is_empty() {
            title = "Video".into();
        }
        let dur = (self.player.duration_us() / 1000).max(0);
        let pos = (self.now_pos() / 1000).max(0);
        let key = format!("{}|{}", title, st_str);
        if force || self.pub_key != key || self.session.is_none() {
            if self.session.is_none() {
                self.session = MediaSession::open("nova-video");
            }
            if let Some(s) = self.session.as_mut() {
                s.meta("title", &title);
                s.meta("artist", "Video");
                s.meta("album", "");
                s.dur_ms(dur);
                s.state(st_str, pos);
            }
            self.pub_key = key;
            self.pub_at = Instant::now();
        } else if self.pub_at.elapsed() >= Duration::from_millis(1000) {
            if let Some(s) = self.session.as_mut() {
                s.state(st_str, pos);
            }
            self.pub_at = Instant::now();
        }
    }

    fn media_command(&mut self, cmd: &str) {
        match cmd {
            "toggle" => self.toggle_play(),
            "play" => {
                if self.player.state() == PlayState::Paused {
                    self.player.resume();
                    self.plyr.play();
                    self.want_paused_frame = false;
                    self.anchor_at = Instant::now();
                    self.show_ui();
                }
            }
            "pause" => {
                if self.player.state() == PlayState::Playing {
                    self.reanchor();
                    self.player.pause();
                    self.plyr.pause();
                    self.show_ui();
                }
            }
            _ => {}
        }
    }

    fn speed_pct(&self) -> i64 {
        SPEED_PCTS[self.speed_idx] as i64
    }

    fn now_pos(&self) -> i64 {
        // Use a monotonic wallclock clock for video presentation: the
        // audio thread advances its shared position as it feeds aplay
        // (including pipe/ALSA buffering), which is bursty and can lead
        // real playback. Anchors are reset on pause/resume/seek and
        // speed changes, so the clock stays aligned with actual output.
        if !self.clock_started {
            return self.anchor_pos;
        }
        match self.player.state() {
            PlayState::Playing => {
                let el = self.anchor_at.elapsed().as_micros() as i64;
                let mut p = self.anchor_pos + el * self.speed_pct() / 100;
                let dur = self.player.duration_us();
                if dur > 0 && p > dur {
                    p = dur;
                }
                p
            }
            _ => self.paused_pos,
        }
    }

    fn reanchor(&mut self) {
        let p = self.now_pos();
        self.anchor_pos = p;
        self.paused_pos = p;
        self.anchor_at = Instant::now();
    }

    fn show_ui(&mut self) {
        self.ui_visible = true;
        self.last_interact = Instant::now();
        self.plyr.set_controls_visible(true);
        self.need_clear = true;
        self.dirty = true;
    }

    fn hide_ui(&mut self) {
        self.ui_visible = false;
        self.plyr.set_controls_visible(false);
        self.need_clear = true;
        self.dirty = true;
    }

    fn do_seek(&mut self, target_us: i64) {
        let dur = self.player.duration_us();
        let t = target_us.clamp(0, dur.max(0));
        self.player.seek_us(t);
        self.queue.clear();
        self.clock_started = true;
        self.want_paused_frame = self.player.state() == PlayState::Paused;
        self.plyr_ended = false;
        self.plyr.seek_to((t.max(0) / 1000) as u32);
        if self.player.state() == PlayState::Playing {
            self.plyr.play();
        }
        self.reanchor_at(t);
        self.show_ui();
    }

    fn reanchor_at(&mut self, pos: i64) {
        self.anchor_pos = pos;
        self.paused_pos = pos;
        self.anchor_at = Instant::now();
    }

    fn toggle_play(&mut self) {
        match self.player.state() {
            PlayState::Playing => {
                self.reanchor();
                self.player.pause();
                self.plyr.pause();
            }
            PlayState::Paused => {
                self.player.resume();
                self.plyr.play();
                self.want_paused_frame = false;
                self.anchor_at = Instant::now();
            }
            PlayState::Stopped => {
                self.do_seek(0);
                self.player.resume();
                self.plyr.play();
                self.anchor_at = Instant::now();
                return;
            }
        }
        self.show_ui();
    }

    /// Compute dst/src rects for the current frame+zoom+pan.
    /// Returns (dst_x, dst_y, dst_w, dst_h, view) for the visible part.
    fn view_rect(&self, f: &VideoFrameData) -> (i32, i32, i32, i32, View) {
        let rot = self.player.rotation();
        let (disp_w, disp_h) = display_size(f, rot);
        let scale0 = (w() as f32 / disp_w).min(h() as f32 / disp_h);
        let bw = disp_w * scale0 * self.zoom;
        let bh = disp_h * scale0 * self.zoom;
        let rx = (w() as f32 - bw) / 2.0 + self.pan_x;
        let ry = (h() as f32 - bh) / 2.0 + self.pan_y;
        let vx0 = rx.max(0.0);
        let vy0 = ry.max(0.0);
        let vx1 = (rx + bw).min(w() as f32);
        let vy1 = (ry + bh).min(h() as f32);
        let scale = scale0 * self.zoom;
        let sx0 = (vx0 - rx) / scale;
        let sy0 = (vy0 - ry) / scale;
        let sw = ((vx1 - vx0) / scale).max(1.0);
        let sh = ((vy1 - vy0) / scale).max(1.0);
        let view = View {
            src_x: sx0,
            src_y: sy0,
            src_w: sw,
            src_h: sh,
            rotation: rot,
            full_range: matches!(
                f.format,
                ff::PF_YUVJ420P | ff::PF_YUVJ422P | ff::PF_YUVJ444P
            ),
            bt709: f.color_space == ff::COL_BT709,
        };
        (
            vx0.round() as i32,
            vy0.round() as i32,
            (vx1 - vx0).round().max(1.0) as i32,
            (vy1 - vy0).round().max(1.0) as i32,
            view,
        )
    }

    fn clamp_pan(&mut self, f: &VideoFrameData) {
        if self.zoom <= 1.01 {
            self.pan_x = 0.0;
            self.pan_y = 0.0;
            return;
        }
        let rot = self.player.rotation();
        let (disp_w, disp_h) = display_size(f, rot);
        let scale0 = (w() as f32 / disp_w).min(h() as f32 / disp_h);
        let bw = disp_w * scale0 * self.zoom;
        let bh = disp_h * scale0 * self.zoom;
        // Keep at least 30% of the rect on screen.
        let mx = (bw * 0.7 - w() as f32 / 2.0).max(0.0);
        let my = (bh * 0.7 - h() as f32 / 2.0).max(0.0);
        self.pan_x = self.pan_x.clamp(-mx, mx);
        self.pan_y = self.pan_y.clamp(-my, my);
    }

    fn draw(&mut self) {
        let draw_t0 = Instant::now();
        let st = self.player.state();
        let ended = self.player.ended();
        let controls_shown =
            self.plyr.controls_visible() || st != PlayState::Playing;
        let mut clear = self.need_clear || controls_shown;
        if let Some(f) = self.frame.take() {
            if self.video_dirty {
                self.clamp_pan(&f);
                let (dx, dy, dw, dh, view) = self.view_rect(&f);
                let conv_t0 = Instant::now();
                convert(&f, &view, dw, dh, &mut self.rgb);
                self.stat_convs += 1;
                self.stat_conv_ns += conv_t0.elapsed().as_nanos();
                let rect = (dx, dy, dw, dh);
                if self.video_rect != Some(rect) {
                    clear = true;
                }
                self.video_rect = Some(rect);
                self.video_dirty = false;
            }
            if clear {
                browser_ui::fill(0, 0, w(), h(), 0x000000);
            }
            if let Some((dx, dy, dw, dh)) = self.video_rect {
                if dw > 0 && dh > 0 && !self.rgb.is_empty() {
                    browser_ui::blit(dx, dy, dw, dh, &self.rgb, dw, dh);
                }
            }
            self.frame = Some(f);
        } else if clear {
            browser_ui::fill(0, 0, w(), h(), 0x000000);
        }
        // While chrome is hidden and the video rect is unchanged, the next
        // frame only needs to blit over the same rectangle; black bars and
        // the rest of the screen are already correct. The next chrome draw
        // clears again, and this flag makes the first draw after hiding
        // erase the old overlay.
        self.need_clear = controls_shown;
        if controls_shown {
            self.draw_controls(st, ended);
        }
        let err = self.player.error();
        if !err.is_empty() && self.frame.is_none() {
            let t = trunc(&err, 3, w() - dp(48));
            tx((w() - tw(3, &t)) / 2, h() / 2 - dp(10), 3, 0xFF8A80, &t);
        }
        browser_ui::present();
        self.stat_draws += 1;
        self.stat_draw_ns += draw_t0.elapsed().as_nanos();
        self.dirty = false;
    }

    fn gradient_bar(&self, y0: i32, hh: i32, top_dark: bool) {
        // Faux-translucent gradient: solid rows fading from dark.
        // 64 steps keep banding invisible at panel resolution.
        let steps = 64;
        for i in 0..steps {
            let f = i as f32 / steps as f32;
            let fade = if top_dark { 1.0 - f } else { f };
            let v = 0x0A + (fade * 0x26 as f32) as u32;
            let c = (v << 16) | (v << 8) | v;
            let y = if top_dark {
                y0 + (i * hh) / steps
            } else {
                y0 + hh - ((i + 1) * hh) / steps
            };
            browser_ui::fill(0, y, w(), (hh / steps) + 1, c);
        }
    }

    fn draw_controls(&self, st: PlayState, ended: bool) {
        let paused = st != PlayState::Playing;
        // top bar
        self.gradient_bar(0, dp(56), true);
        tx(dp(14), dp(15), 3, INK, &trunc(&self.title, 3, w() - dp(170)));
        // speed pill (top-right)
        let sp = self.speed_pct();
        let label = if sp == 100 {
            "1x".to_string()
        } else if sp % 100 == 0 {
            format!("{}x", sp / 100)
        } else {
            format!("{}x", sp as f32 / 100.0)
        };
        let pw = tw(3, &label) + dp(24);
        let px = w() - dp(12) - pw;
        browser_ui::rrect(px, dp(11), pw, dp(28), dp(14), 0x5A5A5A);
        tx(px + dp(12), dp(16), 3, INK, &label);

        // center big play (paused / ended)
        if paused {
            let cx = w() / 2;
            let cy = h() / 2;
            browser_ui::disc(cx, cy, dp(38), 0xB3000000);
            let s = dp(16);
            browser_ui::line(cx - dp(8), cy - s, cx - dp(8), cy + s, dp(5), INK);
            browser_ui::line(cx - dp(8), cy - s, cx + dp(18), cy, dp(5), INK);
            browser_ui::line(cx - dp(8), cy + s, cx + dp(18), cy, dp(5), INK);
        }

        // flash message
        if let Some((msg, at)) = &self.flash {
            if at.elapsed() < Duration::from_millis(600) {
                let mw = tw(4, msg) + dp(32);
                let fx = (w() - mw) / 2;
                let fy = h() * 58 / 100;
                browser_ui::rrect(fx, fy, mw, dp(34), dp(17), 0xB3000000);
                tx(fx + dp(16), fy + dp(7), 4, INK, msg);
            }
        }

        // bottom bar
        let bh = dp(66);
        let by = h() - bh;
        self.gradient_bar(by, bh, false);
        let pos = self.now_pos();
        let dur = self.player.duration_us();
        let frac = if dur > 0 {
            (pos as f32 / dur as f32).clamp(0.0, 1.0)
        } else {
            0.0
        };
        // play/pause (bottom-left)
        let pcx = dp(30);
        let pcy = by + bh - dp(33);
        if st == PlayState::Playing {
            browser_ui::fill(pcx - dp(8), pcy - dp(11), dp(6), dp(22), INK);
            browser_ui::fill(pcx + dp(3), pcy - dp(11), dp(6), dp(22), INK);
        } else {
            browser_ui::line(pcx - dp(6), pcy - dp(12), pcx - dp(6), pcy + dp(12), dp(4), INK);
            browser_ui::line(pcx - dp(6), pcy - dp(12), pcx + dp(12), pcy, dp(4), INK);
            browser_ui::line(pcx - dp(6), pcy + dp(12), pcx + dp(12), pcy, dp(4), INK);
        }
        let cur = fmt_us(pos);
        let durs = fmt_us(dur);
        tx(dp(56), pcy - dp(10), 3, SUB, &cur);
        let seek_x = dp(104);
        let seek_w = w() - seek_x - tw(3, &durs) - dp(24);
        let sy = pcy - dp(2);
        browser_ui::fill(seek_x, sy - dp(1), seek_w, dp(4), 0x595959);
        browser_ui::fill(seek_x, sy - dp(1), (seek_w as f32 * frac) as i32, dp(4), RED);
        browser_ui::disc(seek_x + (seek_w as f32 * frac) as i32, sy, dp(7), RED);
        tx(seek_x + seek_w + dp(12), pcy - dp(10), 3, SUB, &durs);
        let _ = ended;
    }

    fn seekbar_rect(&self) -> (i32, i32, i32, i32) {
        // (x, y, w, h) touch zone (generous)
        let dur_s = fmt_us(self.player.duration_us());
        let seek_x = dp(104);
        let seek_w = w() - seek_x - tw(3, &dur_s) - dp(24);
        let by = h() - dp(66);
        (seek_x, by + dp(8), seek_w, dp(50))
    }

    fn tap(&mut self, x: i32, y: i32) {
        // speed pill
        let sp_label_w = dp(60);
        if y < dp(56) && x > w() - dp(12) - sp_label_w - dp(30) {
            // Anchor at the old speed first so changing speed does not
            // retroactively scale elapsed playback time.
            self.reanchor();
            self.speed_idx = (self.speed_idx + 1) % SPEED_PCTS.len();
            let pct = SPEED_PCTS[self.speed_idx];
            self.player.set_speed_pct(pct);
            self.plyr.set_speed_milli(pct * 10);
            self.anchor_at = Instant::now();
            self.show_ui();
            return;
        }
        // seekbar
        let (sx, sy, sw, sh) = self.seekbar_rect();
        if x >= sx && x <= sx + sw && y >= sy && y <= sy + sh {
            self.scrub_to(x);
            return;
        }
        // small play/pause (bottom-left)
        let by = h() - dp(66);
        if x < dp(56) && y > by {
            self.toggle_play();
            return;
        }
        // center big play when paused/ended
        if self.player.state() != PlayState::Playing
            && (x - w() / 2).abs() < dp(50)
            && (y - h() / 2).abs() < dp(50)
        {
            self.toggle_play();
            return;
        }
        // gesture area: double-tap sides seek, center toggles play;
        // single tap toggles chrome.
        let zone = if x < w() / 3 {
            0
        } else if x > 2 * w() / 3 {
            2
        } else {
            1
        };
        let now = Instant::now();
        if let Some((t, z)) = self.last_tap {
            if z == zone && now.duration_since(t) < Duration::from_millis(320) {
                self.last_tap = None;
                match zone {
                    0 => {
                        self.do_seek_relative(-10_000_000);
                        self.flash = Some(("-10s".into(), now));
                    }
                    2 => {
                        self.do_seek_relative(10_000_000);
                        self.flash = Some(("+10s".into(), now));
                    }
                    _ => self.toggle_play(),
                }
                self.dirty = true;
                return;
            }
        }
        self.last_tap = Some((now, zone));
        if self.player.state() == PlayState::Paused {
            self.toggle_play();
        } else if self.ui_visible {
            self.hide_ui();
        } else {
            self.show_ui();
        }
    }

    fn do_seek_relative(&mut self, delta_us: i64) {
        let t = self.now_pos() + delta_us;
        self.do_seek(t);
    }

    fn scrub_to(&mut self, x: i32) {
        let (sx, _sy, sw, _sh) = self.seekbar_rect();
        let dur = self.player.duration_us();
        if dur <= 0 || sw <= 0 {
            return;
        }
        let frac = ((x - sx) as f64 / sw as f64).clamp(0.0, 1.0);
        self.do_seek((frac * dur as f64) as i64);
    }

    fn drag(&mut self, x: i32, y: i32) {
        let (sx, sy, sw, sh) = self.seekbar_rect();
        if x >= sx - dp(10) && x <= sx + sw + dp(10) && y >= sy && y <= sy + sh {
            self.scrub_to(x);
            self.drag_prev = Some((x, y));
            return;
        }
        if self.zoom > 1.02 {
            if let Some((px, py)) = self.drag_prev {
                self.pan_x += (x - px) as f32;
                self.pan_y += (y - py) as f32;
                self.video_dirty = true;
                self.dirty = true;
            }
        }
        self.drag_prev = Some((x, y));
        self.show_ui();
    }

    fn pinch(&mut self) {
        let d2 = browser_ui::pinch_dist2();
        let base = browser_ui::pinch_base_dist2();
        if d2 <= 0 || base <= 0 {
            return;
        }
        if base != self.pinch_base {
            self.pinch_base = base;
            self.pinch_start_zoom = self.zoom;
        }
        let f = (d2 as f32 / base as f32).sqrt();
        self.zoom = (self.pinch_start_zoom * f).clamp(1.0, 4.0);
        if self.zoom <= 1.01 {
            self.zoom = 1.0;
            self.pan_x = 0.0;
            self.pan_y = 0.0;
        }
        self.video_dirty = true;
        self.dirty = true;
        self.show_ui();
    }

    fn debug_cmd(&mut self) {
        let path = "/opt/state/debug/appcmd";
        let Ok(mut f) = File::open(path) else { return };
        let mut s = String::new();
        if f.read_to_string(&mut s).is_err() {
            return;
        }
        let _ = std::fs::remove_file(path);
        let s = s.trim();
        if let Some(rest) = s.strip_prefix("tap ") {
            let nums: Vec<i32> = rest
                .split_whitespace()
                .filter_map(|t| t.parse().ok())
                .collect();
            if nums.len() == 2 {
                self.tap(nums[0], nums[1]);
            }
        } else if s == "quit" {
            self.running = false;
        }
    }
}

/// Suspend into the shell handoff (Control Center overlay, Home, Recents)
/// preserving the decoder, playback position, zoom/pan and media session.
fn suspend_handoff(app: &mut App, dest: &str) {
    app.reanchor();
    app.publish_media(true);
    let _ = std::fs::write("/opt/state/after_app", format!("{dest}\n"));
    unsafe {
        sync();
    }
    if dest == "control" {
        browser_ui::save_backdrop();
    }
    if app.vol_active {
        app.vol_active = false;
        browser_ui::media_volume_set_active(false);
    }
    browser_ui::release();
    unsafe {
        raise(SIGSTOP);
    }
    let mut ok = false;
    for _ in 0..60 {
        if browser_ui::init() {
            ok = true;
            break;
        }
        std::thread::sleep(Duration::from_millis(50));
    }
    if !ok {
        std::process::exit(1);
    }
    browser_ui::drain();
    app.publish_media(true);
    app.reanchor();
    app.dirty = true;
}

fn main() {
    let arg = std::env::args().nth(1).unwrap_or_default();
    if arg.is_empty() {
        std::process::exit(2);
    }
    if !browser_ui::init() {
        std::process::exit(1);
    }
    browser_ui::splash("Trình phát video", "Đang mở video...", 20);
    nova_media::set_audio_processor(Some(media_audio_process));
    let player = match VideoPlayer::open(&arg) {
        Ok(p) => p,
        Err(e) => {
            browser_ui::fill(0, 0, w(), h(), 0);
            let t = trunc(&e, 3, w() - dp(48));
            tx((w() - tw(3, &t)) / 2, h() / 2 - dp(10), 3, 0xFF8A80, &t);
            browser_ui::present();
            browser_ui::wait(2500);
            browser_ui::release();
            std::process::exit(1);
        }
    };
    let mut plyr_model = plyr::Player::new();
    let _ = plyr_model.initialize(&arg, "", "", "", "video", plyr::ALL_CONTROLS);
    plyr_model.ready();
    plyr_model.set_duration((player.duration_us() / 1000).max(0) as u32);
    plyr_model.set_speed_milli(1000);
    plyr_model.play();
    let mut app = App {
        player,
        title: base_name(&arg).to_string(),
        frame: None,
        queue: VecDeque::new(),
        rgb: Vec::new(),
        video_dirty: true,
        video_rect: None,
        need_clear: true,
        zoom: 1.0,
        pan_x: 0.0,
        pan_y: 0.0,
        pinch_base: 0,
        pinch_start_zoom: 1.0,
        ui_visible: true,
        last_interact: Instant::now(),
        speed_idx: 2,
        anchor_at: Instant::now(),
        anchor_pos: 0,
        paused_pos: 0,
        clock_started: false,
        want_paused_frame: false,
        last_tap: None,
        flash: None,
        drag_prev: None,
        running: true,
        dirty: true,
        session: None,
        pub_key: String::new(),
        pub_at: Instant::now(),
        vol_active: false,
        plyr: plyr_model,
        last_ui_redraw: Instant::now(),
        last_plyr_sync: Instant::now(),
        last_plyr_pos_ms: 0,
        last_error: String::new(),
        was_playing: true,
        plyr_ended: false,
        stat_draws: 0,
        stat_convs: 0,
        stat_conv_ns: 0,
        stat_draw_ns: 0,
        stat_presented: 0,
        stat_drops: 0,
    };
    app.publish_media(true);
    let stats_start = Instant::now();
    let mut stats_last = Instant::now();
    let mut stats_presented_last: u64 = 0;

    const FRAME_LEAD_US: i64 = 15_000;
    const QUEUE_MAX: usize = 6;
    while app.running {
        let (mut x, mut y) = (0, 0);
        let ev = browser_ui::poll(&mut x, &mut y);
        if browser_ui::volume_tick() {
            app.dirty = true;
        }
        let cmds = app
            .session
            .as_mut()
            .map(|s| s.poll_cmds())
            .unwrap_or_default();
        if app.session.as_ref().map(|s| s.is_dead()).unwrap_or(false) {
            app.session = None;
            app.pub_key.clear();
        }
        for cmd in cmds {
            app.media_command(&cmd);
        }
        match ev {
            browser_ui::EV_TAP => {
                app.drag_prev = None;
                app.tap(x, y);
            }
            browser_ui::EV_DRAG => {
                app.drag(x, y);
            }
            browser_ui::EV_PINCH => {
                app.pinch();
            }
            browser_ui::EV_GESTURE => {
                let g = browser_ui::gesture();
                if g == browser_ui::G_NOTIF {
                    suspend_handoff(&mut app, "control");
                } else if g == browser_ui::G_HOME {
                    suspend_handoff(&mut app, "home");
                } else if g == browser_ui::G_RECENTS || g == browser_ui::G_APP_SWITCH {
                    suspend_handoff(&mut app, "recents");
                } else if g == browser_ui::G_APP_PREV {
                    suspend_handoff(&mut app, "prev");
                } else if g == browser_ui::G_APP_NEXT {
                    suspend_handoff(&mut app, "next");
                } else if g == browser_ui::G_BACK {
                    app.running = false;
                }
            }
            browser_ui::EV_KEY => {
                if x == 116 {
                    app.running = false;
                }
            }
            _ => {}
        }
        let st = app.player.state();

        // Sync the Plyr state machine with native decoder transitions.
        if st == PlayState::Playing {
            app.was_playing = true;
            app.plyr_ended = false;
        } else if st == PlayState::Paused {
            app.was_playing = false;
        } else if app.was_playing && app.player.ended() && !app.plyr_ended {
            app.was_playing = false;
            app.plyr_ended = true;
            let dur = app.player.duration_us().max(0);
            app.paused_pos = dur;
            app.anchor_pos = dur;
            app.plyr.ended();
            app.dirty = true;
        }
        let err = app.player.error();
        if err != app.last_error {
            app.last_error = err.clone();
            if !err.is_empty() {
                app.plyr.fail(&err);
                app.dirty = true;
            }
        }
        app.publish_media(false);

        // Pull decoded frames into the local presentation queue. Keeping
        // a small FIFO (instead of the old single "latest" slot) lets the
        // UI pace frames to their pts without discarding future ones.
        if st == PlayState::Playing
            || app.frame.is_none()
            || app.want_paused_frame
        {
            while app.queue.len() < QUEUE_MAX {
                match app.player.poll_frame() {
                    Some(f) => app.queue.push_back(f),
                    None => break,
                }
            }
        }
        let pos = app.now_pos();
        let mut picked: Option<VideoFrameData> = None;
        if st == PlayState::Playing {
            while let Some(front) = app.queue.front() {
                if front.pts_us < 0 || front.pts_us <= pos + FRAME_LEAD_US {
                    let f = app.queue.pop_front().unwrap();
                    if picked.is_some() {
                        app.stat_drops += 1;
                    }
                    picked = Some(f);
                } else {
                    break;
                }
            }
        } else if app.want_paused_frame && st == PlayState::Paused {
            // Seek while paused: show the decoded target frame once.
            if let Some(f) = app.queue.pop_front() {
                picked = Some(f);
                app.want_paused_frame = false;
            }
        } else if app.frame.is_none() {
            picked = app.queue.pop_front();
        }
        if let Some(f) = picked {
            if !app.clock_started {
                // Start the presentation clock at the first frame's pts so
                // decoder startup time does not look like a huge A/V delay
                // (which used to drop the first ~20 frames).
                app.clock_started = true;
                app.anchor_pos = f.pts_us.max(0);
                app.paused_pos = app.anchor_pos;
                app.anchor_at = Instant::now();
            }
            app.frame = Some(f);
            app.video_dirty = true;
            app.stat_presented += 1;
            app.dirty = true;
        }

        // Auto-hide chrome while playing; redraw controls a few times a
        // second so the seek bar advances without converting the frame.
        if app.plyr.controls_visible()
            && st == PlayState::Playing
            && app.last_interact.elapsed() > Duration::from_secs(3)
        {
            app.ui_visible = false;
            app.plyr.set_controls_visible(false);
            app.need_clear = true;
            app.dirty = true;
        }
        if app.ui_visible
            && st == PlayState::Playing
            && app.last_ui_redraw.elapsed() >= Duration::from_millis(100)
        {
            app.last_ui_redraw = Instant::now();
            app.dirty = true;
        }
        if let Some((_, at)) = &app.flash {
            if at.elapsed() >= Duration::from_millis(700) {
                app.flash = None;
                app.dirty = true;
            }
        }
        if app.last_plyr_sync.elapsed() >= Duration::from_millis(250) {
            let ms = (app.now_pos() / 1000).max(0).min(u32::MAX as i64) as u32;
            if ms != app.last_plyr_pos_ms {
                app.last_plyr_pos_ms = ms;
                app.plyr.update_position(ms);
            }
            app.last_plyr_sync = Instant::now();
        }
        while let Some(pe) = app.plyr.next_event() {
            match pe {
                plyr::Event::Error(_) => {}
                plyr::Event::Complete => {}
                _ => {}
            }
        }

        // Only redraw when something actually changed (new frame, UI
        // timer, touch). Conversion is cached and only re-run when the
        // video view (frame/zoom/pan) changed.
        if app.dirty {
            app.draw();
        }
        if std::path::Path::new("/opt/state/debug/want_frame").exists() {
            let _ = std::fs::remove_file("/opt/state/debug/want_frame");
            if app.frame.is_some() || app.dirty {
                app.draw();
            }
            browser_ui::dump_ppm("/opt/state/debug/frame.ppm");
        }
        if std::path::Path::new("/opt/state/debug/video_stats_on").exists()
            && stats_last.elapsed() >= Duration::from_secs(1)
        {
            let win = stats_last.elapsed().as_secs_f64().max(0.001);
            let total = stats_start.elapsed().as_secs_f64().max(0.001);
            let fps_win = (app.stat_presented - stats_presented_last) as f64 / win;
            stats_last = Instant::now();
            stats_presented_last = app.stat_presented;
            let info = app.player.info();
            let fmt = app.frame.as_ref().map(|f| f.format).unwrap_or(-1);
            let s = format!(
                "elapsed_s={:.2}\nfps_1s={:.2}\nfps_avg={:.2}\npresented={}\ndrops={}\ndraws={}\nconvs={}\nconv_avg_ms={:.2}\nconv_total_ms={:.1}\ndraw_avg_ms={:.2}\ndraw_total_ms={:.1}\nw={}\nh={}\nfps_num={}\nfps_den={}\ndur_ms={}\naudio={}\nrotation={}\nfmt={}\npos_ms={}\nstate={:?}\n",
                total, fps_win,
                app.stat_presented as f64 / total,
                app.stat_presented, app.stat_drops,
                app.stat_draws, app.stat_convs,
                if app.stat_convs > 0 { app.stat_conv_ns as f64 / 1e6 / app.stat_convs as f64 } else { 0.0 },
                app.stat_conv_ns as f64 / 1e6,
                if app.stat_draws > 0 { app.stat_draw_ns as f64 / 1e6 / app.stat_draws as f64 } else { 0.0 },
                app.stat_draw_ns as f64 / 1e6,
                info.width, info.height, info.fps_num, info.fps_den,
                info.duration_us / 1000, app.player.has_audio() as i32,
                app.player.rotation(), fmt,
                app.now_pos() / 1000,
                app.player.state() as i32,
            );
            let _ = std::fs::write("/opt/state/debug/video_stats.txt", s);
        }

        // Sleep only until the next frame deadline (capped for touch
        // responsiveness) or wait briefly for new decoded frames.
        let wait_ms: i32 = if !app.running {
            0
        } else if st == PlayState::Playing {
            match app.queue.front() {
                Some(f) if f.pts_us >= 0 => {
                    let delta = f.pts_us - FRAME_LEAD_US - app.now_pos();
                    if delta > 0 {
                        ((delta + 999) / 1000).clamp(1, 16) as i32
                    } else {
                        1
                    }
                }
                _ => 4,
            }
        } else {
            16
        };
        if ev == 0 {
            app.debug_cmd();
            if app.running && wait_ms > 0 {
                browser_ui::wait(wait_ms);
            }
        }
    }
    if let Some(mut s) = app.session.take() {
        s.state("stop", 0);
        s.close();
    }
    if app.vol_active {
        browser_ui::media_volume_set_active(false);
    }
    drop(app.player);
    browser_ui::release();
}
