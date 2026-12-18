//! Thin safe-ish layer over the nova-ui C shim (native/vui.c).

use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_int, c_uint, c_uchar};

pub mod icons;

extern "C" {
    fn vui_init() -> c_int;
    fn vui_release();
    fn vui_present();
    fn vui_splash(title: *const c_char, subtitle: *const c_char, percent: c_int);
    fn vui_w() -> c_int;
    fn vui_h() -> c_int;
    fn vui_fill(x: c_int, y: c_int, w: c_int, h: c_int, c: c_uint);
    fn vui_rrect(x: c_int, y: c_int, w: c_int, h: c_int, r: c_int, c: c_uint);
    fn vui_rrect_outline(
        x: c_int, y: c_int, w: c_int, h: c_int,
        r: c_int, t: c_int, c: c_uint,
    );
    fn vui_text(x: c_int, y: c_int, s: c_int, c: c_uint, t: *const c_char);
    fn vui_textw(s: c_int, t: *const c_char) -> c_int;
    fn vui_icon(cx: c_int, cy: c_int, size: c_int, cp: c_uint, c: c_uint);
    fn vui_text_center(y: c_int, s: c_int, c: c_uint, t: *const c_char);
    fn vui_blit(
        x: c_int, y: c_int, w: c_int, h: c_int,
        rgb: *const c_uchar, sw: c_int, sh: c_int,
    );
    fn vui_blit_rgba(
        x: c_int, y: c_int, w: c_int, h: c_int,
        rgba: *const c_uchar, sw: c_int, sh: c_int,
    );
    fn vui_mix(a: c_uint, b: c_uint, t: c_int) -> c_uint;
    fn vui_backlight(l: c_int);
    fn vui_status_h() -> c_int;
    fn vui_status(fg: c_uint, dim: c_uint);
    fn vui_poll(x: *mut c_int, y: *mut c_int) -> c_int;
    fn vui_wait(ms: c_int) -> c_int;
    fn vui_gesture() -> c_int;
    fn vui_capture(x: c_int, y: c_int, w: c_int, h: c_int);
    fn vui_drag_origin(x: *mut c_int, y: *mut c_int);
    fn vui_drag_velocity(x: *mut c_int, y: *mut c_int);
    fn vui_back_strip() -> c_int;
    fn vui_status_strip() -> c_int;
    fn vui_gesture_strip() -> c_int;
    fn vui_safe_bottom() -> c_int;
    fn vui_read_int(p: *const c_char, d: c_int) -> c_int;
    fn vui_read_str(p: *const c_char, b: *mut c_char, n: c_int) -> c_int;
    fn vui_dark() -> c_int;
    fn vui_pinch_dist2() -> c_int;
    fn vui_pinch_base_dist2() -> c_int;
    fn vui_os_palette(out: *mut c_uint);
    fn vui_volume_level() -> c_int;
    fn vui_volume_step(delta: c_int) -> c_int;
    fn vui_volume_key(code: c_int, down: c_int);
    fn vui_volume_tick() -> c_int;
    fn vui_volume_holding() -> c_int;
    fn vui_volume_active() -> c_int;
    fn vui_volume_draw();
    fn vui_volume_expand();
    fn vui_volume_stream_level(stream: c_int) -> c_int;
    fn vui_volume_selected_stream() -> c_int;
    fn vui_volume_route_stream() -> c_int;
    fn vui_volume_set_stream(stream: c_int, level: c_int) -> c_int;
    fn vui_volume_set_stream_ex(stream: c_int, level: c_int, flags: c_int) -> c_int;
    fn vui_volume_select_stream(stream: c_int) -> c_int;
    fn vui_volume_set_active(stream: c_int, active: c_int);
    fn vui_volume_stream_active(stream: c_int) -> c_int;
    fn vui_mvol_level() -> c_int;
    fn vui_mvol_set_level(level: c_int) -> c_int;
    fn vui_mvol_adjust(delta: c_int) -> c_int;
    fn vui_mvol_set_active(active: c_int);
    fn vui_mvol_is_active() -> c_int;
    fn vui_mvol_process_s16(samples: *mut i16, frames: c_int, channels: c_int);
    fn vui_drain();
    fn vui_save_backdrop();
    fn vui_jpeg(buf: *const c_uchar, len: c_int, w: *mut c_int, h: *mut c_int) -> *mut c_uchar;
    fn vui_jpeg_free(p: *mut std::os::raw::c_void);
    fn vui_dump_ppm(path: *const c_char);
    fn vui_clip_add_text(t: *const c_char) -> c_int;
    fn vui_clip_add_uri(t: *const c_char) -> c_int;
    fn vui_clip_add_file(t: *const c_char) -> c_int;
    fn vui_clip_latest_text(out: *mut c_char, cap: c_int) -> c_int;
    fn vui_clip_count() -> c_int;
    fn vui_clip_kind(idx: c_int) -> c_int;
    fn vui_clip_label(idx: c_int, out: *mut c_char, cap: c_int) -> c_int;
    fn vui_clip_text(idx: c_int, out: *mut c_char, cap: c_int) -> c_int;
    fn vui_clip_paths(idx: c_int, out: *mut c_char, cap: c_int) -> c_int;
}

