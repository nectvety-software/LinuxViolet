//! nova-music-player — standalone local-audio player UI (Rust).
//!
//! Built on the UI-independent `nova-media` library (mpg123 remote
//! mode for MP3, aplay for WAV). The playlist is every audio file in
//! the same folder as the tapped file, sorted by name, starting at
//! the tapped file. Launched by NovaFiles when an audio file is
//! tapped; Files releases the display before exec'ing this and
//! re-acquires it on exit.
//!
//! Presentation follows the YouTube Music-style reference: a full-bleed
//! cover background (or a metadata-derived fallback colour), a large
//! rounded album-art square, ID3 title/artist, a thin progress bar, large
//! transport controls, volume and a bottom destination bar. Local playback
//! only — web audio in the browser uses JS/HTML5, not this binary.

use nova_media::{read_meta, Meta, MusicPlayer, MusicState, Repeat};
use nova_media::session::MediaSession;
use std::fs::File;
use std::io::Read;
use std::time::Instant;

extern "C" {
    fn raise(sig: i32) -> i32;
    fn sync();
}
const SIGSTOP: i32 = 19;

fn dp(v: i32) -> i32 {
    browser_ui::dp(v)
}
fn w() -> i32 {
    browser_ui::w()
}
fn h() -> i32 {
    browser_ui::h()
}

