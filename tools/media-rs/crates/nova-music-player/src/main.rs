//! nova-music-player — standalone local-audio player UI (Rust).
//!
//! Built on the UI-independent `nova-media` library (mpg123 remote
//! mode for MP3, aplay for WAV). The playlist is every audio file in
//! the same folder as the tapped file, sorted by name, starting at
//! the tapped file. Launched by NovaFiles when an audio file is
//! tapped; Files releases the display before exec'ing this and
//! re-acquires it on exit.
//!
//! Presentation: a rounded modal card over the track's embedded cover
//! art (plain near-black when the file has none), ID3 title/artist,
//! a waveform progress bar, times, and transport controls (shuffle /
//! prev / play-pause / next / favourite). Local playback only — web
//! audio in the browser uses JS/HTML5, not this binary.

use nova_media::{read_meta, Meta, MusicPlayer, MusicState, Repeat};
use std::fs::File;
use std::io::Read;
use std::time::Instant;

fn dp(v: i32) -> i32 {
    browser_ui::dp(v)
}
fn w() -> i32 {
    browser_ui::w()
}
fn h() -> i32 {
    browser_ui::h()
}

// Text size helpers: browser-ui bumps sizes by one step on this 3x
// panel; subtract it back so the numbers below mean what the C player
// used (title 5, body 3).
fn tx(x: i32, y: i32, s: i32, c: u32, t: &str) {
    browser_ui::text(x, y, s - 1, c, t);
}
fn tw(s: i32, t: &str) -> i32 {
    browser_ui::textw(s - 1, t)
}
fn trunc(t: &str, s: i32, maxpx: i32) -> String {
    browser_ui::truncate(s - 1, t, maxpx)
}

const GREEN: u32 = 0x1ED760;
const GREEN_HI: u32 = 0x7CFFB2;
const CARD_DARK: u32 = 0x0B0B0D;
const BTN: u32 = 0x232329;
const INK: u32 = 0xFFFFFF;
const SUB: u32 = 0xB9BDC4;
const TRACK: u32 = 0x3F3F46;

struct Layout {
    margin: i32,
    sbh: i32,
    cx0: i32,
    cy0: i32,
    cw: i32,
    chh: i32,
    pad: i32,
    title_y: i32,
    wave_y: i32,
    wave_h: i32,
    seek_x: i32,
    seek_w: i32,
    cyy: i32,
    bs: i32,
    pcx: i32,
}

fn layout() -> Layout {
    let margin = dp(16);
    let sbh = browser_ui::status_h().max(dp(24));
    let cx0 = margin;
    let cy0 = sbh + dp(68);
    let cw = w() - 2 * margin;
    let chh = h() - cy0 - dp(16);
    let pad = dp(22);
    let title_y = cy0 + chh - dp(214);
    let wave_y = title_y + 16 * 5 + dp(6) + 16 * 3 + dp(14);
    let wave_h = dp(22);
    let cyy = wave_y + wave_h + dp(8) + 16 * 3 + dp(10);
    Layout {
        margin,
        sbh,
        cx0,
        cy0,
        cw,
        chh,
        pad,
        title_y,
        wave_y,
        wave_h,
        seek_x: cx0 + pad,
        seek_w: cw - 2 * pad,
        cyy,
        bs: dp(52),
        pcx: cx0 + cw / 2,
    }
}

fn fmt_ms(ms: i64) -> String {
    let ms = ms.max(0);
    format!("{}:{:02}", ms / 60000, (ms / 1000) % 60)
}

fn is_audio(name: &str) -> bool {
    let n = name.to_ascii_lowercase();
    [".mp3", ".wav", ".ogg", ".flac", ".m4a", ".aac", ".opus"]
        .iter()
        .any(|e| n.ends_with(e))
}

fn base_name(p: &str) -> &str {
    p.rsplit('/').next().unwrap_or(p)
}

// ---------------- favourites ----------------

const FAV_FILE: &str = "/opt/state/music_favorites";

fn fav_lines() -> Vec<String> {
    let mut out = Vec::new();
    if let Ok(mut f) = File::open(FAV_FILE) {
        let mut s = String::new();
        if f.read_to_string(&mut s).is_ok() {
            for l in s.lines() {
                out.push(l.to_string());
            }
        }
    }
    out
}

fn is_favourite(path: &str) -> bool {
    fav_lines().iter().any(|l| l == path)
}

fn favourite_toggle(path: &str) {
    let lines = fav_lines();
    let found = lines.iter().any(|l| l == path);
    let mut out = String::new();
    for l in &lines {
        if found && l == path {
            continue;
        }
        out.push_str(l);
        out.push('\n');
    }
    if !found {
        out.push_str(path);
        out.push('\n');
    }
    let _ = std::fs::write(FAV_FILE, out);
}