/// Shared OS clipboard (nova-clipboard.c): one persistent multi-entry
/// history for the whole OS. Returns true on success.
pub fn clip_add_text(t: &str) -> bool {
    let cs = cstr(t);
    unsafe { vui_clip_add_text(cs.as_ptr()) == 0 }
}
pub fn clip_add_uri(t: &str) -> bool {
    let cs = cstr(t);
    unsafe { vui_clip_add_uri(cs.as_ptr()) == 0 }
}
pub fn clip_add_file(path: &str) -> bool {
    let cs = cstr(path);
    unsafe { vui_clip_add_file(cs.as_ptr()) == 0 }
}
/// Newest clipboard TEXT entry ("" when the clipboard has no text).
pub fn clip_latest_text() -> String {
    let mut buf = vec![0u8; 8192];
    let n = unsafe { vui_clip_latest_text(buf.as_mut_ptr() as *mut c_char, buf.len() as c_int) };
    if n <= 0 {
        return String::new();
    }
    let len = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
    String::from_utf8_lossy(&buf[..len]).into_owned()
}
pub fn clip_count() -> i32 { unsafe { vui_clip_count() } }
pub fn clip_kind(index: i32) -> i32 { unsafe { vui_clip_kind(index) } }
pub fn clip_label(index: i32) -> String {
    let mut buf = vec![0u8; 160];
    let n = unsafe { vui_clip_label(index, buf.as_mut_ptr() as *mut c_char, buf.len() as c_int) };
    if n < 0 { return String::new(); }
    let len = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
    String::from_utf8_lossy(&buf[..len]).into_owned()
}
pub fn clip_text(index: i32) -> Option<String> {
    let mut buf = vec![0u8; 256 * 1024 + 1];
    let n = unsafe { vui_clip_text(index, buf.as_mut_ptr() as *mut c_char, buf.len() as c_int) };
    if n < 0 { return None; }
    let len = (n as usize).min(buf.len() - 1);
    Some(String::from_utf8_lossy(&buf[..len]).into_owned())
}
pub fn clip_paths(index: i32) -> Option<String> {
    let mut buf = vec![0u8; 8192];
    let n = unsafe { vui_clip_paths(index, buf.as_mut_ptr() as *mut c_char, buf.len() as c_int) };
    if n < 0 { return None; }
    let len = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
    Some(String::from_utf8_lossy(&buf[..len]).into_owned())
}
pub fn kb_tool_hit(x: i32, y: i32) -> i32 { unsafe { vui_kb_tool_hit(x, y) } }