fn media_audio_process(samples: &mut [i16], channels: usize) {
    browser_ui::media_volume_process_s16(samples, channels);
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

const INK: u32 = 0xFFFFFF;
const SUB: u32 = 0xB9BDC4;

/* Google Material Icons codepoints (fonts.google.com/icons). */
const IC_ARROW_BACK: u32 = 0xE5C4;
const IC_MORE_VERT: u32 = 0xE5D4;
const IC_FAVORITE: u32 = 0xE87D;
const IC_FAVORITE_BORDER: u32 = 0xE87E;
const IC_EQUALIZER: u32 = 0xE01D;
const IC_SHUFFLE: u32 = 0xE043;
const IC_REPEAT: u32 = 0xE040;
const IC_SKIP_PREV: u32 = 0xE045;
const IC_SKIP_NEXT: u32 = 0xE044;
const IC_PLAY: u32 = 0xE037;
const IC_PAUSE: u32 = 0xE034;
const IC_VOLUME_UP: u32 = 0xE050;
const IC_LYRICS: u32 = 0xEC0B;
const IC_QUEUE_MUSIC: u32 = 0xE03D;
const IC_LIBRARY_MUSIC: u32 = 0xE030;
const IC_MUSIC_NOTE: u32 = 0xE405;

fn ic(cx: i32, cy: i32, size: i32, cp: u32, col: u32) {
    browser_ui::icon(cx, cy, size, cp, col);
}

#[derive(Clone, Copy)]
struct Layout {
    margin: i32,
    sbh: i32,
    ax: i32,
    ay: i32,
    aw: i32,
    ah: i32,
    rad: i32,
    title_y: i32,
    artist_y: i32,
    info_y: i32,
    seek_x: i32,
    seek_y: i32,
    seek_w: i32,
    tcy: i32,
    pcx: i32,
    prev_x: i32,
    next_x: i32,
    shuffle_x: i32,
    repeat_x: i32,
    fav_x: i32,
    fav_y: i32,
    vol_x: i32,
    vol_y: i32,
    vol_w: i32,
}

fn layout() -> Layout {
    let margin = dp(16);
    let sbh = browser_ui::status_h().max(dp(24));
    let ax = margin + dp(8);
    let ay = sbh + dp(58);
    let mut aw = w() - 2 * ax;
    let mut ah = aw;
    let limit = h() - dp(360);
    if ay + ah > limit {
        ah = (limit - ay).max(dp(120));
    }
    if ah < aw {
        aw = ah;
    }
    let title_y = ay + ah + dp(26);
    let artist_y = title_y + 16 * 5 + dp(6);
    let info_y = artist_y + 16 * 3 + dp(16);
    let seek_y = info_y + 16 * 3 + dp(30);
    let tcy = seek_y + dp(92);
    let pcx = w() / 2;
    let vol_y = tcy + dp(54);
    let vol_x = ax + dp(44);
    Layout {
        margin,
        sbh,
        ax,
        ay,
        aw,
        ah,
        rad: dp(12),
        title_y,
        artist_y,
        info_y,
        seek_x: ax,
        seek_y,
        seek_w: aw,
        tcy,
        pcx,
        prev_x: pcx - dp(86),
        next_x: pcx + dp(86),
        shuffle_x: ax + dp(6),
        repeat_x: w() - margin - dp(10),
        fav_x: w() - margin - dp(22) - dp(92),
        fav_y: title_y + dp(36),
        vol_x,
        vol_y,
        vol_w: w() - margin - dp(10) - vol_x,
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

// ---------------- cover background ----------------

struct CoverArt {
    rgb: Vec<u8>,
    sw: i32,
    sh: i32,
    accent: u32,
}

fn hue_color(h: u32, sat: i32, val: i32) -> u32 {
    let c = val * sat / 100;
    let hp = (h % 120) as i32;
    let x = c * (if hp < 60 { hp } else { 120 - hp }) / 60;
    let m = val - c;
    let (r, g, b) = match (h / 60) % 6 {
        0 => (c, x, 0),
        1 => (x, c, 0),
        2 => (0, c, x),
        3 => (0, x, c),
        4 => (x, 0, c),
        _ => (c, 0, x),
    };
    (((r + m) as u32) << 16) | (((g + m) as u32) << 8) | (b + m) as u32
}

fn color_hash(s: &str) -> u32 {
    let mut h: u32 = 2166136261;
    for b in s.bytes() {
        h ^= b as u32;
        h = h.wrapping_mul(16777619);
    }
    hue_color(h % 360, 58, 66)
}

/* Average colour of the cover, lifted so it reads on a dark player. */
fn average_accent(rgb: &[u8], sw: i32, sh: i32) -> u32 {
    let mut r: u64 = 0;
    let mut g: u64 = 0;
    let mut b: u64 = 0;
    let mut n: u64 = 0;
    let mut y = 0;
    while y < sh {
        let mut x = 0;
        while x < sw {
            let i = ((y * sw + x) * 3) as usize;
            if i + 2 < rgb.len() {
                r += rgb[i] as u64;
                g += rgb[i + 1] as u64;
                b += rgb[i + 2] as u64;
                n += 1;
            }
            x += 4;
        }
        y += 4;
    }
    if n == 0 {
        return 0;
    }
    let mut rr = (r / n) as i32;
    let mut gg = (g / n) as i32;
    let mut bb = (b / n) as i32;
    let mx = rr.max(gg).max(bb);
    if mx < 64 {
        let lift = 64 - mx;
        rr += lift;
        gg += lift;
        bb += lift;
    }
    rr += (255 - rr) * 30 / 100;
    gg += (255 - gg) * 30 / 100;
    bb += (255 - bb) * 30 / 100;
    ((rr as u32) << 16) | ((gg as u32) << 8) | bb as u32
}

fn decode_cover(meta: &Meta) -> Option<CoverArt> {
    let bytes = meta.cover.as_ref()?;
    let (rgb, sw, sh) = browser_ui::decode_jpeg(bytes)?;
    if sw <= 0 || sh <= 0 {
        return None;
    }
    let accent = average_accent(&rgb, sw, sh);
    Some(CoverArt {
        rgb,
        sw,
        sh,
        accent,
    })
}

/* Crop-to-fill cover image, with optional rounded corners and a vertical
 * brightness ramp. Produced once per track so drawing is a single blit. */
fn render_cover(c: &CoverArt, cw: i32, chh: i32, rad: i32, top: i32, bottom: i32) -> Vec<u8> {
    if cw <= 0 || chh <= 0 {
        return Vec::new();
    }
    let scale = (cw as f32 / c.sw as f32).max(chh as f32 / c.sh as f32);
    let crop_w = ((cw as f32 / scale) as i32).max(1);
    let crop_h = ((chh as f32 / scale) as i32).max(1);
    let ox = (c.sw - crop_w) / 2;
    let oy = (c.sh - crop_h) / 2;
    let mut out = vec![0u8; (cw * chh * 4) as usize];
    for dy in 0..chh {
        let shade = top + (bottom - top) * dy / (chh - 1).max(1);
        let sy = oy + dy * crop_h / chh;
        for dx in 0..cw {
            if rad > 0 {
                let cx = dx.min(cw - 1 - dx);
                let cy = dy.min(chh - 1 - dy);
                if cx < rad && cy < rad {
                    let ddx = (rad - cx) as f32;
                    let ddy = (rad - cy) as f32;
                    if ddx * ddx + ddy * ddy > (rad as f32) * (rad as f32) {
                        continue;
                    }
                }
            }
            let sx = ox + dx * crop_w / cw;
            let si = ((sy * c.sw + sx) * 3).max(0) as usize;
            if si + 2 >= c.rgb.len() {
                continue;
            }
            let o = ((dy * cw + dx) * 4) as usize;
            out[o] = (c.rgb[si] as i32 * shade / 255) as u8;
            out[o + 1] = (c.rgb[si + 1] as i32 * shade / 255) as u8;
            out[o + 2] = (c.rgb[si + 2] as i32 * shade / 255) as u8;
            out[o + 3] = 255;
        }
    }
    out
}

/* Darken the top/bottom of a generated RGBA background so the app bar and
 * metadata stay readable over bright album art. */
fn darken_top(buf: &mut [u8], wi: i32, end_y: i32, maxdim: i32) {
    let hi = (buf.len() / (wi.max(1) as usize * 4)) as i32;
    let end_y = end_y.clamp(0, hi);
    for y in 0..end_y {
        let t = maxdim * (end_y - y) / end_y.max(1);
        for x in 0..wi {
            let o = ((y * wi + x) * 4) as usize;
            if o + 2 < buf.len() {
                buf[o] = (buf[o] as i32 * (255 - t) / 255) as u8;
                buf[o + 1] = (buf[o + 1] as i32 * (255 - t) / 255) as u8;
                buf[o + 2] = (buf[o + 2] as i32 * (255 - t) / 255) as u8;
            }
        }
    }
}

fn darken_bottom(buf: &mut [u8], wi: i32, start_y: i32, maxdim: i32, hi: i32) {
    let start = start_y.clamp(0, hi);
    for y in start..hi {
        let t = maxdim * (y - start) / (hi - start).max(1);
        for x in 0..wi {
            let o = ((y * wi + x) * 4) as usize;
            if o + 2 < buf.len() {
                buf[o] = (buf[o] as i32 * (255 - t) / 255) as u8;
                buf[o + 1] = (buf[o + 1] as i32 * (255 - t) / 255) as u8;
                buf[o + 2] = (buf[o + 2] as i32 * (255 - t) / 255) as u8;
            }
        }
    }
}

// ---------------- app ----------------

struct App {
    player: MusicPlayer,
    tracks: Vec<String>,
    order: Vec<usize>,
    order_pos: usize,
    shuffle_on: bool,
    repeat: Repeat,
    volume: i32,
    vol_active: bool,
    meta: Meta,
    accent: u32,
    bg: Option<Vec<u8>>,
    art: Option<Vec<u8>>,
    shown_index: i32,
    running: bool,
    dirty: bool,
    session: Option<MediaSession>,
    pub_key: String,
    pub_at: Instant,
}

impl App {
    /// Publish the current track/state to the system media-session daemon so
    /// Control Center shows the now-playing card only while media is active.
    fn publish_media(&mut self, force: bool) {
        let playing_now = self.player.state() == MusicState::Playing;
        if self.vol_active != playing_now {
            self.vol_active = playing_now;
            browser_ui::media_volume_set_active(playing_now);
        }
        let idx = self.player.index();
        if idx < 0 {
            if let Some(mut s) = self.session.take() {
                s.state("stop", 0);
                s.close();
            }
            self.pub_key.clear();
            return;
        }
        let path = self.player.path(idx).unwrap_or_default();
        let base = base_name(&path);
        let mut fallback_artist = String::new();
        let mut title = if !self.meta.title.is_empty() {
            self.meta.title.clone()
        } else {
            base.to_string()
        };
        if self.meta.title.is_empty() {
            if let Some(dot) = title.rfind('.') {
                if dot > 0 {
                    title.truncate(dot);
                }
            }
            if let Some(p) = title.find(" - ") {
                fallback_artist = title[..p].to_string();
                title = title[p + 3..].to_string();
            }
        }
        if title.trim().is_empty() {
            title = "Unknown title".into();
        }
        let artist = if !self.meta.artist.is_empty() {
            self.meta.artist.clone()
        } else if !fallback_artist.trim().is_empty() {
            fallback_artist
        } else {
            "Unknown artist".into()
        };
        let album = self.meta.album.clone();
        let st = self.player.state();
        let st_str = match st {
            MusicState::Playing => "play",
            MusicState::Paused => "pause",
            MusicState::Stopped => "stop",
        };
        if st == MusicState::Stopped {
            if let Some(mut s) = self.session.take() {
                s.state("stop", 0);
                s.close();
            }
            self.pub_key = format!("stop|{}", idx);
            return;
        }
        let pos = self.player.position_ms();
        let dur = self.player.duration_ms();
        let key = format!("{}|{}|{}|{}|{}", idx, title, artist, album, st_str);
        if force || self.pub_key != key || self.session.is_none() {
            if self.session.is_none() {
                self.session = MediaSession::open("nova-music-player");
            }
            if let Some(s) = self.session.as_mut() {
                s.meta("title", &title);
                s.meta("artist", &artist);
                s.meta("album", &album);
                s.dur_ms(dur);
                s.state(st_str, pos);
            }
            self.pub_key = key;
            self.pub_at = Instant::now();
        } else if self.pub_at.elapsed() >= std::time::Duration::from_millis(1000) {
            if let Some(s) = self.session.as_mut() {
                s.state(st_str, pos);
            }
            self.pub_at = Instant::now();
        }
    }

    fn media_command(&mut self, cmd: &str) {
        let n = self.tracks.len();
        match cmd {
            "toggle" => match self.player.state() {
                MusicState::Playing => self.player.pause(),
                MusicState::Paused => self.player.resume(),
                MusicState::Stopped => {
                    let _ = self.play_at(self.order_pos);
                }
            },
            "play" => {
                if self.player.state() == MusicState::Paused {
                    self.player.resume();
                } else if self.player.state() == MusicState::Stopped {
                    let _ = self.play_at(self.order_pos);
                }
            }
            "pause" => {
                if self.player.state() == MusicState::Playing {
                    self.player.pause();
                }
            }
            "next" if n > 1 => {
                let _ = self.play_at((self.order_pos + 1) % n);
            }
            "prev" if n > 1 => {
                let _ = self.play_at((self.order_pos + n - 1) % n);
            }
            _ => return,
        }
        self.dirty = true;
    }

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
        let key = format!(
            "{}|{}|{}|{}",
            self.meta.title, self.meta.artist, self.meta.album, path
        );
        let mut accent = color_hash(&key);
        let l = layout();
        self.bg = None;
        self.art = None;
        if let Some(cover) = decode_cover(&self.meta) {
            accent = cover.accent;
            let mut bg = render_cover(&cover, w(), h(), 0, 168, 88);
            darken_top(&mut bg, w(), l.sbh + dp(56), 80);
            darken_bottom(&mut bg, w(), l.ay + l.ah, 120, h());
            self.bg = Some(bg);
            self.art = Some(render_cover(&cover, l.aw, l.ah, l.rad, 255, 255));
        }
        self.accent = accent;
        self.shown_index = idx;
        self.dirty = true;
    }

    fn draw(&mut self) {
        let pal = browser_ui::palette(browser_ui::system_dark());
        let l = layout();
        browser_ui::fill(0, 0, w(), h(), pal.bg);
        if let Some(bg) = &self.bg {
            browser_ui::blit_rgba(0, 0, w(), h(), bg, w(), h());
        } else {
            let top = browser_ui::mix(self.accent, 0x000000, 42);
            let bot = browser_ui::mix(self.accent, 0x07070A, 196);
            for y in 0..h() {
                browser_ui::fill(
                    0,
                    y,
                    w(),
                    1,
                    browser_ui::mix(top, bot, y * 255 / (h() - 1).max(1)),
                );
            }
        }
        browser_ui::status(pal.text, pal.text2);

        // app bar
        let bx = l.margin + dp(12);
        let by = l.sbh + dp(26);
        ic(bx, by, dp(18), IC_ARROW_BACK, INK);
        let label = "NOW PLAYING";
        let lw = tw(3, label);
        tx((w() - lw) / 2, l.sbh + dp(18), 3, 0xECECEF, label);
        ic(
            w() - l.margin - dp(12),
            l.sbh + dp(26),
            dp(18),
            IC_MORE_VERT,
            0xECECEF,
        );

        // album art
        browser_ui::rrect(
            l.ax - dp(2),
            l.ay + dp(8),
            l.aw + dp(4),
            l.ah,
            l.rad,
            0x07070A,
        );
        if let Some(art) = &self.art {
            browser_ui::blit_rgba(l.ax, l.ay, l.aw, l.ah, art, l.aw, l.ah);
            browser_ui::rrect_out(l.ax, l.ay, l.aw, l.ah, l.rad, dp(1), 0x3B3B42);
        } else {
            browser_ui::rrect(
                l.ax,
                l.ay,
                l.aw,
                l.ah,
                l.rad,
                browser_ui::mix(self.accent, 0x000000, 90),
            );
            ic(
                l.ax + l.aw / 2,
                l.ay + l.ah / 2 - dp(20),
                dp(80),
                IC_MUSIC_NOTE,
                browser_ui::mix(self.accent, 0xFFFFFF, 125),
            );
            let t = "NO ARTWORK";
            tx(
                l.ax + (l.aw - tw(2, t)) / 2,
                l.ay + l.ah - dp(48),
                2,
                0xE6E6EB,
                t,
            );
        }

        let idx = self.player.index();
        let cur: Option<String> = if idx >= 0 {
            self.player.path(idx)
        } else {
            None
        };
        let pos = self.player.position_ms();
        let dur = self.player.duration_ms();
        let state = self.player.state();

        // resolve metadata with filename fallbacks
        let base = cur.as_deref().map(base_name).unwrap_or("");
        let mut fallback_artist = String::new();
        let mut title = if !self.meta.title.is_empty() {
            self.meta.title.clone()
        } else {
            base.to_string()
        };
        if self.meta.title.is_empty() {
            if let Some(dot) = title.rfind('.') {
                if dot > 0 {
                    title.truncate(dot);
                }
            }
            if let Some(p) = title.find(" - ") {
                fallback_artist = title[..p].to_string();
                title = title[p + 3..].to_string();
            }
        }
        if title.trim().is_empty() {
            title = "Unknown title".into();
        }
        let artist = if !self.meta.artist.is_empty() {
            self.meta.artist.clone()
        } else if !fallback_artist.trim().is_empty() {
            fallback_artist
        } else {
            "Unknown artist".into()
        };
        let info = if !self.meta.album.is_empty() {
            format!("Album  ·  {}", self.meta.album)
        } else {
            "Lyrics not available".into()
        };

        let ar = dp(17);
        let eqx = w() - l.margin - dp(22);
        let hx = eqx - dp(46);
        let dx = eqx - dp(92);
        browser_ui::disc(eqx, l.fav_y, ar, 0x26262D);
        browser_ui::disc(hx, l.fav_y, ar, 0x26262D);
        browser_ui::disc(dx, l.fav_y, ar, 0x26262D);
        let fav = cur.as_deref().map(is_favourite).unwrap_or(false);
        ic(
            dx,
            l.fav_y,
            dp(20),
            if fav { IC_FAVORITE } else { IC_FAVORITE_BORDER },
            if fav { self.accent } else { 0xECECEF },
        );
        ic(hx, l.fav_y, dp(20), IC_EQUALIZER, 0xECECEF);
        ic(eqx, l.fav_y, dp(20), IC_MORE_VERT, 0xECECEF);

        let title_max = dx - ar - l.ax - dp(10);
        tx(l.ax, l.title_y, 5, INK, &trunc(&title, 5, title_max));
        tx(l.ax, l.artist_y, 3, 0xC4C8CF, &trunc(&artist, 3, title_max));
        tx(
            l.ax,
            l.info_y,
            3,
            0xAAAFB7,
            &trunc(&info, 3, w() - 2 * l.ax),
        );

        // progress
        let frac = if dur > 0 {
            (pos as f32 / dur as f32).clamp(0.0, 1.0)
        } else {
            0.0
        };
        browser_ui::fill(l.seek_x, l.seek_y, l.seek_w, dp(3), 0x56565D);
        let fw = (l.seek_w as f32 * frac) as i32;
        if fw > 0 {
            browser_ui::fill(l.seek_x, l.seek_y, fw, dp(3), self.accent);
        }
        let kx = l.seek_x + fw;
        browser_ui::disc(kx, l.seek_y + dp(1), dp(7), INK);
        browser_ui::disc(kx, l.seek_y + dp(1), dp(3), self.accent);
        tx(l.seek_x, l.seek_y + dp(14), 2, SUB, &fmt_ms(pos));
        let durs = fmt_ms(dur);
        tx(
            l.seek_x + l.seek_w - tw(2, &durs),
            l.seek_y + dp(14),
            2,
            SUB,
            &durs,
        );

        // transport (Material Icons)
        ic(
            l.shuffle_x,
            l.tcy,
            dp(22),
            IC_SHUFFLE,
            if self.shuffle_on {
                self.accent
            } else {
                0xC3C7CE
            },
        );
        ic(
            l.repeat_x,
            l.tcy,
            dp(22),
            IC_REPEAT,
            if self.repeat != Repeat::Off {
                self.accent
            } else {
                0xC3C7CE
            },
        );
        browser_ui::disc(l.prev_x, l.tcy, dp(26), 0x24242B);
        ic(l.prev_x, l.tcy, dp(24), IC_SKIP_PREV, INK);
        browser_ui::disc(l.next_x, l.tcy, dp(26), 0x24242B);
        ic(l.next_x, l.tcy, dp(24), IC_SKIP_NEXT, INK);
        browser_ui::disc(l.pcx, l.tcy, dp(36), 0xFFFFFF);
        ic(
            l.pcx,
            l.tcy,
            dp(34),
            if state == MusicState::Playing {
                IC_PAUSE
            } else {
                IC_PLAY
            },
            0x101014,
        );

        // volume
        ic(l.ax + dp(8), l.vol_y, dp(20), IC_VOLUME_UP, 0xC3C7CE);
        browser_ui::fill(l.vol_x, l.vol_y - dp(1), l.vol_w, dp(3), 0x55555C);
        let vol = self.volume.clamp(0, 100);
        browser_ui::fill(
            l.vol_x,
            l.vol_y - dp(1),
            l.vol_w * vol / 100,
            dp(3),
            self.accent,
        );
        browser_ui::disc(l.vol_x + l.vol_w * vol / 100, l.vol_y, dp(6), INK);

        // bottom navigation
        browser_ui::fill(0, h() - dp(70), w(), dp(1), 0x3A3A40);
        let third = w() / 3;
        let labels = ["Lyrics", "Up next", "Related"];
        for (i, label) in labels.iter().enumerate() {
            let cx = third * i as i32 + third / 2;
            let col = if i == 0 { INK } else { 0x8D9199 };
            let gy = h() - dp(52);
            let cp = match i {
                0 => IC_LYRICS,
                1 => IC_QUEUE_MUSIC,
                _ => IC_LIBRARY_MUSIC,
            };
            ic(cx, gy, dp(18), cp, col);
            let lw = tw(2, label);
            tx(cx - lw / 2, h() - dp(36), 2, col, label);
        }
        browser_ui::fill(w() / 2 - dp(20), h() - dp(4), dp(40), dp(3), 0x7A7A82);

        let err = self.player.error();
        if !err.is_empty() {
            let t = trunc(&err, 2, w() - 2 * l.margin);
            tx(
                l.margin + (w() - 2 * l.margin - tw(2, &t)) / 2,
                l.vol_y + dp(22),
                2,
                pal.danger,
                &t,
            );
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
        if y >= l.seek_y - dp(20)
            && y < l.seek_y + dp(56)
            && x >= l.seek_x
            && x <= l.seek_x + l.seek_w
        {
            let dur = self.player.duration_ms();
            if dur > 0 {
                let _ = self
                    .player
                    .seek_ms(dur * (x - l.seek_x) as i64 / l.seek_w.max(1) as i64);
                self.dirty = true;
            }
            return;
        }
        if (y - l.tcy).abs() <= dp(52) {
            let st = self.player.state();
            if (x - l.pcx).abs() <= dp(46) {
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
            if (x - l.prev_x).abs() <= dp(36) {
                if self.tracks.len() > 1 {
                    let n = self.tracks.len();
                    let _ = self.play_at((self.order_pos + n - 1) % n);
                }
                self.dirty = true;
                return;
            }
            if (x - l.next_x).abs() <= dp(36) {
                if self.tracks.len() > 1 {
                    let n = self.tracks.len();
                    let _ = self.play_at((self.order_pos + 1) % n);
                }
                self.dirty = true;
                return;
            }
        }
        if (x - l.shuffle_x).abs() <= dp(32) && (y - l.tcy).abs() <= dp(42) {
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
        if (x - l.repeat_x).abs() <= dp(32) && (y - l.tcy).abs() <= dp(42) {
            self.repeat = match self.repeat {
                Repeat::Off => Repeat::All,
                Repeat::All => Repeat::One,
                Repeat::One => Repeat::Off,
            };
            self.player.set_repeat(self.repeat);
            self.dirty = true;
            return;
        }
        if (x - l.fav_x).abs() <= dp(32) && (y - l.fav_y).abs() <= dp(32) {
            if let Some(p) = self.player.path(self.player.index()) {
                favourite_toggle(&p);
            }
            self.dirty = true;
            return;
        }
        if y >= l.vol_y - dp(24) && y <= l.vol_y + dp(24) && x >= l.vol_x && x <= l.vol_x + l.vol_w
        {
            let v = ((x - l.vol_x) * 100 / l.vol_w.max(1)).clamp(0, 100);
            self.volume = browser_ui::media_volume_set_level(v);
            self.player.set_volume(self.volume);
            self.dirty = true;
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

/// Suspend into the shell handoff (Control Center overlay, Home, Recents)
/// without exiting: the process, playlist/selection, media session and the
/// audio child all stay alive and resume in place when the shell comes back.
fn suspend_handoff(app: &mut App, dest: &str) {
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
        std::thread::sleep(std::time::Duration::from_millis(50));
    }
    if !ok {
        std::process::exit(1);
    }
    browser_ui::drain();
    let idx = app.player.index();
    if idx >= 0 {
        app.load_track_ui(idx);
    }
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
    browser_ui::splash("Âm nhạc", "Đang chuẩn bị thư viện...", 15);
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

    nova_media::set_audio_processor(Some(media_audio_process));
    let initial_volume = browser_ui::media_volume_level().clamp(0, 100);
    let mut player = MusicPlayer::new();
    player.set_playlist(tracks.clone());
    player.set_repeat(Repeat::All);
    player.set_volume(initial_volume);
    let _ = player.play(start as i32);

    let mut app = App {
        player,
        tracks,
        order: Vec::new(),
        order_pos: start,
        shuffle_on: false,
        repeat: Repeat::All,
        volume: initial_volume,
        vol_active: false,
        meta: Meta::default(),
        accent: color_hash(&arg),
        bg: None,
        art: None,
        shown_index: -1,
        running: true,
        dirty: true,
        session: None,
        pub_key: String::new(),
        pub_at: Instant::now(),
    };
    app.order_build(false);
    app.load_track_ui(start as i32);
    app.publish_media(true);

    let mut last_draw = Instant::now();
    while app.running {
        let (mut x, mut y) = (0, 0);
        let ev = browser_ui::poll(&mut x, &mut y);
        app.player.poll();
        if browser_ui::volume_tick() {
            app.dirty = true;
        }
        let vnow = browser_ui::media_volume_level().clamp(0, 100);
        if vnow != app.volume {
            app.volume = vnow;
            app.player.set_volume(vnow);
            app.dirty = true;
        }
        let idx = app.player.index();
        if idx != app.shown_index && idx >= 0 {
            app.load_track_ui(idx);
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
                app.tap(x, y);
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
        app.publish_media(false);
        if ev == 0 {
            app.debug_cmd();
            let wait_ms = if browser_ui::volume_holding() {
                20
            } else if browser_ui::volume_active() {
                40
            } else {
                50
            };
            browser_ui::wait(wait_ms);
        }
        if std::path::Path::new("/opt/state/debug/want_frame").exists() {
            let _ = std::fs::remove_file("/opt/state/debug/want_frame");
            browser_ui::dump_ppm("/opt/state/debug/frame.ppm");
        }
        let playing = app.player.state() == MusicState::Playing;
        if playing || app.dirty || last_draw.elapsed() > std::time::Duration::from_millis(200) {
            app.draw();
            last_draw = Instant::now();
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
