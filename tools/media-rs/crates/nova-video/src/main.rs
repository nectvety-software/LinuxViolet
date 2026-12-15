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

use nova_media::convert::{convert, display_size, View};
use nova_media::video::VideoFrameData;
use nova_media::{ff, PlayState, VideoPlayer};
use std::fs::File;
use std::io::Read;
use std::time::{Duration, Instant};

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

const BAR: u32 = 0x141414;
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
    pending: Option<VideoFrameData>,
    rgb: Vec<u8>,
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
    last_tap: Option<(Instant, i32)>,
    flash: Option<(String, Instant)>,
    drag_prev: Option<(i32, i32)>,
    running: bool,
    dirty: bool,
}

impl App {
    fn speed_pct(&self) -> i64 {
        SPEED_PCTS[self.speed_idx] as i64
    }

    fn now_pos(&self) -> i64 {
        if self.player.has_audio() {
            return self.player.position_us();
        }
        match self.player.state() {
            PlayState::Playing => {
                let el = self.anchor_at.elapsed().as_micros() as i64;
                self.anchor_pos + el * self.speed_pct() / 100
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
        self.dirty = true;
    }

    fn do_seek(&mut self, target_us: i64) {
        let dur = self.player.duration_us();
        let t = target_us.clamp(0, dur.max(0));
        self.player.seek_us(t);
        self.pending = None;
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
            }
            PlayState::Paused => {
                self.player.resume();
                self.anchor_at = Instant::now();
            }
            PlayState::Stopped => {
                self.do_seek(0);
                self.player.resume();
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
        browser_ui::fill(0, 0, w(), h(), 0x000000);
        if let Some(f) = self.frame.take() {
            self.clamp_pan(&f);
            let (dx, dy, dw, dh, view) = self.view_rect(&f);
            convert(&f, &view, dw, dh, &mut self.rgb);
            if dw > 0 && dh > 0 && !self.rgb.is_empty() {
                browser_ui::blit(dx, dy, dw, dh, &self.rgb, dw, dh);
            }
            self.frame = Some(f);
        }
        let st = self.player.state();
        let ended = self.player.ended();
        if self.ui_visible || st != PlayState::Playing {
            self.draw_controls(st, ended);
        }
        let err = self.player.error();
        if !err.is_empty() && self.frame.is_none() {
            let t = trunc(&err, 3, w() - dp(48));
            tx((w() - tw(3, &t)) / 2, h() / 2 - dp(10), 3, 0xFF8A80, &t);
        }
        browser_ui::present();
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
            self.speed_idx = (self.speed_idx + 1) % SPEED_PCTS.len();
            let pct = SPEED_PCTS[self.speed_idx];
            self.player.set_speed_pct(pct);
            self.reanchor();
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
            self.ui_visible = false;
            self.dirty = true;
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

fn main() {
    let arg = std::env::args().nth(1).unwrap_or_default();
    if arg.is_empty() {
        std::process::exit(2);
    }
    if !browser_ui::init() {
        std::process::exit(1);
    }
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
    let mut app = App {
        player,
        title: base_name(&arg).to_string(),
        frame: None,
        pending: None,
        rgb: Vec::new(),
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
        last_tap: None,
        flash: None,
        drag_prev: None,
        running: true,
        dirty: true,
    };

    while app.running {
        let (mut x, mut y) = (0, 0);
        let ev = browser_ui::poll(&mut x, &mut y);
        let st = app.player.state();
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
                if g == browser_ui::G_BACK || g == browser_ui::G_HOME {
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
        if ev == 0 {
            app.debug_cmd();
            browser_ui::wait(16);
        }
        if std::path::Path::new("/opt/state/debug/want_frame").exists() {
            let _ = std::fs::remove_file("/opt/state/debug/want_frame");
            if app.frame.is_some() || app.dirty {
                app.draw();
            }
            browser_ui::dump_ppm("/opt/state/debug/frame.ppm");
        }

        // pull decoded frames (skip pulling while paused to freeze)
        if st == PlayState::Playing || app.frame.is_none() {
            if let Some(f) = app.player.poll_frame() {
                app.pending = Some(f);
            }
        }
        // present when due
        let pos = app.now_pos();
        let due = match &app.pending {
            Some(f) => st != PlayState::Playing || f.pts_us < 0 || f.pts_us <= pos + 60_000,
            None => false,
        };
        if due {
            if let Some(f) = app.pending.take() {
                app.frame = Some(f);
                app.dirty = true;
            }
        }
        // auto-hide chrome
        if app.ui_visible
            && st == PlayState::Playing
            && app.last_interact.elapsed() > Duration::from_secs(3)
        {
            app.ui_visible = false;
            app.dirty = true;
        }
        if app.dirty || st == PlayState::Playing {
            app.draw();
        }
    }
    drop(app.player);
    browser_ui::release();
}