pub const EV_TAP: i32 = 1;
pub const EV_KEY: i32 = 2;
pub const EV_GESTURE: i32 = 3;
pub const EV_LONG: i32 = 4;
pub const EV_DRAG: i32 = 5;
pub const EV_DROP: i32 = 6;
pub const EV_PINCH: i32 = 8;
pub const EV_KEYUP: i32 = 9;

pub const G_BACK: i32 = 1;
pub const G_HOME: i32 = 2;
pub const G_RECENTS: i32 = 3;
pub const G_NOTIF: i32 = 4;
pub const G_PAGE_NEXT: i32 = 5;
pub const G_PAGE_PREV: i32 = 6;
pub const G_SCROLL_UP: i32 = 7;
pub const G_SCROLL_DOWN: i32 = 8;
pub const G_APP_SWITCH: i32 = 9;
pub const G_APP_PREV: i32 = 10;
pub const G_APP_NEXT: i32 = 11;

pub fn init() -> bool { unsafe { vui_init() == 0 } }
pub fn release() { unsafe { vui_release() } }
pub fn present() { unsafe { vui_present() } }
/// First-frame launch splash shared with C/nova-ui (theme background + title +
/// progress bar). Call right after init() and before expensive setup.
pub fn splash(title: &str, subtitle: &str, percent: i32) {
    let ct = cstr(title);
    let cs = cstr(subtitle);
    unsafe { vui_splash(ct.as_ptr(), cs.as_ptr(), percent as c_int) }
}
/// Save the displayed frame for the shell's Control Center overlay backdrop.
pub fn save_backdrop() { unsafe { vui_save_backdrop() } }
pub fn w() -> i32 { unsafe { vui_w() } }
pub fn h() -> i32 { unsafe { vui_h() } }

pub fn dp(v: i32) -> i32 {
    let side = w().min(h()).max(1);
    let u = (side / 360).max(1);
    v * u
}

pub fn fill(x: i32, y: i32, wd: i32, ht: i32, c: u32) {
    if wd > 0 && ht > 0 { unsafe { vui_fill(x, y, wd, ht, c) } }
}
pub fn rrect(x: i32, y: i32, wd: i32, ht: i32, r: i32, c: u32) {
    if wd > 0 && ht > 0 { unsafe { vui_rrect(x, y, wd, ht, r, c) } }
}
pub fn rrect_out(x: i32, y: i32, wd: i32, ht: i32, r: i32, t: i32, c: u32) {
    if wd > 0 && ht > 0 { unsafe { vui_rrect_outline(x, y, wd, ht, r, t, c) } }
}
pub fn mix(a: u32, b: u32, t: i32) -> u32 { unsafe { vui_mix(a, b, t) } }
pub fn backlight(l: i32) { unsafe { vui_backlight(l) } }

fn cstr(s: &str) -> CString {
    CString::new(s.replace('\0', "")).unwrap_or_default()
}
/// Text sizes follow the Files app hierarchy (body 3, title 4). The sizes in
/// the views were written for a 1x panel, so bump them one step on the 3x
/// panel this device uses.
fn text_s(s: i32) -> i32 {
    let u = (w().min(h()) / 360).max(1);
    if u >= 3 { s + 1 } else { s }
}
/// Rendered height of a text line, for centring inside a box.
pub fn text_h(s: i32) -> i32 { 16 * text_s(s) }
pub fn text(x: i32, y: i32, s: i32, c: u32, t: &str) {
    let cs = cstr(t);
    unsafe { vui_text(x, y, text_s(s), c, cs.as_ptr()) }
}
pub fn icon(cx: i32, cy: i32, size: i32, cp: u32, c: u32) {
    unsafe {
        vui_icon(cx, cy, size, cp, c);
    }
}