// ---------------- waveform peaks ----------------

fn peaks_build(path: &str) -> Vec<f32> {
    let mut hash: u32 = 2166136261;
    for b in path.bytes() {
        hash ^= b as u32;
        hash = hash.wrapping_mul(16777619);
    }
    let mut tmp = [0f32; 240];
    let mut h = hash;
    for i in 0..240 {
        h = h.wrapping_mul(1664525).wrapping_add(1013904223);
        let v = ((h >> 9) & 0xFFFF) as f32 / 65535.0;
        tmp[i] = 0.18 + 0.82 * v * v;
    }
    let mut peaks = [0f32; 240];
    for i in 0..240usize {
        let a = tmp[i.saturating_sub(1)];
        let b = tmp[i];
        let c = tmp[(i + 1).min(239)];
        peaks[i] = (a + b * 2.0 + c) / 4.0;
    }
    peaks.to_vec()
}

// ---------------- cover background ----------------

fn build_cover_bg(meta: &Meta, cw: i32, chh: i32) -> Option<Vec<u8>> {
    let bytes = meta.cover.as_ref()?;
    let (rgb, sw, sh) = browser_ui::decode_jpeg(bytes)?;
    if sw <= 0 || sh <= 0 || cw <= 0 || chh <= 0 {
        return None;
    }
    let rad = dp(36);
    let scale = (cw as f32 / sw as f32).max(chh as f32 / sh as f32);
    let crop_w = ((cw as f32 / scale) as i32).max(1);
    let crop_h = ((chh as f32 / scale) as i32).max(1);
    let ox = (sw - crop_w) / 2;
    let oy = (sh - crop_h) / 2;
    let mut out = vec![0u8; (cw * chh * 4) as usize];
    for dy in 0..chh {
        let is_corner = dy < rad || dy >= chh - rad;
        let shade = 158 - dy * 70 / (chh - 1).max(1);
        let sy = oy + dy * crop_h / chh;
        for dx in 0..cw {
            let o = ((dy * cw + dx) * 4) as usize;
            if is_corner {
                let cx = dx.min(cw - 1 - dx);
                if cx < rad {
                    let cyy = dy.min(chh - 1 - dy);
                    let ddx = (rad - cx) as f32;
                    let ddy = (rad - cyy) as f32;
                    if ddx * ddx + ddy * ddy > (rad as f32) * (rad as f32) {
                        continue; // alpha 0 outside the rounded corner
                    }
                }
            }
            let sx = ox + dx * crop_w / cw;
            let si = (((sy * sw + sx) * 3).max(0)) as usize;
            if si + 2 >= rgb.len() {
                continue;
            }
            out[o] = (rgb[si] as i32 * shade / 255) as u8;
            out[o + 1] = (rgb[si + 1] as i32 * shade / 255) as u8;
            out[o + 2] = (rgb[si + 2] as i32 * shade / 255) as u8;
            out[o + 3] = 255;
        }
    }
    Some(out)
}

fn note_glyph(cx: i32, cy: i32, sz: i32, col: u32) {
    let r = sz / 3;
    let t = (sz / 18).max(2);
    browser_ui::line(cx - r, cy - r, cx - r, cy + r / 2, t, col);
    browser_ui::line(cx + r, cy - r - sz / 9, cx + r, cy + r / 2, t, col);
    browser_ui::line(cx - r, cy - r, cx + r, cy - r - sz / 9, t, col);
    browser_ui::disc(cx - r, cy + r / 2 + sz / 7, sz / 6, col);
    browser_ui::disc(cx + r, cy + r / 2 + sz / 7, sz / 6, col);
}

// ---------------- app ----------------

struct App {
    player: MusicPlayer,
    tracks: Vec<String>,
    order: Vec<usize>,
    order_pos: usize,
    shuffle_on: bool,
    meta: Meta,
    peaks: Vec<f32>,
    cover_bg: Option<Vec<u8>>,
    shown_index: i32,
    running: bool,
    dirty: bool,
}