pub fn textw(s: i32, t: &str) -> i32 {
    let cs = cstr(t);
    unsafe { vui_textw(text_s(s), cs.as_ptr()) }
}
pub fn text_center(y: i32, s: i32, c: u32, t: &str) {
    let cs = cstr(t);
    unsafe { vui_text_center(y, text_s(s), c, cs.as_ptr()) }
}
pub fn blit(x: i32, y: i32, wd: i32, ht: i32, rgb: &[u8], sw: i32, sh: i32) {
    unsafe { vui_blit(x, y, wd, ht, rgb.as_ptr(), sw, sh) }
}
pub fn blit_rgba(x: i32, y: i32, wd: i32, ht: i32, rgba: &[u8], sw: i32, sh: i32) {
    unsafe { vui_blit_rgba(x, y, wd, ht, rgba.as_ptr(), sw, sh) }
}

pub fn status_h() -> i32 { unsafe { vui_status_h() } }
pub fn status(fg: u32, dim: u32) { unsafe { vui_status(fg, dim) } }

// ---------------- shared on-screen keyboard (nova-kb) ----------------

#[derive(Clone, Copy, PartialEq)]
pub enum KbKey {
    Char(char),
    Shift,
    Back,
    Page,
    Lang,
    Space,
    Enter,
    Emoji,
    Globe,
    None,
}

const K_CHAR: i32 = 0;
const K_SHIFT: i32 = 1;
const K_BACK: i32 = 2;
const K_PAGE: i32 = 3;
const K_GLOBE: i32 = 4;
const K_SPACE: i32 = 5;
const K_ENTER: i32 = 6;
const K_EMOJI: i32 = 7;
const K_LANG: i32 = 8;

extern "C" {
    fn vui_kb_layout(page: c_int, bottom: c_int, toolbar: c_int);
    fn vui_kb_height() -> c_int;
    fn vui_kb_top() -> c_int;
    fn vui_kb_draw(page: c_int, shift: c_int, vi: c_int);
    fn vui_kb_tool_hit(x: c_int, y: c_int) -> c_int;
    fn vui_kb_hit(page: c_int, x: c_int, y: c_int, code: *mut c_int,
                  label: *mut c_char, cap: c_int) -> c_int;
    fn vui_kb_clip_draw(offset: c_int);
    fn vui_kb_clip_tap(offset: c_int, x: c_int, y: c_int) -> c_int;
    fn vui_kb_clip_total() -> c_int;
    fn vui_kb_clip_rows() -> c_int;
    fn vui_kb_clip_payload(idx: c_int, out: *mut c_char, cap: c_int) -> c_int;
}

/// Lay the OS keyboard out at the bottom of the screen.
pub fn kb_layout(page: u8, bottom: i32, toolbar: bool) {
    unsafe { vui_kb_layout(page as c_int, bottom, toolbar as c_int) }
}
pub fn kb_height() -> i32 { unsafe { vui_kb_height() } }
pub fn kb_top() -> i32 { unsafe { vui_kb_top() } }
pub fn kb_draw(page: u8, shift: bool, vi: bool) {
    unsafe { vui_kb_draw(page as c_int, shift as c_int, vi as c_int) }
}
pub fn kb_clip_draw(offset: i32) { unsafe { vui_kb_clip_draw(offset as c_int) } }
pub fn kb_clip_tap(offset: i32, x: i32, y: i32) -> i32 {
    unsafe { vui_kb_clip_tap(offset as c_int, x as c_int, y as c_int) }
}
pub fn kb_clip_total() -> i32 { unsafe { vui_kb_clip_total() } }
pub fn kb_clip_rows() -> i32 { unsafe { vui_kb_clip_rows() } }
pub fn kb_clip_payload(idx: i32, out: &mut [u8]) -> bool {
    if out.is_empty() { return false; }
    out[0] = 0;
    let r = unsafe {
        vui_kb_clip_payload(idx as c_int, out.as_mut_ptr() as *mut c_char,
                            out.len() as c_int)
    };
    r == 0
}
pub fn kb_hit(page: u8, x: i32, y: i32) -> KbKey {
    let mut code = -1i32;
    let mut label = [0u8; 16];
    let r = unsafe {
        vui_kb_hit(page as c_int, x, y, &mut code,
                   label.as_mut_ptr() as *mut c_char, label.len() as c_int)
    };
    if r != 0 {
        return KbKey::None;
    }
    match code {
        K_CHAR => KbKey::Char(label[0] as char),
        K_SHIFT => KbKey::Shift,
        K_BACK => KbKey::Back,
        K_PAGE => KbKey::Page,
        K_GLOBE => KbKey::Globe,
        K_SPACE => KbKey::Space,
        K_ENTER => KbKey::Enter,
        K_EMOJI => KbKey::Emoji,
        K_LANG => KbKey::Lang,
        _ => KbKey::None,
    }
}

pub fn poll(x: &mut i32, y: &mut i32) -> i32 {
    unsafe { vui_poll(x as *mut i32, y as *mut i32) }
}
pub fn wait(ms: i32) { unsafe { vui_wait(ms) }; }
pub fn gesture() -> i32 { unsafe { vui_gesture() } }
pub fn capture(x: i32, y: i32, wd: i32, ht: i32) { unsafe { vui_capture(x, y, wd, ht) } }
pub fn drag_origin() -> (i32, i32) {
    let (mut x, mut y) = (0, 0);
    unsafe { vui_drag_origin(&mut x, &mut y) };
    (x, y)
}
pub fn drag_velocity() -> (i32, i32) {
    let (mut x, mut y) = (0, 0);
    unsafe { vui_drag_velocity(&mut x, &mut y) };
    (x, y)
}
pub fn back_strip() -> i32 { unsafe { vui_back_strip() } }
pub fn status_strip() -> i32 { unsafe { vui_status_strip() } }
pub fn gesture_strip() -> i32 { unsafe { vui_gesture_strip() } }
/// Bottom safe-area inset reserved for the OS Home Indicator. */
pub fn safe_bottom() -> i32 { unsafe { vui_safe_bottom() } }
pub fn read_int(path: &str, def: i32) -> i32 {
    let cs = cstr(path);
    unsafe { vui_read_int(cs.as_ptr(), def) }
}
pub fn read_str(path: &str) -> String {
    let cs = cstr(path);
    let mut buf = [0u8; 256];
    let n = unsafe { vui_read_str(cs.as_ptr(), buf.as_mut_ptr() as *mut c_char, 255) };
    if n <= 0 { return String::new(); }
    unsafe { CStr::from_ptr(buf.as_ptr() as *const c_char) }.to_string_lossy().into_owned()
}
pub fn system_dark() -> bool { unsafe { vui_dark() != 0 } }
/// Current and initial finger spread for a two-finger pinch gesture.
pub fn pinch_dist2() -> i32 { unsafe { vui_pinch_dist2() } }
pub fn pinch_base_dist2() -> i32 { unsafe { vui_pinch_base_dist2() } }

/// Colours of the system theme, so browser menus can match the OS UI.
pub struct OsPalette {
    pub bg: u32,
    pub panel: u32,
    pub panel2: u32,
    pub text: u32,
    pub dim: u32,
    pub accent: u32,
    pub accent_soft: u32,
}
pub fn os_palette() -> OsPalette {
    let mut a = [0u32; 7];
    unsafe { vui_os_palette(a.as_mut_ptr()) };
    OsPalette {
        bg: a[0], panel: a[1], panel2: a[2], text: a[3],
        dim: a[4], accent: a[5], accent_soft: a[6],
    }
}

// ---------------- system volume overlay (shared with every app) -------------

pub fn volume_level() -> i32 { unsafe { vui_volume_level() } }
pub fn volume_step(delta: i32) -> i32 { unsafe { vui_volume_step(delta) } }
pub fn volume_key(code: i32, down: bool) { unsafe { vui_volume_key(code, down as i32) } }
pub fn volume_tick() -> bool { unsafe { vui_volume_tick() != 0 } }
pub fn volume_holding() -> bool { unsafe { vui_volume_holding() != 0 } }
pub fn volume_active() -> bool { unsafe { vui_volume_active() != 0 } }
pub fn volume_draw() { unsafe { vui_volume_draw() } }
pub fn volume_expand() { unsafe { vui_volume_expand() } }