impl App {
    fn order_build(&mut self, shuffle: bool) {
        self.order = (0..self.tracks.len()).collect();
        if shuffle && self.tracks.len() > 1 {
            let mut h = ((std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_secs())
                .unwrap_or(0)
                ^ std::process::id() as u64) as u32)
                .wrapping_add(1);
            for i in (1..self.order.len()).rev() {
                h = h.wrapping_mul(1664525).wrapping_add(1013904223);
                let j = ((h >> 16) as usize) % (i + 1);
                self.order.swap(i, j);
            }
        }
    }

    fn play_at(&mut self, pos: usize) -> Result<(), String> {
        if pos >= self.tracks.len() {
            return Err("no track".into());
        }
        self.order_pos = pos;
        self.player.play(self.order[pos] as i32)
    }

    fn load_track_ui(&mut self, idx: i32) {
        if idx < 0 {
            return;
        }
        let path = match self.player.path(idx) {
            Some(p) => p,
            None => return,
        };
        self.meta = read_meta(&path);
        self.peaks = peaks_build(&path);
        let l = layout();
        self.cover_bg = build_cover_bg(&self.meta, l.cw, l.chh);
        self.shown_index = idx;
        self.dirty = true;
    }

    fn draw(&mut self) {
        let pal = browser_ui::palette(browser_ui::system_dark());
        let l = layout();
        browser_ui::fill(0, 0, w(), h(), pal.bg);
        browser_ui::status(pal.text, pal.text2);

        // back chevron (points left)
        browser_ui::line(
            l.margin + dp(16),
            l.sbh + dp(28),
            l.margin + dp(6),
            l.sbh + dp(40),
            dp(3),
            pal.text,
        );
        browser_ui::line(
            l.margin + dp(6),
            l.sbh + dp(40),
            l.margin + dp(16),
            l.sbh + dp(52),
            dp(3),
            pal.text,
        );

        // card background
        if let Some(bg) = &self.cover_bg {
            browser_ui::blit_rgba(l.cx0, l.cy0, l.cw, l.chh, bg, l.cw, l.chh);
        } else {
            browser_ui::rrect(l.cx0, l.cy0, l.cw, l.chh, dp(36), CARD_DARK);
            note_glyph(l.cx0 + l.cw / 2, l.cy0 + l.chh / 2 - dp(60), dp(120), 0x1E1E24);
        }

        // output label + cast glyph
        tx(
            l.cx0 + l.pad,
            l.cy0 + dp(20),
            3,
            0xE8E8EA,
            &trunc("NovaLinux Audio", 3, l.cw - 2 * l.pad - dp(60)),
        );
        let gx = l.cx0 + l.cw - l.pad - dp(28);
        let gy = l.cy0 + dp(22);
        browser_ui::rrect_out(gx - dp(20), gy - dp(3), dp(40), dp(30), dp(5), dp(2), 0xE8E8EA);
        browser_ui::line(gx - dp(12), gy + dp(16), gx - dp(4), gy + dp(8), dp(2), 0xE8E8EA);
        browser_ui::line(gx + dp(6), gy + dp(16), gx + dp(14), gy + dp(8), dp(2), 0xE8E8EA);

        let idx = self.player.index();
        let cur: Option<String> = if idx >= 0 { self.player.path(idx) } else { None };
        let pos = self.player.position_ms();
        let dur = self.player.duration_ms();
        let state = self.player.state();

        let title = if !self.meta.title.is_empty() {
            self.meta.title.clone()
        } else if let Some(c) = &cur {
            base_name(c).to_string()
        } else {
            String::new()
        };
        tx(l.cx0 + l.pad, l.title_y, 5, INK, &trunc(&title, 5, l.cw - 2 * l.pad));
        let sub = if !self.meta.artist.is_empty() && !self.meta.album.is_empty() {
            format!("{} • {}", self.meta.artist, self.meta.album)
        } else if !self.meta.artist.is_empty() {
            self.meta.artist.clone()
        } else {
            self.meta.album.clone()
        };
        if !sub.is_empty() {
            tx(
                l.cx0 + l.pad,
                l.title_y + 16 * 5 + dp(6),
                3,
                SUB,
                &trunc(&sub, 3, l.cw - 2 * l.pad),
            );
        }

        // waveform progress
        let wy = l.wave_y;
        let frac = if dur > 0 {
            (pos as f32 / dur as f32).clamp(0.0, 1.0)
        } else {
            0.0
        };
        browser_ui::fill(l.seek_x, wy + l.wave_h / 2 - dp(1), l.seek_w, dp(2), 0x3A3A40);
        let mut x = 0;
        while x < l.seek_w {
            let pf = if !self.peaks.is_empty() {
                self.peaks[(x as usize * self.peaks.len()) / (l.seek_w.max(1) as usize)]
            } else {
                0.3
            };
            let hh = ((pf * l.wave_h as f32) as i32).max(dp(3));
            let col = if x as f32 / l.seek_w.max(1) as f32 <= frac {
                browser_ui::mix(GREEN, GREEN_HI, (pf * 160.0) as i32)
            } else {
                TRACK
            };
            browser_ui::fill(l.seek_x + x, wy + (l.wave_h - hh) / 2, dp(2), hh, col);
            x += dp(2);
        }
        let kx = l.seek_x + (l.seek_w as f32 * frac) as i32;
        let kcy = wy + l.wave_h / 2;
        browser_ui::disc(kx, kcy, dp(14), browser_ui::mix(CARD_DARK, GREEN, 90));
        browser_ui::disc(kx, kcy, dp(10), GREEN);
        browser_ui::disc(kx, kcy, dp(6), INK);
        tx(l.seek_x, wy + l.wave_h + dp(8), 3, SUB, &fmt_ms(pos));
        let durs = fmt_ms(dur);
        tx(
            l.seek_x + l.seek_w - tw(3, &durs),
            wy + l.wave_h + dp(8),
            3,
            SUB,
            &durs,
        );

        // transport
        let cyy = l.cyy;
        let bcy = cyy + l.bs / 2;
        // shuffle
        {
            let gx = l.cx0 + dp(30);
            let gc = if self.shuffle_on { GREEN } else { 0xC9CDD3 };
            browser_ui::line(gx - dp(14), bcy - dp(10), gx + dp(9), bcy + dp(9), dp(3), gc);
            browser_ui::line(gx + dp(9), bcy + dp(9), gx - dp(2), bcy + dp(14), dp(3), gc);
            browser_ui::line(gx - dp(14), bcy + dp(10), gx + dp(14), bcy - dp(9), dp(3), gc);
            browser_ui::line(gx + dp(14), bcy - dp(9), gx + dp(3), bcy - dp(14), dp(3), gc);
        }
        // prev
        {
            let gx = l.pcx - dp(80);
            browser_ui::disc(gx, bcy, l.bs / 2, BTN);
            browser_ui::line(gx + dp(9), bcy - dp(12), gx + dp(9), bcy + dp(12), dp(4), INK);
            browser_ui::line(gx + dp(9), bcy, gx - dp(12), bcy - dp(10), dp(4), INK);
            browser_ui::line(gx + dp(9), bcy, gx - dp(12), bcy + dp(10), dp(4), INK);
        }
        // next
        {
            let gx = l.pcx + dp(80);
            browser_ui::disc(gx, bcy, l.bs / 2, BTN);
            browser_ui::line(gx - dp(9), bcy - dp(12), gx - dp(9), bcy + dp(12), dp(4), INK);
            browser_ui::line(gx - dp(9), bcy, gx + dp(12), bcy - dp(10), dp(4), INK);
            browser_ui::line(gx - dp(9), bcy, gx + dp(12), bcy + dp(10), dp(4), INK);
        }
        // play/pause
        {
            let pr = dp(42);
            browser_ui::disc(l.pcx, bcy, pr, BTN);
            if state == MusicState::Playing {
                browser_ui::fill(l.pcx - dp(13), bcy - dp(16), dp(9), dp(32), INK);
                browser_ui::fill(l.pcx + dp(4), bcy - dp(16), dp(9), dp(32), INK);
            } else {
                browser_ui::line(l.pcx - dp(10), bcy - dp(17), l.pcx - dp(10), bcy + dp(17), dp(5), INK);
                browser_ui::line(l.pcx - dp(10), bcy - dp(17), l.pcx + dp(16), bcy, dp(5), INK);
                browser_ui::line(l.pcx - dp(10), bcy + dp(17), l.pcx + dp(16), bcy, dp(5), INK);
            }
        }
        // favourite (+)
        {
            let gx = l.cx0 + l.cw - dp(32);
            let fav = cur.as_deref().map(is_favourite).unwrap_or(false);
            let gc = if fav { GREEN } else { 0xC9CDD3 };
            if fav {
                browser_ui::disc(gx, bcy, dp(19), 0x123524);
            } else {
                browser_ui::ring(gx, bcy, dp(19), dp(2), gc);
            }
            browser_ui::line(gx - dp(10), bcy, gx + dp(10), bcy, dp(3), gc);
            browser_ui::line(gx, bcy - dp(10), gx, bcy + dp(10), dp(3), gc);
        }

        let err = self.player.error();
        if !err.is_empty() {
            let ey = cyy + l.bs + dp(14);
            let t = trunc(&err, 3, l.cw - 2 * l.pad);
            tx(l.cx0 + l.pad + (l.cw - 2 * l.pad - tw(3, &t)) / 2, ey, 3, pal.danger, &t);
        }
        browser_ui::present();
        self.dirty = false;
    }

    fn tap(&mut self, x: i32, y: i32) {
        let l = layout();
        if y >= l.sbh && y < l.sbh + dp(56) && x < l.margin + dp(44) {
            self.running = false;
            return;
        }
        if y >= l.wave_y - dp(10) && y < l.wave_y + dp(48) && x >= l.seek_x && x <= l.seek_x + l.seek_w {
            let dur = self.player.duration_ms();
            if dur > 0 {
                let _ = self.player.seek_ms(dur * (x - l.seek_x) as i64 / l.seek_w.max(1) as i64);
                self.dirty = true;
            }
            return;
        }
        if y >= l.cyy && y < l.cyy + l.bs {
            let st = self.player.state();
            if (x - l.pcx).abs() <= dp(42) {
                match st {
                    MusicState::Playing => self.player.pause(),
                    MusicState::Paused => self.player.resume(),
                    MusicState::Stopped => {
                        let _ = self.play_at(self.order_pos);
                    }
                }
                self.dirty = true;
                return;
            }
            if (x - (l.pcx - dp(80))).abs() <= dp(34) {
                if self.tracks.len() > 1 {
                    let n = self.tracks.len();
                    let _ = self.play_at((self.order_pos + n - 1) % n);
                }
                self.dirty = true;
                return;
            }
            if (x - (l.pcx + dp(80))).abs() <= dp(34) {
                if self.tracks.len() > 1 {
                    let n = self.tracks.len();
                    let _ = self.play_at((self.order_pos + 1) % n);
                }
                self.dirty = true;
                return;
            }
            let gx = l.cx0 + dp(30);
            if (x - gx).abs() <= dp(30) {
                self.shuffle_on = !self.shuffle_on;
                self.order_build(self.shuffle_on);
                let cur = self.player.index();
                if cur >= 0 {
                    if let Some(p) = self.order.iter().position(|&i| i as i32 == cur) {
                        self.order_pos = p;
                    }
                }
                self.dirty = true;
                return;
            }
            let fx = l.cx0 + l.cw - dp(32);
            if (x - fx).abs() <= dp(30) {
                if let Some(p) = self.player.path(self.player.index()) {
                    favourite_toggle(&p);
                }
                self.dirty = true;
            }
        }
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
    // playlist: audio siblings of the tapped file, sorted by name
    let (dir, base) = match arg.rfind('/') {
        Some(0) => ("/".to_string(), arg[1..].to_string()),
        Some(i) => (arg[..i].to_string(), arg[i + 1..].to_string()),
        None => (".".to_string(), arg.clone()),
    };
    let mut tracks: Vec<String> = Vec::new();
    if let Ok(rd) = std::fs::read_dir(&dir) {
        for e in rd.flatten() {
            let name = e.file_name().to_string_lossy().into_owned();
            if is_audio(&name) {
                tracks.push(if dir == "/" {
                    format!("/{name}")
                } else {
                    format!("{dir}/{name}")
                });
            }
        }
    }
    if tracks.is_empty() {
        tracks.push(arg.clone());
    }
    tracks.sort_by_key(|p| p.to_ascii_lowercase());
    let start = tracks
        .iter()
        .position(|p| base_name(p) == base)
        .unwrap_or(0);

    let mut player = MusicPlayer::new();
    player.set_playlist(tracks.clone());
    player.set_repeat(Repeat::All);
    let _ = player.play(start as i32);

    let mut app = App {
        player,
        tracks,
        order: Vec::new(),
        order_pos: start,
        shuffle_on: false,
        meta: Meta::default(),
        peaks: Vec::new(),
        cover_bg: None,
        shown_index: -1,
        running: true,
        dirty: true,
    };
    app.order_build(false);
    app.load_track_ui(start as i32);

    let mut last_draw = Instant::now();
    while app.running {
        let (mut x, mut y) = (0, 0);
        let ev = browser_ui::poll(&mut x, &mut y);
        app.player.poll();
        let idx = app.player.index();
        if idx != app.shown_index && idx >= 0 {
            app.load_track_ui(idx);
        }
        match ev {
            browser_ui::EV_TAP => {
                app.tap(x, y);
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
            browser_ui::wait(50);
        }
        if std::path::Path::new("/opt/state/debug/want_frame").exists() {
            let _ = std::fs::remove_file("/opt/state/debug/want_frame");
            browser_ui::dump_ppm("/opt/state/debug/frame.ppm");
        }
        let playing = app.player.state() == MusicState::Playing;
        if playing || app.dirty || last_draw.elapsed() > std::time::Duration::from_secs(1) {
            app.draw();
            last_draw = Instant::now();
        }
    }
    drop(app.player);
    browser_ui::release();
}