pub const VOL_STREAM_MEDIA: i32 = 0;
pub const VOL_STREAM_RING: i32 = 1;
pub const VOL_STREAM_ALARM: i32 = 2;
pub const VOL_STREAM_CALL: i32 = 3;
pub const VOL_SET_APPLY: i32 = 1 << 0;
pub const VOL_SET_SHOW_HUD: i32 = 1 << 1;
pub const VOL_SET_QUIET: i32 = 1 << 2;
pub fn volume_stream_level(stream: i32) -> i32 {
    unsafe { vui_volume_stream_level(stream) }
}
pub fn volume_selected_stream() -> i32 {
    unsafe { vui_volume_selected_stream() }
}
pub fn volume_route_stream() -> i32 {
    unsafe { vui_volume_route_stream() }
}
pub fn volume_set_stream(stream: i32, level: i32) -> i32 {
    unsafe { vui_volume_set_stream(stream, level) }
}
pub fn volume_set_stream_ex(stream: i32, level: i32, flags: i32) -> i32 {
    unsafe { vui_volume_set_stream_ex(stream, level, flags) }
}
pub fn volume_select_stream(stream: i32) -> i32 {
    unsafe { vui_volume_select_stream(stream) }
}
pub fn volume_set_active(stream: i32, active: bool) {
    unsafe { vui_volume_set_active(stream, active as i32) }
}
pub fn volume_stream_active(stream: i32) -> bool {
    unsafe { vui_volume_stream_active(stream) != 0 }
}

// ---------------- media playback volume (org.novalinux.media-volume) -------
pub fn media_volume_level() -> i32 { unsafe { vui_mvol_level() } }
pub fn media_volume_set_level(level: i32) -> i32 {
    unsafe { vui_mvol_set_level(level) }
}
pub fn media_volume_adjust(delta: i32) -> i32 {
    unsafe { vui_mvol_adjust(delta) }
}
pub fn media_volume_set_active(active: bool) {
    unsafe { vui_mvol_set_active(active as i32) }
}
pub fn media_volume_is_active() -> bool {
    unsafe { vui_mvol_is_active() != 0 }
}
/// Apply live, ramped software gain from the central Media level to
/// interleaved S16 samples in place (frames = samples.len() / channels).
pub fn media_volume_process_s16(samples: &mut [i16], channels: usize) {
    let ch = channels.max(1);
    let frames = samples.len() / ch;
    if frames == 0 { return; }
    unsafe {
        vui_mvol_process_s16(samples.as_mut_ptr(), frames as c_int, ch as c_int);
    }
}

/// Drop input queued while the process was suspended (stale touches from
/// before the suspend must not act after resume).
pub fn drain() { unsafe { vui_drain() } }

pub fn dump_ppm(path: &str) {
    let cs = cstr(path);
    unsafe { vui_dump_ppm(cs.as_ptr()) }
}

pub fn decode_jpeg(data: &[u8]) -> Option<(Vec<u8>, i32, i32)> {
    let (mut ww, mut hh) = (0, 0);
    let p = unsafe { vui_jpeg(data.as_ptr(), data.len() as c_int, &mut ww, &mut hh) };
    if p.is_null() { return None; }
    let n = (ww as usize) * (hh as usize) * 3;
    let v = unsafe { std::slice::from_raw_parts(p, n).to_vec() };
    unsafe { vui_jpeg_free(p as *mut _) };
    Some((v, ww, hh))
}

pub fn truncate(s: i32, t: &str, maxpx: i32) -> String {
    if textw(s, t) <= maxpx { return t.to_string(); }
    let chars: Vec<char> = t.chars().collect();
    let mut lo = 0usize;
    let mut hi = chars.len();
    while lo < hi {
        let mid = (lo + hi + 1) / 2;
        let cand: String = chars[..mid].iter().collect::<String>() + "...";
        if textw(s, &cand) <= maxpx { lo = mid } else { hi = mid - 1 }
    }
    let mut out: String = chars[..lo].iter().collect();
    out.push_str("...");
    out
}

#[derive(Clone, Copy)]
pub struct Palette {
    pub bg: u32,
    pub surface: u32,
    pub surface2: u32,
    pub surface3: u32,
    pub text: u32,
    pub text2: u32,
    pub border: u32,
    pub accent: u32,
    pub accent2: u32,
    pub danger: u32,
    pub scrim: u32,
    pub dark: bool,
}

pub fn palette(dark: bool) -> Palette {
    if dark {
        Palette {
            bg: 0x202124,
            surface: 0x292a2d,
            surface2: 0x35363a,
            surface3: 0x3c4043,
            text: 0xe8eaed,
            text2: 0x9aa0a6,
            border: 0x3c4043,
            accent: 0x8ab4f8,
            accent2: 0x81c995,
            danger: 0xf28b82,
            scrim: 0x000000,
            dark,
        }
    } else {
        Palette {
            bg: 0xffffff,
            surface: 0xffffff,
            surface2: 0xf1f3f4,
            surface3: 0xe8eaed,
            text: 0x202124,
            text2: 0x5f6368,
            border: 0xdadce0,
            accent: 0x1a73e8,
            accent2: 0x188038,
            danger: 0xd93025,
            scrim: 0x000000,
            dark,
        }
    }
}

pub fn line(x0: i32, y0: i32, x1: i32, y1: i32, t: i32, c: u32) {
    let dx = (x1 - x0).abs();
    let dy = -(y1 - y0).abs();
    let sx = if x0 < x1 { 1 } else { -1 };
    let sy = if y0 < y1 { 1 } else { -1 };
    let mut err = dx + dy;
    let (mut x, mut y) = (x0, y0);
    loop {
        fill(x - t / 2, y - t / 2, t, t, c);
        if x == x1 && y == y1 { break }
        let e2 = 2 * err;
        if e2 >= dy { err += dy; x += sx; }
        if e2 <= dx { err += dx; y += sy; }
    }
}

pub fn disc(cx: i32, cy: i32, r: i32, c: u32) {
    let mut x = r;
    let mut y = 0;
    let mut err = 1 - r;
    while x >= y {
        fill(cx - x, cy + y, 2 * x + 1, 1, c);
        fill(cx - x, cy - y, 2 * x + 1, 1, c);
        fill(cx - y, cy + x, 2 * y + 1, 1, c);
        fill(cx - y, cy - x, 2 * y + 1, 1, c);
        y += 1;
        if err < 0 { err += 2 * y + 1 } else { x -= 1; err += 2 * (y - x) + 1 }
    }
}

pub fn ring(cx: i32, cy: i32, r: i32, t: i32, c: u32) {
    let steps = ((r as f32 * 4.0) as i32).max(24);
    for i in 0..steps {
        let a = i as f32 / steps as f32 * std::f32::consts::TAU;
        let x = cx + (r as f32 * a.cos()) as i32;
        let y = cy + (r as f32 * a.sin()) as i32;
        fill(x - t / 2, y - t / 2, t, t, c);
    }
}

pub fn arc_deg(cx: i32, cy: i32, r: i32, start: f32, end: f32, t: i32, c: u32) {
    let steps = ((r as f32 * 3.0) as i32).max(16);
    for i in 0..=steps {
        let a = (start + (end - start) * i as f32 / steps as f32).to_radians();
        let x = cx + (r as f32 * a.cos()) as i32;
        let y = cy + (r as f32 * a.sin()) as i32;
        fill(x - t / 2, y - t / 2, t, t, c);
    }
}
