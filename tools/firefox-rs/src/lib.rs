//! Firefox mobile UI (port of the firefox-ios/Fenix screens to Rust on
//! NovaLinux). Runs as an X11 process inside the geckoroot chroot:
//!   - draws the Firefox chrome (home, browser top/bottom bars, menu sheet,
//!     settings, tabs tray) with the OS nova-ui drawing primitives (Roboto +
//!     Material Icons + theme tokens);
//!   - reuses the OS keyboard (nova-kb.c + clipboard + Telex + voice),
//!     OS status bar (nova-status.c) and Home indicator
//!     (nova-home-indicator.c);
//!   - controls the Gecko content window (chrome hidden with userChrome.css)
//!     through Firefox Marionette (tabs, navigation, back/forward/reload) and
//!     injects page-input text with XTest;
//!   - receives taps via XTest clicks from nova-touch (OS gesture engine).
//!
//! X11/FFI bridge: native/ffx.c. C entry: native/main.c.

use std::collections::HashSet;
use std::ffi::{CStr, CString};
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::os::raw::{c_char, c_int, c_uint, c_void};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use nova_selection::clipboard::{ClipboardService, OsClipboard, sanitize_paste};
use nova_selection::gecko::{
    js_delete_selection, js_hit_test, js_replace_selection, js_select_all, js_select_extend,
    js_select_word, page_css_rect_to_screen, parse_hit, parse_replace_result,
    parse_selection_info, screen_to_page_css, GeckoEditable, GeckoSelectionInfo,
};
use nova_selection::geom::{Point as SelPoint, Rect as SelRect};
use nova_selection::toolbar::{place_toolbar, ToolbarAction, ToolbarSpec};
use nova_selection::viewport::Viewport;

// Shared with Files app (Yêu thích > Tải xuống) and the Firefox download prefs.
const DOWNLOADS_DIR: &str = "/opt/state/Downloads";
const NOTIF_DIR: &str = "/opt/state/notif";
const FIREFOX_APP_ID: &str = "org.mozilla.firefox";

fn is_partial_download(name: &str) -> bool {
    let low = name.to_ascii_lowercase();
    name.starts_with('.')
        || low.ends_with(".part")
        || low.ends_with(".crdownload")
        || low.ends_with(".tmp")
        || low.ends_with(".downloading")
}

/// Returns completed files in `dir` that were not in `seen`, updating `seen`.
fn scan_download_dir(dir: &std::path::Path, seen: &mut HashSet<String>) -> Vec<String> {
    let mut fresh = Vec::new();
    if let Ok(rd) = std::fs::read_dir(dir) {
        for e in rd.flatten() {
            let p = e.path();
            if !p.is_file() {
                continue;
            }
            let Some(name) = e.file_name().to_str().map(str::to_string) else {
                continue;
            };
            if is_partial_download(&name) {
                continue;
            }
            if seen.insert(name.clone()) {
                fresh.push(name);
            }
        }
    }
    fresh.sort();
    fresh
}

// ---------------- FFI ----------------

#[repr(C)]
struct FfxEv {
    typ: c_int,
    which: c_int,
    x: c_int,
    y: c_int,
    op: c_int,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct KbGeo {
    y: c_int,
    h: c_int,
    tool_y: c_int,
    tool_h: c_int,
    row_y0: c_int,
    key_h: c_int,
    row_gap: c_int,
    gap: c_int,
    kbm: c_int,
    half: c_int,
}

#[repr(C)]
struct KbKey {
    label: *const c_char,
    halves: c_int,
    code: c_int,
    shift: *const c_char,
}

#[repr(C)]
struct KbTelex {
    active: c_int,
    start: c_int,
    raw: [c_char; 48],
}
impl Default for KbTelex {
    fn default() -> Self {
        KbTelex {
            active: 0,
            start: 0,
            raw: [0; 48],
        }
    }
}

extern "C" {
    fn ffx_open() -> c_int;
    fn ffx_width() -> c_int;
    fn ffx_height() -> c_int;
    fn ffx_set_pix(p: *mut u32);
    fn ffx_create(
        which: c_int,
        x: c_int,
        y: c_int,
        w: c_int,
        h: c_int,
        name: *const c_char,
        interactive: c_int,
    ) -> c_int;
    fn ffx_map(which: c_int);
    fn ffx_unmap(which: c_int);
    fn ffx_raise(which: c_int);
    fn ffx_move(which: c_int, x: c_int, y: c_int, w: c_int, h: c_int);
    fn ffx_shape_round(which: c_int, radius: c_int);
    fn ffx_put(which: c_int);
    fn ffx_shape_hud(which: c_int, expanded: c_int);
    fn ffx_poll(e: *mut FfxEv, timeout_ms: c_int) -> c_int;
    fn ffx_firefox_fit(x: c_int, y: c_int, w: c_int, h: c_int) -> c_int;
    fn ffx_focus_firefox();
    fn ffx_capture(out: *mut u32, out_w: c_int, out_h: c_int) -> c_int;
    fn ffx_kc_for_keysym(ks: c_ulong) -> c_int;
    fn ffx_key_tap(kc: c_int, shift: c_int);
    fn ffx_shortcut(ctrl: c_int, alt: c_int, shift: c_int, ks: c_ulong);
    fn ffx_draw_status();
    fn ffx_draw_bottom();
    fn ffx_voice_toggle() -> c_int;
    fn ffx_voice_poll(out: *mut c_char, cap: c_int) -> c_int;
    fn ffx_clip_add_text(t: *const c_char);

    fn nvx_init(w: c_int, h: c_int);
    fn nvx_pixels() -> *mut u32;
    fn nvx_volume_hud_bounds(
        expanded: c_int,
        x: *mut c_int,
        y: *mut c_int,
        w: *mut c_int,
        h: *mut c_int,
    );
    fn nvx_volume_hud_draw(expanded: c_int);
    fn nv_fill(x: c_int, y: c_int, w: c_int, h: c_int, rgb: u32);
    fn nv_rrect(x: c_int, y: c_int, w: c_int, h: c_int, r: c_int, rgb: u32);
    fn nv_rrect_outline(
        x: c_int,
        y: c_int,
        w: c_int,
        h: c_int,
        r: c_int,
        t: c_int,
        rgb: u32,
    );
    fn nv_text(x: c_int, y: c_int, s: c_int, rgb: u32, t: *const c_char);
    fn nv_textw(s: c_int, t: *const c_char) -> c_int;
    // Chữ theo cỡ pixel tường minh (không phụ thuộc thang font_scale của OS).
    fn nv_text_px(x: c_int, y: c_int, px: c_int, rgb: u32, t: *const c_char);
    fn nv_textw_px(t: *const c_char, px: c_int) -> c_int;
    fn nv_text_px_sp(x: c_int, y: c_int, px: c_int, rgb: u32, t: *const c_char, sp: c_int);
    fn nv_textw_px_sp(t: *const c_char, px: c_int, sp: c_int) -> c_int;
    fn nv_icon(cx: c_int, cy: c_int, size: c_int, rgb: u32, cp: c_uint);
    fn nv_read_int(path: *const c_char, def: c_int) -> c_int;

    fn kb_layout(page: c_int, bottom: c_int, toolbar: c_int, g: *mut KbGeo);
    fn kb_draw(g: *const KbGeo, page: c_int, shift: c_int, vi: c_int, icon: *const c_void);
    fn kb_draw_toolbar(g: *const KbGeo, icon: *const c_void);
    fn kb_hit(g: *const KbGeo, page: c_int, x: c_int, y: c_int) -> *const KbKey;
    fn kb_tool_hit(g: *const KbGeo, x: c_int, y: c_int) -> c_int;
    fn kb_clip_total() -> c_int;
    fn kb_clip_rows(g: *const KbGeo) -> c_int;
    fn kb_clip_draw(g: *const KbGeo, offset: c_int);
    fn kb_clip_tap(g: *const KbGeo, offset: c_int, x: c_int, y: c_int) -> c_int;
    fn kb_clip_payload(idx: c_int, out: *mut c_char, cap: usize) -> c_int;
    fn kb_telex_key(
        t: *mut KbTelex,
        text: *mut c_char,
        len: *mut c_int,
        cap: c_int,
        c: c_char,
    );
    fn kb_telex_backspace(t: *mut KbTelex, text: *mut c_char, len: *mut c_int, cap: c_int);
    fn kb_telex_end(t: *mut KbTelex);
}

type c_ulong = u64;

// ---------------- assets ----------------

const FF_LOGO: &[u8] = include_bytes!("../assets/firefox.rgba");
const FAV_GOOGLE: &[u8] = include_bytes!("../assets/fav_google.rgba");
const FAV_SKYSCANNER: &[u8] = include_bytes!("../assets/fav_skyscanner.rgba");
const FAV_TRAVELOKA: &[u8] = include_bytes!("../assets/fav_traveloka.rgba");
const FAV_FACEBOOK: &[u8] = include_bytes!("../assets/fav_facebook.rgba");
const FAV_YOUTUBE: &[u8] = include_bytes!("../assets/fav_youtube.rgba");
const FAV_AMAZON: &[u8] = include_bytes!("../assets/fav_amazon.rgba");
const FAV_WIKIPEDIA: &[u8] = include_bytes!("../assets/fav_wikipedia.rgba");

// ---------------- layout & palette ----------------

const SW: i32 = 1080;
const SH: i32 = 2340;
const STATUS_H: i32 = 72;
const SAFE_BOTTOM: i32 = 72;
const TOP_H: i32 = 156;
const BOT_H: i32 = 228;
const TOP_Y: i32 = STATUS_H; // 72
const BROWSER_BOT_Y: i32 = SH - SAFE_BOTTOM - BOT_H; // 2040
const KB_Y: i32 = 1476;

const BG: u32 = 0x1c1b1f;
const BG_BAR: u32 = 0x1b1a1f;
const CARD: u32 = 0x2e2d33;
const CARD2: u32 = 0x2a2930;
const SHEET: u32 = 0x222126;
const TEXT: u32 = 0xf2f0f4;
const DIM: u32 = 0xc7c5cc;
const MUTED: u32 = 0x8a8890;
const DIVIDER: u32 = 0x3a3940;
const ACCENT: u32 = 0xc4a7ff;
const BLUE: u32 = 0x1e6be0;

// Material Icons codepoints
const I_MENU: u32 = 0xe5d2;
const I_LOCK: u32 = 0xe897;
const I_SEARCH: u32 = 0xe8b6;
const I_MORE: u32 = 0xe5d3;
const I_BACK: u32 = 0xe5cb;
const I_FWD: u32 = 0xe5cc;
const I_ADD: u32 = 0xe145;
const I_CLOSE: u32 = 0xe5cd;
const I_STAR: u32 = 0xe838;
const I_SCHEDULE: u32 = 0xe8b5;
const I_HISTORY: u32 = 0xe889;
const I_DOWNLOAD: u32 = 0xe2c4;
const I_KEY: u32 = 0xe0da;
const I_SETTINGS: u32 = 0xe8b8;
const I_ACCOUNT: u32 = 0xe853;
const I_SHIELD: u32 = 0xe8e8;
const I_SYNC: u32 = 0xe627;
const I_REFRESH: u32 = 0xe5d5;
const I_SHARE: u32 = 0xe80d;

// ---------------- drawing helpers ----------------

fn cstr(s: &str) -> CString {
    CString::new(s.replace('\0', " ")).unwrap_or_else(|_| CString::new("").unwrap())
}

fn fill(x: i32, y: i32, w: i32, h: i32, rgb: u32) {
    unsafe { nv_fill(x, y, w, h, rgb) }
}

fn rrect(x: i32, y: i32, w: i32, h: i32, r: i32, rgb: u32) {
    unsafe { nv_rrect(x, y, w, h, r, rgb) }
}

fn rrect_outline(x: i32, y: i32, w: i32, h: i32, r: i32, t: i32, rgb: u32) {
    unsafe { nv_rrect_outline(x, y, w, h, r, t, rgb) }
}

fn textw(scale: i32, s: &str) -> i32 {
    let c = cstr(s);
    unsafe { nv_textw(scale, c.as_ptr()) }
}

fn text(x: i32, y: i32, scale: i32, rgb: u32, s: &str) {
    let c = cstr(s);
    unsafe { nv_text(x, y, scale, rgb, c.as_ptr()) }
}

fn text_c(cx: i32, y: i32, scale: i32, rgb: u32, s: &str) {
    let w = textw(scale, s);
    text(cx - w / 2, y, scale, rgb, s);
}

fn text_r(xr: i32, y: i32, scale: i32, rgb: u32, s: &str) {
    let w = textw(scale, s);
    text(xr - w, y, scale, rgb, s);
}

fn text_bold(x: i32, y: i32, scale: i32, rgb: u32, s: &str) {
    text(x, y, scale, rgb, s);
    let off = if scale >= 3 { 2 } else { 1 };
    text(x + off, y, scale, rgb, s);
}

fn text_bold_c(cx: i32, y: i32, scale: i32, rgb: u32, s: &str) {
    let w = textw(scale, s);
    text_bold(cx - w / 2, y, scale, rgb, s);
}

// Chữ theo cỡ pixel (px = chiều cao pixel asc-desc của font): dùng cho khay Thẻ và ảnh Trang chủ
// thu nhỏ, nơi cỡ chữ cố định theo thiết kế (24 / 57 / 58 px).
fn textw_px(px: i32, s: &str) -> i32 {
    let c = cstr(s);
    unsafe { nv_textw_px(c.as_ptr(), px) }
}

fn text_px(x: i32, y: i32, px: i32, rgb: u32, s: &str) {
    let c = cstr(s);
    unsafe { nv_text_px(x, y, px, rgb, c.as_ptr()) };
}

fn text_px_c(cx: i32, y: i32, px: i32, rgb: u32, s: &str) {
    let w = textw_px(px, s);
    text_px(cx - w / 2, y, px, rgb, s);
}

// Đậm giả lập + giãn chữ (px mỗi khe) — bám bề rộng và khoảng cách chữ của
// nhãn thẻ / thanh phân đoạn trong ảnh thiết kế (Roboto Bold thật bị thiếu
// trên máy, Roboto thường hẹp hơn ~12% ở cùng chiều cao).
const BOLD_SP: i32 = 3;

fn textw_px_bsp(px: i32, s: &str) -> i32 {
    let c = cstr(s);
    unsafe { nv_textw_px_sp(c.as_ptr(), px, BOLD_SP) }
}

fn text_px_bold_sp(x: i32, y: i32, px: i32, rgb: u32, s: &str) {
    let c = cstr(s);
    unsafe {
        nv_text_px_sp(x, y, px, rgb, c.as_ptr(), BOLD_SP);
        nv_text_px_sp(x + 2, y, px, rgb, c.as_ptr(), BOLD_SP);
    }
}

fn text_px_bold_c_sp(cx: i32, y: i32, px: i32, rgb: u32, s: &str) {
    let w = textw_px_bsp(px, s) + 2;
    text_px_bold_sp(cx - w / 2, y, px, rgb, s);
}

// Đậm giả lập không giãn chữ (dùng cho tiêu đề Tải xuống, tên tệp trên sheet,
// dòng tiến độ trên thẻ thông báo — bám bề rộng chữ trong ảnh thiết kế).
fn textw_px_bold(px: i32, s: &str) -> i32 {
    textw_px(px, s) + 2
}

fn text_px_bold(x: i32, y: i32, px: i32, rgb: u32, s: &str) {
    let c = cstr(s);
    unsafe {
        nv_text_px(x, y, px, rgb, c.as_ptr());
        nv_text_px(x + 2, y, px, rgb, c.as_ptr());
    }
}

fn text_px_bold_c(cx: i32, y: i32, px: i32, rgb: u32, s: &str) {
    let w = textw_px_bold(px, s);
    text_px_bold(cx - w / 2, y, px, rgb, s);
}

fn text_px_r(xr: i32, y: i32, px: i32, rgb: u32, s: &str) {
    let w = textw_px(px, s);
    text_px(xr - w, y, px, rgb, s);
}

fn text_bold_r(xr: i32, y: i32, scale: i32, rgb: u32, s: &str) {
    let w = textw(scale, s);
    text_bold(xr - w, y, scale, rgb, s);
}

fn icon(cx: i32, cy: i32, size: i32, rgb: u32, cp: u32) {
    unsafe { nv_icon(cx, cy, size, rgb, cp) }
}

fn trunc(s: &str, scale: i32, maxw: i32) -> String {
    if textw(scale, s) <= maxw {
        return s.to_string();
    }
    let ell = "...";
    let ew = textw(scale, ell);
    let mut out = String::new();
    for ch in s.chars() {
        let mut trial = out.clone();
        trial.push(ch);
        if textw(scale, &trial) + ew > maxw {
            break;
        }
        out = trial;
    }
    out.push_str(ell);
    out
}

// Như trunc() nhưng theo cỡ chữ pixel tường minh.
fn trunc_px(s: &str, px: i32, maxw: i32) -> String {
    if textw_px(px, s) <= maxw {
        return s.to_string();
    }
    let ell = "...";
    let ew = textw_px(px, ell);
    let mut out = String::new();
    for ch in s.chars() {
        let mut trial = out.clone();
        trial.push(ch);
        if textw_px(px, &trial) + ew > maxw {
            break;
        }
        out = trial;
    }
    out.push_str(ell);
    out
}

// ---- định dạng số / thời gian cho giao diện Tải xuống ----

/// "1,7" (MB, một chữ số thập phân, dấu phẩy kiểu Việt Nam).
fn fmt_mb_vn(bytes: u64) -> String {
    let mb = bytes as f64 / 1048576.0;
    if mb >= 100.0 {
        format!("{:.0}", mb)
    } else {
        format!("{:.1}", mb).replace('.', ",")
    }
}

/// "6,8 MB" / "512 KB" / "980 B".
fn fmt_size_vn(bytes: u64) -> String {
    let b = bytes as f64;
    if b >= 1073741824.0 {
        format!("{:.1} GB", b / 1073741824.0).replace('.', ",")
    } else if b >= 1048576.0 {
        format!("{:.1} MB", b / 1048576.0).replace('.', ",")
    } else if b >= 1024.0 {
        format!("{:.0} KB", b / 1024.0)
    } else {
        format!("{:.0} B", b)
    }
}

/// Nhãn nhóm thời gian: "Vừa xong" / "N phút trước" / "N giờ trước" / "N ngày trước".
fn rel_time_vn(age: u64) -> String {
    if age < 60 {
        "Vừa xong".into()
    } else if age < 3600 {
        format!("{} phút trước", age / 60)
    } else if age < 86400 {
        format!("{} giờ trước", age / 3600)
    } else {
        format!("{} ngày trước", age / 86400)
    }
}

/// Phần mở rộng (chữ thường, tối đa 4 ký tự cho vừa ô 68px của danh sách).
fn ext_label(name: &str) -> String {
    let ext = match name.rfind('.') {
        Some(i) if i + 1 < name.len() => name[i + 1..].to_ascii_lowercase(),
        _ => String::new(),
    };
    ext.chars().take(4).collect()
}

/// Tô phần tiến độ (màu tím) bên trong thẻ thông báo, cắt theo bo góc trái.
fn dl_card_fill(x: i32, y: i32, w: i32, h: i32, r: i32, fw: i32, rgb: u32) {
    let pix = unsafe { nvx_pixels() };
    if pix.is_null() || fw <= 0 {
        return;
    }
    let x1 = (x + fw).min(x + w);
    for py in y..(y + h) {
        if py < 0 || py >= SH {
            continue;
        }
        for px in x..x1 {
            if px < 0 || px >= SW {
                continue;
            }
            if in_rrect(px, py, x, y, w, h, r) {
                unsafe {
                    *pix.add((py * SW + px) as usize) = 0xff000000 | rgb;
                }
            }
        }
    }
}

/// Lấy giá trị chuỗi của khoá `key` trong một đối tượng JSON phẳng (một dòng).
fn json_field_str(s: &str, key: &str) -> Option<String> {
    let pat = format!("\"{}\":\"", key);
    let i = s.find(&pat)? + pat.len();
    let mut out = String::new();
    let mut it = s[i..].chars();
    while let Some(ch) = it.next() {
        match ch {
            '"' => return Some(out),
            '\\' => match it.next()? {
                'n' => out.push('\n'),
                'r' => out.push('\r'),
                't' => out.push('\t'),
                'b' => out.push('\u{0008}'),
                'f' => out.push('\u{000c}'),
                'u' => {
                    let hex: String = it.by_ref().take(4).collect();
                    let cp = u32::from_str_radix(&hex, 16).unwrap_or(0xfffd);
                    if (0xd800..0xdc00).contains(&cp) {
                        let mut it2 = it.by_ref();
                        if it2.next() == Some('\\') && it2.next() == Some('u') {
                            let hex2: String = it2.take(4).collect();
                            let lo = u32::from_str_radix(&hex2, 16).unwrap_or(0xdc00);
                            let full = 0x10000
                                + ((cp - 0xd800) << 10)
                                + (lo.wrapping_sub(0xdc00) & 0x3ff);
                            out.push(char::from_u32(full).unwrap_or('\u{fffd}'));
                        }
                    } else {
                        out.push(char::from_u32(cp).unwrap_or('\u{fffd}'));
                    }
                }
                other => out.push(other),
            },
            c => out.push(c),
        }
    }
    None
}

/// Lấy giá trị số nguyên của khoá `key` trong một đối tượng JSON phẳng.
fn json_field_num(s: &str, key: &str) -> Option<i64> {
    let pat = format!("\"{}\":", key);
    let i = s.find(&pat)? + pat.len();
    let rest = s[i..].trim_start();
    let b = rest.as_bytes();
    let mut e = 0;
    if e < b.len() && b[e] == b'-' {
        e += 1;
    }
    while e < b.len() && b[e].is_ascii_digit() {
        e += 1;
    }
    if e == 0 {
        return None;
    }
    rest[..e].parse().ok()
}

fn blit_u32(src: &[u32], sw: i32, sh: i32, dx: i32, dy: i32, dw: i32, dh: i32) {
    if dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0 || src.len() < (sw * sh) as usize {
        return;
    }
    let pix = unsafe { nvx_pixels() };
    if pix.is_null() {
        return;
    }
    for j in 0..dh {
        let sy = (j * sh / dh).min(sh - 1);
        let py = dy + j;
        if py < 0 || py >= SH {
            continue;
        }
        for i in 0..dw {
            let sx = (i * sw / dw).min(sw - 1);
            let px = dx + i;
            if px < 0 || px >= SW {
                continue;
            }
            let v = src[(sy * sw + sx) as usize] & 0xffffff;
            unsafe { *pix.add((py * SW + px) as usize) = 0xff000000 | v };
        }
    }
}

fn blend_rect(x: i32, y: i32, w: i32, h: i32, rgb: u32, alpha: u32) {
    let pix = unsafe { nvx_pixels() };
    if pix.is_null() {
        return;
    }
    let sr = (rgb >> 16) & 0xff;
    let sg = (rgb >> 8) & 0xff;
    let sb = rgb & 0xff;
    let x0 = x.max(0);
    let y0 = y.max(0);
    let x1 = (x + w).min(SW);
    let y1 = (y + h).min(SH);
    for py in y0..y1 {
        for px in x0..x1 {
            unsafe {
                let p = pix.add((py * SW + px) as usize);
                let d = *p;
                let dr = (d >> 16) & 0xff;
                let dg = (d >> 8) & 0xff;
                let db = d & 0xff;
                let inv = 255 - alpha;
                let r = (sr * alpha + dr * inv) / 255;
                let g = (sg * alpha + dg * inv) / 255;
                let b = (sb * alpha + db * inv) / 255;
                *p = (r << 16) | (g << 8) | b;
            }
        }
    }
}

fn blit_rgba(asset: &[u8], sw: i32, sh: i32, dx: i32, dy: i32, dw: i32, dh: i32) {
    if dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0 {
        return;
    }
    let pix = unsafe { nvx_pixels() };
    if pix.is_null() || asset.len() < (sw * sh * 4) as usize {
        return;
    }
    for j in 0..dh {
        let sy = (j * sh / dh).min(sh - 1);
        let py = dy + j;
        if py < 0 || py >= SH {
            continue;
        }
        for i in 0..dw {
            let sx = (i * sw / dw).min(sw - 1);
            let px = dx + i;
            if px < 0 || px >= SW {
                continue;
            }
            let idx = ((sy * sw + sx) * 4) as usize;
            let a = asset[idx + 3] as u32;
            if a == 0 {
                continue;
            }
            let sr = asset[idx] as u32;
            let sg = asset[idx + 1] as u32;
            let sb = asset[idx + 2] as u32;
            unsafe {
                let p = pix.add((py * SW + px) as usize);
                if a >= 255 {
                    *p = (sr << 16) | (sg << 8) | sb;
                } else {
                    let d = *p;
                    let dr = (d >> 16) & 0xff;
                    let dg = (d >> 8) & 0xff;
                    let db = d & 0xff;
                    let inv = 255 - a;
                    let r = (sr * a + dr * inv) / 255;
                    let g = (sg * a + dg * inv) / 255;
                    let b = (sb * a + db * inv) / 255;
                    *p = (r << 16) | (g << 8) | b;
                }
            }
        }
    }
}

fn in_rrect(px: i32, py: i32, x: i32, y: i32, w: i32, h: i32, r: i32) -> bool {
    if px < x || px >= x + w || py < y || py >= y + h {
        return false;
    }
    let cxl = x + r;
    let cxr = x + w - r - 1;
    let cyt = y + r;
    let cyb = y + h - r - 1;
    let qx = if px < cxl {
        cxl
    } else if px > cxr {
        cxr
    } else {
        px
    };
    let qy = if py < cyt {
        cyt
    } else if py > cyb {
        cyb
    } else {
        py
    };
    let dx = px - qx;
    let dy = py - qy;
    dx * dx + dy * dy <= r * r
}

fn lerp_rgb(c0: u32, c1: u32, f: f32) -> u32 {
    let f = f.clamp(0.0, 1.0);
    let r = (((c0 >> 16) & 0xff) as f32 * (1.0 - f) + ((c1 >> 16) & 0xff) as f32 * f) as u32;
    let g = (((c0 >> 8) & 0xff) as f32 * (1.0 - f) + ((c1 >> 8) & 0xff) as f32 * f) as u32;
    let b = ((c0 & 0xff) as f32 * (1.0 - f) + (c1 & 0xff) as f32 * f) as u32;
    (r << 16) | (g << 8) | b
}

// Viền bo góc nhiều màu kiểu conic (viền thẻ đang chọn trong khay Thẻ): màu
// tại mỗi điểm trên viền suy ra từ góc so với tâm thẻ, nội suy giữa các mốc
// (góc độ, màu); mốc đầu tiên phải ở 0 độ, góc quay theo chiều kim đồng hồ
// (0° = bên phải, 90° = phía dưới).
fn rrect_ring_conic(x: i32, y: i32, w: i32, h: i32, r: i32, t: i32, stops: &[(f32, u32)]) {
    let pix = unsafe { nvx_pixels() };
    if pix.is_null() || stops.is_empty() || w <= 0 || h <= 0 || t <= 0 {
        return;
    }
    let cx = x as f32 + w as f32 / 2.0;
    let cy = y as f32 + h as f32 / 2.0;
    let n = stops.len();
    for py in y..y + h {
        if py < 0 || py >= SH {
            continue;
        }
        for px in x..x + w {
            if px < 0 || px >= SW {
                continue;
            }
            if !in_rrect(px, py, x, y, w, h, r) {
                continue;
            }
            if in_rrect(px, py, x + t, y + t, w - 2 * t, h - 2 * t, (r - t).max(0)) {
                continue;
            }
            let mut ang = (py as f32 - cy).atan2(px as f32 - cx).to_degrees();
            if ang < 0.0 {
                ang += 360.0;
            }
            let mut c = stops[0].1;
            for k in 0..n {
                let (a0, c0) = stops[k];
                let (a1, c1) = if k + 1 < n {
                    stops[k + 1]
                } else {
                    (stops[0].0 + 360.0, stops[0].1)
                };
                let a = if ang >= a0 { ang } else { ang + 360.0 };
                if a >= a0 && a <= a1 {
                    let f = if a1 > a0 { (a - a0) / (a1 - a0) } else { 0.0 };
                    c = lerp_rgb(c0, c1, f);
                    break;
                }
            }
            unsafe {
                *pix.add((py * SW + px) as usize) = c;
            }
        }
    }
}

// Hình chữ nhật bo góc tô gradient dọc (trên -> dưới), nội suy theo căn bậc
// hai của tỉ lệ chiều cao để sáng nhanh ở nửa trên rồi chững lại (giống thẻ
// thông báo cập nhật trong ảnh Trang chủ thu nhỏ).
fn vgrad_rrect(x: i32, y: i32, w: i32, h: i32, r: i32, c0: u32, c1: u32) {
    let pix = unsafe { nvx_pixels() };
    if pix.is_null() || w <= 0 || h <= 1 {
        return;
    }
    for py in y..y + h {
        if py < 0 || py >= SH {
            continue;
        }
        let f = ((py - y) as f32 / (h - 1) as f32).sqrt();
        let c = lerp_rgb(c0, c1, f);
        for px in x..x + w {
            if px < 0 || px >= SW || !in_rrect(px, py, x, y, w, h, r) {
                continue;
            }
            unsafe {
                *pix.add((py * SW + px) as usize) = c;
            }
        }
    }
}

// Đoạn thẳng dày có đầu bo tròn: tô mọi pixel cách đoạn ≤ r.
fn thick_seg(x0: i32, y0: i32, x1: i32, y1: i32, r: f32, c: u32) {
    let pix = unsafe { nvx_pixels() };
    if pix.is_null() {
        return;
    }
    let (fx0, fy0, fx1, fy1) = (x0 as f32, y0 as f32, x1 as f32, y1 as f32);
    let dx = fx1 - fx0;
    let dy = fy1 - fy0;
    let l2 = (dx * dx + dy * dy).max(1e-3);
    let xa = (fx0.min(fx1) - r).floor() as i32;
    let xb = (fx0.max(fx1) + r).ceil() as i32;
    let ya = (fy0.min(fy1) - r).floor() as i32;
    let yb = (fy0.max(fy1) + r).ceil() as i32;
    for py in ya..=yb {
        if py < 0 || py >= SH {
            continue;
        }
        for px in xa..=xb {
            if px < 0 || px >= SW {
                continue;
            }
            let (qx, qy) = (px as f32 - fx0, py as f32 - fy0);
            let t = ((qx * dx + qy * dy) / l2).clamp(0.0, 1.0);
            let ex = qx - t * dx;
            let ey = qy - t * dy;
            if ex * ex + ey * ey <= r * r {
                unsafe {
                    *pix.add((py * SW + px) as usize) = c;
                }
            }
        }
    }
}

fn draw_tabs_badge(cx: i32, cy: i32, color: u32, count: usize) {
    rrect_outline(cx - 26, cy - 26, 52, 52, 10, 4, color);
    let s = count.max(1).to_string();
    let w = textw(2, &s);
    text(cx - w / 2, cy - 16, 2, color, &s);
}

// ---- biểu tượng nét mảnh (tự vẽ) cho giao diện Tải xuống ----

/// Cung tròn nét dày (góc theo màn hình: 0° = phải, 90° = xuống, 180° = trái).
fn arc_seg(cx: i32, cy: i32, rad: f32, r: f32, a0: f32, a1: f32, c: u32) {
    let steps = (((a1 - a0).abs() / 9.0).ceil() as i32).max(2);
    let mut prev: Option<(i32, i32)> = None;
    for k in 0..=steps {
        let a = (a0 + (a1 - a0) * k as f32 / steps as f32).to_radians();
        let px = cx + (rad * a.cos()).round() as i32;
        let py = cy + (rad * a.sin()).round() as i32;
        if let Some((qx, qy)) = prev {
            thick_seg(qx, qy, px, py, r, c);
        }
        prev = Some((px, py));
    }
}

/// Biểu tượng tải xuống nét mảnh: mũi tên chỉ xuống + khay cong bên dưới
/// (cùng kiểu với biểu tượng trong ảnh tham chiếu). Tâm (cx,cy); s = 1.0 cho
/// vùng mực ~44x48 px.
fn icon_download_outline(cx: i32, cy: i32, s: f32, c: u32) {
    let r = 2.6 * s;
    let v = |d: f32| (d * s).round() as i32;
    // Thân mũi tên (dọc) + đầu mũi tên chữ V.
    thick_seg(cx, cy - v(22.0), cx, cy + v(4.0), r, c);
    thick_seg(cx - v(16.0), cy - v(9.0), cx, cy + v(6.0), r, c);
    thick_seg(cx + v(16.0), cy - v(9.0), cx, cy + v(6.0), r, c);
    // Khay cong (cung tròn hướng xuống, hai đầu hơi hếch lên).
    arc_seg(cx, cy - v(2.0), 23.5 * s, r, 40.0, 140.0, c);
}

/// Biểu tượng sách mở nét mảnh: hai trang bo góc ở phía ngoài, gáy ở giữa,
/// trang trái có 3 dòng chữ.
fn icon_book_outline(cx: i32, cy: i32, w: i32, h: i32, c: u32) {
    let r = 1.7;
    let xl = cx - w / 2;
    let xr = cx + w / 2 - 1;
    let xs = cx - 2;
    let xt = cx + 2;
    let y0 = cy - h / 2 + 1;
    let y1 = cy + h / 2 - 1;
    let cr = 7.0;
    let ci = cr as i32;
    // Trang trái (bo hai góc ngoài bên trái).
    thick_seg(xl + ci, y0, xs, y0, r, c);
    thick_seg(xl, y0 + ci, xl, y1 - ci, r, c);
    thick_seg(xl + ci, y1, xs, y1, r, c);
    thick_seg(xs, y0, xs, y1, r, c);
    arc_seg(xl + ci, y0 + ci, cr, r, 270.0, 180.0, c);
    arc_seg(xl + ci, y1 - ci, cr, r, 180.0, 90.0, c);
    // Trang phải (bo hai góc ngoài bên phải).
    thick_seg(xt, y0, xr - ci, y0, r, c);
    thick_seg(xr, y0 + ci, xr, y1 - ci, r, c);
    thick_seg(xt, y1, xr - ci, y1, r, c);
    thick_seg(xt, y0, xt, y1, r, c);
    arc_seg(xr - ci, y0 + ci, cr, r, 270.0, 360.0, c);
    arc_seg(xr - ci, y1 - ci, cr, r, 0.0, 90.0, c);
    // Ba dòng chữ trên trang trái.
    for k in 0..3 {
        fill(xl + 5, y0 + 10 + k * 9, (xs - xl - 10).max(6), 3, c);
    }
}

/// Biểu tượng tờ tệp nét mảnh: khung chữ nhật, góc trên-phải gấp (nếp gấp
/// hình tam giác vuông cạnh `fold`).
fn icon_doc_outline(x0: i32, y0: i32, w: i32, h: i32, fold: i32, c: u32) {
    let r = 1.6;
    let x1 = x0 + w - 1;
    let y1 = y0 + h - 1;
    thick_seg(x0, y0, x0, y1, r, c); // cạnh trái
    thick_seg(x0, y1, x1, y1, r, c); // cạnh dưới
    thick_seg(x1, y0 + fold, x1, y1, r, c); // cạnh phải (dưới nếp gấp)
    thick_seg(x0, y0, x1 - fold, y0, r, c); // cạnh trên (tới nếp gấp)
    thick_seg(x1 - fold, y0, x1, y0 + fold, r, c); // cạnh chéo của nếp gấp
    thick_seg(x1 - fold, y0, x1 - fold, y0 + fold, r, c); // nếp gấp dọc
    thick_seg(x1 - fold, y0 + fold, x1, y0 + fold, r, c); // nếp gấp ngang
}

fn domain_of(url: &str) -> String {
    let u = url.trim();
    if u.is_empty() || u == "about:blank" {
        return "Tìm kiếm hoặc nhập địa chỉ".into();
    }
    let no_scheme = match u.find("://") {
        Some(i) => &u[i + 3..],
        None => u,
    };
    let host = no_scheme.split('/').next().unwrap_or(no_scheme);
    let host = host.split('?').next().unwrap_or(host);
    let host = host.strip_prefix("www.").unwrap_or(host);
    if host.is_empty() {
        u.to_string()
    } else {
        host.to_string()
    }
}

// Tên tệp gợi ý cho ảnh từ URL: lấy đoạn cuối đường dẫn, giải mã %XX, bỏ ký
// tự không an toàn cho tên tệp. Không có phần mở rộng thì script lưu ảnh sẽ
// tự thêm theo Content-Type sau khi tải.
fn image_file_name(url: &str) -> String {
    let u = url.trim();
    let no_frag = u.split('#').next().unwrap_or(u);
    let no_query = no_frag.split('?').next().unwrap_or(no_frag);
    let seg = if let Some(i) = no_query.find("://") {
        let rest = &no_query[i + 3..];
        match rest.find('/') {
            Some(j) => &rest[j + 1..],
            None => "",
        }
    } else if no_query.starts_with("data:") {
        ""
    } else {
        no_query
    };
    let last = seg.rsplit('/').next().unwrap_or("");
    let mut dec = Vec::with_capacity(last.len());
    let b = last.as_bytes();
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%' && i + 2 < b.len() {
            let hx = |c: u8| -> Option<u8> {
                match c {
                    b'0'..=b'9' => Some(c - b'0'),
                    b'a'..=b'f' => Some(c - b'a' + 10),
                    b'A'..=b'F' => Some(c - b'A' + 10),
                    _ => None,
                }
            };
            if let (Some(h), Some(l)) = (hx(b[i + 1]), hx(b[i + 2])) {
                dec.push((h << 4) | l);
                i += 3;
                continue;
            }
        }
        dec.push(b[i]);
        i += 1;
    }
    let raw = String::from_utf8_lossy(&dec);
    let mut out = String::new();
    for ch in raw.chars() {
        if ch.is_alphanumeric() || matches!(ch, '.' | '-' | '_' | ' ') {
            out.push(ch);
        } else {
            out.push('_');
        }
    }
    let trimmed = out.trim_matches(|c: char| c == '.' || c == ' ');
    let mut name: String = trimmed.chars().take(80).collect();
    if name.is_empty() {
        name = "image".into();
    }
    name
}

// Script WebDriver:ExecuteAsyncScript (ngữ cảnh chrome, system principal):
// tải URL của ảnh bằng fetch (kèm cookie) rồi ghi vào /opt/state/Downloads
// qua IOUtils; tự thêm phần mở rộng theo Content-Type nếu tên chưa có và
// tránh ghi đè tệp đã tồn tại. Trả "ok:<đường dẫn>:<số byte>:<content-type>"
// hoặc "ERR:<lý do>".
fn build_save_image_script(url: &str, name: &str) -> String {
    format!(
        r#"var cb=arguments[arguments.length-1];(async function(){{try{{var url={url};var r=await fetch(url,{{credentials:"include"}});if(!r.ok)throw new Error("HTTP "+r.status);var ct=(r.headers.get("content-type")||"").toLowerCase();var b=new Uint8Array(await r.arrayBuffer());var name={name};if(name.indexOf(".")<0){{var ext=".jpg";if(ct.indexOf("png")>=0)ext=".png";else if(ct.indexOf("gif")>=0)ext=".gif";else if(ct.indexOf("webp")>=0)ext=".webp";else if(ct.indexOf("svg")>=0)ext=".svg";else if(ct.indexOf("avif")>=0)ext=".avif";else if(ct.indexOf("icon")>=0)ext=".ico";name+=ext;}}var dir="/opt/state/Downloads";var p=PathUtils.join(dir,name);var i=1;while(await IOUtils.exists(p)){{var dot=name.lastIndexOf(".");var bn=dot>0?name.slice(0,dot)+"-"+i+name.slice(dot):name+"-"+i;p=PathUtils.join(dir,bn);i++;}}await IOUtils.write(p,b);cb("ok:"+p+":"+b.length+":"+ct);}}catch(e){{cb("ERR:"+e.message);}}}})();"#,
        url = json_str(url),
        name = json_str(name)
    )
}

fn is_home_url(url: &str) -> bool {
    let u = url.trim();
    u.is_empty() || u == "about:blank" || u == "about:newtab" || u == "about:home"
}

// URL Firefox báo về đã tới đích chưa (bỏ khác biệt hoa/thường, dấu / cuối,
// đường dẫn/tham số thêm sau host, vd. https://www.youtube.com -> /watch?...).
fn same_page(a: &str, b: &str) -> bool {
    fn norm(s: &str) -> String {
        let mut t = s.trim().to_lowercase();
        while t.ends_with('/') {
            t.pop();
        }
        t
    }
    let x = norm(a);
    let y = norm(b);
    if x.is_empty() || y.is_empty() {
        return false;
    }
    x == y || x.starts_with(&format!("{}/", y)) || y.starts_with(&format!("{}/", x))
}

// Thời gian tối đa giữ đích đến trên UI khi Firefox chưa kịp rời trang cũ.
const NAV_PENDING_MS: u64 = 6000;

// ---------------- Marionette client ----------------

struct Tab {
    title: String,
    url: String,
}

struct Marionette {
    s: TcpStream,
    mid: u32,
}

fn read_msg(s: &mut TcpStream) -> Option<String> {
    let mut hdr = Vec::new();
    let mut b = [0u8; 1];
    loop {
        s.read_exact(&mut b).ok()?;
        if b[0] == b':' {
            break;
        }
        hdr.push(b[0]);
        if hdr.len() > 16 {
            return None;
        }
    }
    let n: usize = std::str::from_utf8(&hdr).ok()?.trim().parse().ok()?;
    let mut data = vec![0u8; n];
    s.read_exact(&mut data).ok()?;
    Some(String::from_utf8_lossy(&data).into_owned())
}

fn json_str(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 2);
    out.push('"');
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

fn extract_value_string(resp: &str) -> Option<String> {
    let key = "\"value\":";
    let i = resp.find(key)?;
    let bytes = resp.as_bytes();
    let mut p = i + key.len();
    while p < bytes.len() && (bytes[p] as char).is_whitespace() {
        p += 1;
    }
    if p >= bytes.len() || bytes[p] != b'"' {
        return None;
    }
    p += 1;
    let mut out = String::new();
    let chars: Vec<char> = resp[p..].chars().collect();
    let mut k = 0;
    while k < chars.len() {
        let c = chars[k];
        if c == '"' {
            return Some(out);
        }
        if c == '\\' {
            k += 1;
            if k >= chars.len() {
                break;
            }
            match chars[k] {
                'n' => out.push('\n'),
                'r' => out.push('\r'),
                't' => out.push('\t'),
                'b' => out.push('\u{0008}'),
                'f' => out.push('\u{000c}'),
                '/' => out.push('/'),
                '\\' => out.push('\\'),
                '"' => out.push('"'),
                'u' => {
                    let mut hex = String::new();
                    for j in 1..=4 {
                        if k + j < chars.len() {
                            hex.push(chars[k + j]);
                        }
                    }
                    if let Ok(cp) = u32::from_str_radix(&hex, 16) {
                        if let Some(ch) = char::from_u32(cp) {
                            out.push(ch);
                        }
                    }
                    k += 4;
                }
                other => out.push(other),
            }
        } else {
            out.push(c);
        }
        k += 1;
    }
    None
}

impl Marionette {
    fn connect() -> Option<Marionette> {
        let addr = SocketAddr::from(([127, 0, 0, 1], 2828));
        let mut s = TcpStream::connect_timeout(&addr, Duration::from_millis(250)).ok()?;
        s.set_read_timeout(Some(Duration::from_secs(3))).ok()?;
        s.set_write_timeout(Some(Duration::from_secs(2))).ok()?;
        let _hello = read_msg(&mut s)?;
        let mut m = Marionette { s, mid: 1 };
        m.cmd_raw("WebDriver:NewSession", "{}")?;
        m.cmd_raw("Marionette:SetContext", "{\"value\":\"chrome\"}")?;
        Some(m)
    }

    fn cmd_raw(&mut self, cmd: &str, params: &str) -> Option<String> {
        let msg = format!("[0,{},\"{}\",{}]", self.mid, cmd, params);
        self.mid += 1;
        let frame = format!("{}:{}", msg.len(), msg);
        self.s.write_all(frame.as_bytes()).ok()?;
        let resp = read_msg(&mut self.s)?;
        if resp.contains("\"error\":") {
            return None;
        }
        Some(resp)
    }

    fn eval(&mut self, script: &str) -> Option<String> {
        let params = format!("{{\"script\":{},\"args\":[]}}", json_str(script));
        let resp = self.cmd_raw("WebDriver:ExecuteScript", &params)?;
        extract_value_string(&resp)
    }

    fn set_ctx(&mut self, name: &str) -> bool {
        self.cmd_raw(
            "Marionette:SetContext",
            &format!("{{\"value\":\"{}\"}}", name),
        )
        .is_some()
    }

    // Chạy script trong ngữ cảnh trang (content) rồi trả lại chrome.
    fn eval_content(&mut self, script: &str) -> Option<String> {
        if !self.set_ctx("content") {
            return None;
        }
        let r = self.eval(script);
        self.set_ctx("chrome");
        r
    }

    fn navigate(&mut self, url: &str) -> bool {
        let script = format!(
            "var u=Services.io.newURI({}); gBrowser.selectedBrowser.loadURI(u,{{triggeringPrincipal:Services.scriptSecurityManager.getSystemPrincipal()}}); return \"ok\";",
            json_str(url)
        );
        self.eval(&script).is_some()
    }
    fn new_tab(&mut self) -> bool {
        self.eval("var t=gBrowser.addTab(\"about:blank\",{triggeringPrincipal:Services.scriptSecurityManager.getSystemPrincipal()}); gBrowser.selectedTab=t; return \"ok\";").is_some()
    }
    fn close_tab(&mut self, idx: usize) -> bool {
        let s = format!("gBrowser.removeTab(gBrowser.tabs[{}]); return \"ok\";", idx);
        self.eval(&s).is_some()
    }
    fn select_tab(&mut self, idx: usize) -> bool {
        let s = format!("gBrowser.selectedTab=gBrowser.tabs[{}]; return \"ok\";", idx);
        self.eval(&s).is_some()
    }
    fn go_back(&mut self) -> bool {
        self.eval("gBrowser.selectedBrowser.goBack(); return \"ok\";").is_some()
    }
    fn go_forward(&mut self) -> bool {
        self.eval("gBrowser.selectedBrowser.goForward(); return \"ok\";").is_some()
    }
    fn reload(&mut self) -> bool {
        self.eval("gBrowser.selectedBrowser.reload(); return \"ok\";").is_some()
    }
    fn eval_async(&mut self, script: &str) -> (Option<String>, String) {
        self.eval_async_t(script, 5000)
    }
    fn eval_async_t(&mut self, script: &str, timeout_ms: u64) -> (Option<String>, String) {
        let params = format!(
            "{{\"script\":{},\"args\":[],\"scriptTimeout\":{}}}",
            json_str(script),
            timeout_ms
        );
        let msg = format!("[0,{},\"WebDriver:ExecuteAsyncScript\",{}]", self.mid, params);
        self.mid += 1;
        let frame = format!("{}:{}", msg.len(), msg);
        if self.s.write_all(frame.as_bytes()).is_err() {
            return (None, "write_err".into());
        }
        let resp = match read_msg(&mut self.s) {
            Some(r) => r,
            None => return (None, "read_err".into()),
        };
        if resp.contains("\"error\":") {
            return (None, resp);
        }
        let v = extract_value_string(&resp);
        (v, resp)
    }
}

const JS_STATE: &str = "var b=gBrowser.selectedBrowser; var tabs=Array.from(gBrowser.tabs).map(t=>((t.label||'')+String.fromCharCode(28)+(t.linkedBrowser&&t.linkedBrowser.currentURI?t.linkedBrowser.currentURI.spec:''))); var head=[gBrowser.tabs.length,gBrowser.tabContainer.selectedIndex,b.currentURI?b.currentURI.spec:'',b.contentTitle||'',gBrowser.canGoBack?1:0,gBrowser.canGoForward?1:0].join(String.fromCharCode(31)); return head+String.fromCharCode(30)+tabs.join(String.fromCharCode(29));";

// Danh sách Dấu trang / Lịch sử: truy vấn Places (SQLite của Firefox) qua
// Marionette ExecuteAsyncScript, trả "<title>\u001c<url>\u001d..." về Rust vẽ.
const JS_LIST_BOOKMARKS: &str = "var cb=arguments[arguments.length-1]; var out=[]; try { var M=ChromeUtils.importESModule(\"resource://gre/modules/PlacesUtils.sys.mjs\"); var PU=M.PlacesUtils||M.default||M; PU.promiseDBConnection().then(function(db){ return db.execute(\"SELECT COALESCE(NULLIF(b.title,''), p.url) AS t, p.url AS u FROM moz_bookmarks b JOIN moz_places p ON b.fk=p.id WHERE b.type=1 AND p.url IS NOT NULL ORDER BY b.dateAdded DESC LIMIT 24\"); }).then(function(rows){ for (var i=0;i<rows.length;i++){ out.push(rows[i].getResultByName('t')+String.fromCharCode(28)+rows[i].getResultByName('u')); } cb(out.join(String.fromCharCode(29))); }, function(e){ cb('ERR:'+(e&&e.message?e.message:e)); }); } catch(e) { cb('EXC:'+(e&&e.message?e.message:e)); }";
const JS_LIST_HISTORY: &str = "var cb=arguments[arguments.length-1]; var out=[]; try { var M=ChromeUtils.importESModule(\"resource://gre/modules/PlacesUtils.sys.mjs\"); var PU=M.PlacesUtils||M.default||M; PU.promiseDBConnection().then(function(db){ return db.execute(\"SELECT COALESCE(NULLIF(p.title,''), p.url) AS t, p.url AS u FROM moz_places p WHERE p.hidden=0 AND p.last_visit_date>0 ORDER BY p.last_visit_date DESC LIMIT 24\"); }).then(function(rows){ for (var i=0;i<rows.length;i++){ out.push(rows[i].getResultByName('t')+String.fromCharCode(28)+rows[i].getResultByName('u')); } cb(out.join(String.fromCharCode(29))); }, function(e){ cb('ERR:'+(e&&e.message?e.message:e)); }); } catch(e) { cb('EXC:'+(e&&e.message?e.message:e)); }";

// Danh sách tải xuống của Gecko (Downloads.PUBLIC): mỗi dòng
// "<path>\u001c<leafName>\u001c<url>\u001c<state>\u001c<cur>\u001c<total>\u001c<ok>\u001c<error>\u001c<canceled>".
const JS_DL_LIST: &str = "var cb=arguments[arguments.length-1];(async function(){try{var M=ChromeUtils.importESModule(\"resource://gre/modules/Downloads.sys.mjs\");var D=M.Downloads||M.default||M;var list=await D.getList(D.PUBLIC);var items=await list.getAll();var out=[];for(var i=0;i<items.length;i++){var d=items[i];var p='',n='',u='',st='',cur=0,tot=0,ok=0,er='',can=0;try{p=d.target.path||'';}catch(e){}try{n=d.target.leafName||'';}catch(e){}try{u=d.source.url||'';}catch(e){}try{st=String(d.state);}catch(e){}try{cur=d.currentBytes||0;}catch(e){}try{tot=d.totalBytes||0;}catch(e){}try{ok=d.succeeded?1:0;}catch(e){}try{er=d.error?String(d.error):'';}catch(e){}try{can=d.canceled?1:0;}catch(e){}out.push([p,n,u,st,cur,tot,ok,er,can].join(String.fromCharCode(28)));}cb(out.join(String.fromCharCode(29)));}catch(e){cb('ERR:'+(e&&e.message?e.message:String(e)));}})();";

// Huỷ một tải xuống theo đường đích (__PATH__ được thay bằng chuỗi JSON).
const JS_DL_CANCEL: &str = "var cb=arguments[arguments.length-1];var P=__PATH__;(async function(){try{var M=ChromeUtils.importESModule(\"resource://gre/modules/Downloads.sys.mjs\");var D=M.Downloads||M.default||M;var list=await D.getList(D.PUBLIC);var items=await list.getAll();var hit=0;for(var i=0;i<items.length;i++){var d=items[i];try{if(d.target&&d.target.path===P){if(d.cancel)d.cancel();hit++;}}catch(e){}}cb('ok:'+hit);}catch(e){cb('ERR:'+(e&&e.message?e.message:String(e)));}})();";

// Móc bắt liên kết tải xuống trong trang (cài một lần cho mỗi trang, giữ lại
// sau khi điều hướng trong cùng tài liệu). Trả "inst:"/"has:" + JSON của
// window.__ffxDl (nếu người dùng vừa bấm một liên kết tải xuống).
const JS_DL_HOOK: &str = "(function(){function cur(){return window.__ffxDl?JSON.stringify(window.__ffxDl):'';}if(window.__ffxDlInstalled)return 'has:'+cur();window.__ffxDlInstalled=true;var EXTS=/\\.(qeapp|vqea|apk|zip|7z|rar|tar|gz|xz|bz2|pdf|png|jpg|jpeg|gif|webp|svg|mp3|mp4|mkv|mov|avi|wav|ogg|flac|epub|doc|docx|xls|xlsx|ppt|pptx|txt|csv|json|xml|bin|img|iso|exe|msi|deb|rpm|sh|py|js|html|htm)$/i;function isDl(a){if(!a||!a.href)return false;if(a.hasAttribute('download'))return true;var h=a.getAttribute('href')||'';if(h.indexOf('blob:')===0||h.indexOf('data:')===0||h.indexOf('javascript:')===0||h.indexOf('#')===0)return false;var p=a.pathname||'';try{p=decodeURIComponent(p);}catch(e){}return EXTS.test(p);}window.__ffxDlAllow=false;document.addEventListener('click',function(ev){var a=ev.target&&ev.target.closest?ev.target.closest('a[href]'):null;if(!a||!isDl(a))return;if(window.__ffxDlAllow){window.__ffxDlAllow=false;return;}ev.preventDefault();ev.stopPropagation();var u=a.href;var name=(a.getAttribute('download')||'').trim();if(!name){try{name=decodeURIComponent(new URL(u,location.href).pathname.split('/').pop()||'');}catch(e){}}if(!name)name='download';window.__ffxDl={url:u,name:name,size:-1,attr:1,ts:Date.now()};window.__ffxDlGo=function(){var na=document.createElement('a');na.href=u;na.setAttribute('download',window.__ffxDl?window.__ffxDl.name:name);window.__ffxDlAllow=true;(document.body||document.documentElement).appendChild(na);na.click();na.remove();};try{fetch(u,{method:'HEAD',credentials:'include'}).then(function(r){var n=parseInt(r.headers.get('content-length')||'-1',10);if(window.__ffxDl&&window.__ffxDl.url===u)window.__ffxDl.size=(isNaN(n)?-1:n);}).catch(function(){});}catch(e){}},true);return 'inst:'+cur();})()";

const LIST_Y0: i32 = TOP_Y + TOP_H + 24;
const LIST_ROW_H: i32 = 136;
const LIST_MAX_ROWS: usize = 14;

// Màn hình Tải xuống + thẻ thông báo tải xuống trong trình duyệt.
const DL_MAX_CARDS: usize = 9;
const DL_ROW_Y0: i32 = 561;
const DL_ROW_H: i32 = 175;
const DL_CARD_X: i32 = 60;
const DL_CARD_Y: i32 = 1796;
const DL_CARD_W: i32 = 956;
const DL_CARD_H: i32 = 154;
const DL_CARD_R: i32 = 37;
const DL_CARD_BG: u32 = 0xbcbdc1;
const DL_CARD_PROG: u32 = 0x956eff;
const DL_CARD_INK: u32 = 0x141216;
// Thẻ "đã tải xong" thấp hơn thẻ đang tải (một dòng tên), đáy trùng nhau;
// bên phải là nút viền tím «Tải xuống» (chữ tím đậm, nền trong suốt).
const DL_DONE_Y: i32 = 1811;
const DL_DONE_H: i32 = 137;
const DL_DONE_PILL_X: i32 = 742;
const DL_DONE_PILL_Y: i32 = 1820;
const DL_DONE_PILL_W: i32 = 261;
const DL_DONE_PILL_H: i32 = 110;
const DL_DONE_PILL_R: i32 = 26;
const DL_DONE_PILL_BORDER: u32 = 0x40348c;
const DL_DONE_PILL_INK: u32 = 0x372b7e;

// Khay Thẻ: lưới 2 cột x 3 hàng (6 thẻ mỗi trang), mỗi thẻ 473x504 kèm logo +
// tên thẻ canh giữa ngay bên dưới; chọn thẻ thì vẽ viền gradient quanh thẻ.
const TAB_COLS: usize = 2;
const TAB_ROWS: usize = 3;
const TAB_PAGE: usize = TAB_COLS * TAB_ROWS;
const TAB_CARD_X0: i32 = 46;
const TAB_CARD_Y0: i32 = 168;
const TAB_CARD_W: i32 = 473;
const TAB_CARD_H: i32 = 504;
const TAB_COL_PITCH: i32 = 515; // 473 + 42
const TAB_ROW_PITCH: i32 = 596; // 504 + 92 (logo + tên thẻ)
const TAB_SEG_Y: i32 = 1968;
const TAB_SEG_H: i32 = 115;
const TAB_PILL_X: i32 = 477;
const TAB_PILL_W: i32 = 124;
const TAB_BTN_Y: i32 = 2208;
const TAB_BTN_R: i32 = 62;
const TAB_TRASH_X: i32 = 131;
const TAB_ADD_X: i32 = 539;
const TAB_CHECK_X: i32 = 948;
// Nút × đóng từng thẻ ở góc trên-phải mỗi thẻ (tâm cách mép phải/trên).
const TAB_CLOSE_DX: i32 = 54;
const TAB_CLOSE_DY: i32 = 54;
const TAB_CLOSE_R: i32 = 30;
const TAB_CLOSE_HIT: i32 = 46;

// Mốc màu viền thẻ đang chọn: góc theo chiều kim đồng hồ (0° = phải,
// 90° = dưới, 180° = trái, 270° = trên). Đo từ ảnh tham chiếu: tím mờ ở
// đỉnh, tím oải hương sườn phải, cam san hô chéo dưới-phải, hồng đào cạnh
// dưới và cạnh trái, chuyển tím sẫm ở góc trên.
const TAB_RING_STOPS: [(f32, u32); 23] = [
    (0.0, 0xbc8ad1),
    (22.0, 0xb68ed7),
    (38.0, 0xb490de),
    (48.0, 0xe79375),
    (67.0, 0xea9476),
    (82.0, 0xe79184),
    (97.0, 0xe29099),
    (112.0, 0xdd90a3),
    (127.0, 0xd390b5),
    (142.0, 0xcb8eaa),
    (157.0, 0xd58e9b),
    (172.0, 0xda8e92),
    (187.0, 0xe38b8c),
    (202.0, 0xe58b7b),
    (217.0, 0xbd7965),
    (228.0, 0x6c5478),
    (245.0, 0x6b5679),
    (265.0, 0x6f5976),
    (285.0, 0x765c72),
    (305.0, 0x6a5766),
    (321.0, 0xb4788a),
    (338.0, 0xc98dab),
    (352.0, 0xc78ac3),
];

struct State {
    tabs: Vec<Tab>,
    sel: usize,
    url: String,
    title: String,
    back: bool,
    fwd: bool,
}

fn parse_state(s: &str) -> Option<State> {
    let mut parts = s.splitn(2, '\u{1e}');
    let head = parts.next()?;
    let tabs_part = parts.next().unwrap_or("");
    let hf: Vec<&str> = head.split('\u{1f}').collect();
    if hf.len() < 6 {
        return None;
    }
    let _n: usize = hf[0].parse().ok()?;
    let sel: usize = hf[1].parse().unwrap_or(0);
    let url = hf[2].to_string();
    let title = hf[3].to_string();
    let back = hf[4] == "1";
    let fwd = hf[5] == "1";
    let mut tabs = Vec::new();
    for row in tabs_part.split('\u{1d}') {
        if row.is_empty() {
            continue;
        }
        let mut it = row.splitn(2, '\u{1c}');
        let label = it.next().unwrap_or("").to_string();
        let u = it.next().unwrap_or("").to_string();
        tabs.push(Tab { title: label, url: u });
    }
    Some(State {
        tabs,
        sel,
        url,
        title,
        back,
        fwd,
    })
}

// ---------------- app ----------------

#[derive(Clone, Copy, PartialEq, Debug)]
enum Screen {
    Home,
    Browser,
    Menu,
    Settings,
    Tabs,
    List,
    Downloads,
    DlSheet,
}

// Một tệp đã tải xong trong /opt/state/Downloads (dùng cho màn hình Tải xuống).
#[derive(Clone)]
struct DlEntry {
    name: String,
    size: u64,
    mtime: u64,
}

// Lời mời tải xuống từ một liên kết trong trang (sheet xác nhận).
#[derive(Clone)]
struct DlOffer {
    url: String,
    name: String,
    domain: String,
    size: i64,
    // true: lời mời "Lưu ảnh" (giữ chạm vào <img>), xác nhận sẽ tải ảnh trong
    // tiến trình chrome rồi ghi thẳng vào /opt/state/Downloads.
    is_image: bool,
}

// Thẻ thông báo tải xuống trong trình duyệt (tiến độ hoặc đã xong).
#[derive(Clone)]
struct DlCard {
    path: String,
    name: String,
    cur: u64,
    total: u64,
    active: bool,
    shown_until: u64,
    // true: thẻ do UI tự tạo (ảnh lưu bằng fetch/IOUtils), không do Gecko
    // Downloads quản lý -> dl_gecko_poll không được ghi đè/xoá thẻ này.
    local: bool,
}

// Cửa sổ overlay chọn văn bản (X11 window index trong native/ffx.c).
const SEL_TOOLBAR_WIN: i32 = 8;
const SEL_START_WIN: i32 = 9;
const SEL_END_WIN: i32 = 10;
const SEL_SCALE: f32 = 2.16; // layout.css.devPixelsPerPx trong profile user.js

#[derive(Clone)]
struct TextSelectionUi {
    active: bool,
    text: String,
    editable: Option<GeckoEditable>,
    rects: Vec<SelRect>,
    anchor_css: SelPoint,
    anchor_screen: SelPoint,
    toolbar_visible: bool,
    toolbar_rect: Option<SelRect>,
    toolbar_items: Vec<ToolbarAction>,
}

impl Default for TextSelectionUi {
    fn default() -> Self {
        TextSelectionUi {
            active: false,
            text: String::new(),
            editable: None,
            rects: Vec::new(),
            anchor_css: SelPoint::ZERO,
            anchor_screen: SelPoint::ZERO,
            toolbar_visible: false,
            toolbar_rect: None,
            toolbar_items: Vec::new(),
        }
    }
}

struct App {
    scr: Screen,
    menu_from: Screen,
    settings_from: Screen,
    tabs: Vec<Tab>,
    sel: usize,
    url: String,
    title: String,
    can_back: bool,
    can_fwd: bool,
    kbd_visible: bool,
    kb_page: i32,
    kb_shift: bool,
    kb_vi: bool,
    kb_clip_open: bool,
    kb_clip_off: i32,
    kbuf: [u8; 512],
    klen: usize,
    ktl: KbTelex,
    kmsg: String,
    kmsg_until: u64,
    edit_mode: bool,
    edit_from: Screen,
    page_input: bool,
    mar: Option<Marionette>,
    last_mar_try: u64,
    last_poll: u64,
    last_status: u64,
    dirty: bool,
    volume_until: u64,
    volume_visible: bool,
    ff_seen: bool,
    log_path: String,
    stopfile: String,
    preview: Vec<u32>,
    preview_w: i32,
    preview_h: i32,
    preview_ok: bool,
    // URL của thẻ đã chụp vào `preview` (để chỉ dùng ảnh chụp cho đúng thẻ đó).
    preview_url: String,
    menu_page: bool,
    pending_until: u64,
    // Điều hướng đang chờ: đích đến, URL cũ (để phát hiện Firefox đã rời trang
    // cũ), URL chưa gửi được lệnh (Marionette chưa nối / lệnh lỗi).
    pending_url: Option<String>,
    pending_from: String,
    nav_pending: Option<String>,
    nav_try: u64,
    dbg_t: u64,
    voice_t: u64,
    dl_seen: Option<HashSet<String>>,
    dl_last: u64,
    list_kind: u8,
    list_title: String,
    list_items: Vec<Tab>,
    list_from: Screen,
    downloads_from: Screen,
    dl_entries: Vec<DlEntry>,
    dl_entries_t: u64,
    dl_offer: Option<DlOffer>,
    dl_offer_ts: u64,
    dl_card: Option<DlCard>,
    dl_card_on: bool,
    dl_js_t: u64,
    dl_link_t: u64,
    dl_gecko_raw: String,
    // Đường đích của tải xuống đã hiện thẻ "đã xong" (để không hiện lại thẻ
    // đó mỗi lần hết hạn — Gecko vẫn trả mục đã hoàn tất trong danh sách).
    dl_done_path: String,
    text_sel: TextSelectionUi,
    sel_scale: f32,
}

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

impl App {
    fn new(stopfile: &str, logfile: &str) -> App {
        let kb_vi = unsafe { nv_read_int(cstr("/opt/state/kb_vi").as_ptr(), 0) } != 0;
        App {
            scr: Screen::Home,
            menu_from: Screen::Home,
            settings_from: Screen::Home,
            tabs: vec![Tab {
                title: "Trang chủ".into(),
                url: "about:blank".into(),
            }],
            sel: 0,
            url: "about:blank".into(),
            title: "Trang chủ".into(),
            can_back: false,
            can_fwd: false,
            kbd_visible: false,
            kb_page: 0,
            kb_shift: false,
            kb_vi,
            kb_clip_open: false,
            kb_clip_off: 0,
            kbuf: [0u8; 512],
            klen: 0,
            ktl: KbTelex::default(),
            kmsg: String::new(),
            kmsg_until: 0,
            edit_mode: false,
            edit_from: Screen::Home,
            page_input: false,
            mar: None,
            last_mar_try: 0,
            last_poll: 0,
            last_status: now_ms(),
            dirty: true,
            volume_until: 0,
            volume_visible: false,
            ff_seen: false,
            log_path: logfile.to_string(),
            stopfile: stopfile.to_string(),
            preview: Vec::new(),
            preview_w: 0,
            preview_h: 0,
            preview_ok: false,
            preview_url: String::new(),
            menu_page: false,
            pending_until: 0,
            pending_url: None,
            pending_from: String::new(),
            nav_pending: None,
            nav_try: 0,
            dbg_t: 0,
            voice_t: 0,
            dl_seen: None,
            dl_last: 0,
            list_kind: 0,
            list_title: String::new(),
            list_items: Vec::new(),
            list_from: Screen::Home,
            downloads_from: Screen::Home,
            dl_entries: Vec::new(),
            dl_entries_t: 0,
            dl_offer: None,
            dl_offer_ts: 0,
            dl_card: None,
            dl_card_on: false,
            dl_js_t: 0,
            dl_link_t: 0,
            dl_gecko_raw: String::new(),
            dl_done_path: String::new(),
            text_sel: TextSelectionUi::default(),
            sel_scale: SEL_SCALE,
        }
    }

    fn log(&self, msg: &str) {
        if self.log_path.is_empty() {
            return;
        }
        if let Ok(mut f) = std::fs::OpenOptions::new()
            .create(true)
            .append(true)
            .open(&self.log_path)
        {
            let _ = writeln!(f, "firefox: {}", msg);
        }
    }

    fn toast(&mut self, msg: &str) {
        self.log(&format!("toast [{}]", msg));
        self.kmsg = msg.to_string();
        self.kmsg_until = now_ms() + 2200;
        self.dirty = true;
    }

    // ---- downloads: toast + shell badge + shared Files folder ----

    fn clear_download_badge(&self) {
        let _ = std::fs::remove_file(format!("{NOTIF_DIR}/{FIREFOX_APP_ID}"));
    }

    fn init_downloads(&mut self, now: u64) {
        let mut seen = HashSet::new();
        let _ = scan_download_dir(std::path::Path::new(DOWNLOADS_DIR), &mut seen);
        self.dl_seen = Some(seen);
        self.dl_last = now;
    }

    fn notify_download(&mut self, fresh: &[String], now: u64) {
        if fresh.is_empty() {
            return;
        }
        self.log(&format!("download [{}]", fresh.join(", ")));
        let msg = if fresh.len() == 1 {
            format!("Đã tải xuống: {}", fresh[0])
        } else {
            format!("Đã tải xuống {} tệp", fresh.len())
        };
        self.kmsg = msg;
        self.kmsg_until = now + 4500;
        self.dirty = true;
        // Unread badge trên icon Firefox ở Home (shell đọc
        // /opt/state/notif/<app-id>), tự xoá khi mở lại Firefox/Tải xuống.
        let _ = std::fs::create_dir_all(NOTIF_DIR);
        let path = format!("{NOTIF_DIR}/{FIREFOX_APP_ID}");
        let n = std::fs::read_to_string(&path)
            .ok()
            .and_then(|s| s.trim().parse::<u32>().ok())
            .unwrap_or(0);
        let _ = std::fs::write(
            &path,
            format!("{}\n", n.saturating_add(fresh.len() as u32)),
        );
    }

    fn download_tick(&mut self, now: u64) {
        if now.wrapping_sub(self.dl_last) < 400 {
            return;
        }
        self.dl_last = now;
        let dir = std::path::Path::new(DOWNLOADS_DIR);
        if self.dl_seen.is_none() {
            let mut seen = HashSet::new();
            let _ = scan_download_dir(dir, &mut seen);
            self.dl_seen = Some(seen);
            return;
        }
        let mut fresh = Vec::new();
        if let Some(seen) = self.dl_seen.as_mut() {
            fresh = scan_download_dir(dir, seen);
        }
        if !fresh.is_empty() {
            self.notify_download(&fresh, now);
        }
    }

    // ---- UI tải xuống: danh sách, sheet xác nhận, thẻ thông báo trong trình duyệt ----

    fn dl_card_visible(&self) -> bool {
        self.scr == Screen::Browser && !self.kbd_visible && self.dl_card.is_some()
    }

    /// Đọc lại /opt/state/Downloads (bỏ tệp đang tải dở), sắp xếp mới nhất trước.
    fn load_dl_entries(&mut self) -> bool {
        let mut v = Vec::new();
        if let Ok(rd) = std::fs::read_dir(DOWNLOADS_DIR) {
            for e in rd.flatten() {
                let p = e.path();
                if !p.is_file() {
                    continue;
                }
                let Some(name) = e.file_name().to_str().map(str::to_string) else {
                    continue;
                };
                if is_partial_download(&name) {
                    continue;
                }
                let md = e.metadata().ok();
                let size = md.as_ref().map(|m| m.len()).unwrap_or(0);
                let mtime = md
                    .as_ref()
                    .and_then(|m| m.modified().ok())
                    .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
                    .map(|d| d.as_secs())
                    .unwrap_or(0);
                v.push(DlEntry { name, size, mtime });
            }
        }
        v.sort_by(|a, b| b.mtime.cmp(&a.mtime).then_with(|| a.name.cmp(&b.name)));
        let changed = v.len() != self.dl_entries.len()
            || v.iter()
                .zip(self.dl_entries.iter())
                .any(|(a, b)| a.name != b.name || a.size != b.size || a.mtime != b.mtime);
        self.dl_entries = v;
        self.dl_entries_t = now_ms();
        changed
    }

    fn open_downloads(&mut self, from: Screen) {
        self.downloads_from = from;
        self.log(&format!("open downloads from={:?}", from));
        self.scr = Screen::Downloads;
        self.edit_mode = false;
        self.page_input = false;
        self.hide_kbd();
        self.clear_download_badge();
        self.load_dl_entries();
        self.sync_windows();
        self.dirty = true;
    }

    fn close_downloads(&mut self) {
        let dest = self.downloads_from;
        self.log(&format!("downloads close -> {:?}", dest));
        self.scr = dest;
        self.sync_windows();
        self.dirty = true;
    }

    fn tap_downloads(&mut self, ax: i32, ay: i32) {
        if ax >= 824 && ax <= 1064 && ay >= 150 && ay <= 285 {
            self.close_downloads();
            return;
        }
        if ay >= DL_ROW_Y0 && ax >= 51 && ax <= 1027 {
            let idx = ((ay - DL_ROW_Y0) / DL_ROW_H) as usize;
            if idx < self.dl_entries.len() && idx < DL_MAX_CARDS {
                let name = trunc(&self.dl_entries[idx].name, 1, 60);
                let size = fmt_size_vn(self.dl_entries[idx].size);
                self.toast(&format!("{} ({})", name, size));
            }
        }
    }

    /// Mở thẻ xác nhận "Lưu ảnh" cho một <img> được giữ chạm.
    fn open_image_sheet(&mut self, src: &str) {
        let name = image_file_name(src);
        let domain = domain_of(src);
        self.open_dl_sheet(DlOffer {
            url: src.to_string(),
            name,
            domain,
            size: -1,
            is_image: true,
        });
    }

    fn open_dl_sheet(&mut self, o: DlOffer) {
        self.menu_page = false;
        if self.scr == Screen::Browser && !self.kbd_visible {
            let (pw, ph) = (540, 906);
            let mut buf = vec![0u32; (pw * ph) as usize];
            if unsafe { ffx_capture(buf.as_mut_ptr(), pw, ph) } != 0 {
                self.preview = buf;
                self.preview_w = pw;
                self.preview_h = ph;
                self.preview_ok = true;
                self.preview_url = self.url.clone();
                self.menu_page = true;
            }
        }
        self.log(&format!(
            "dl sheet offer img={} name=[{}] size={} domain=[{}] url=[{}] page={}",
            o.is_image,
            o.name,
            o.size,
            o.domain,
            trunc(&o.url, 1, 160),
            self.menu_page
        ));
        self.dl_offer = Some(o);
        self.scr = Screen::DlSheet;
        self.edit_mode = false;
        self.page_input = false;
        self.hide_kbd();
        self.sync_windows();
        self.dirty = true;
    }

    fn close_dl_sheet(&mut self) {
        self.log("dl sheet close -> Browser");
        self.dl_offer = None;
        self.scr = Screen::Browser;
        self.sync_windows();
        self.dirty = true;
    }

    fn dl_sheet_cancel(&mut self) {
        let r = if let Some(ref mut m) = self.mar {
            m.eval_content("window.__ffxDl=null; return 'x';")
        } else {
            None
        };
        self.log(&format!("dl sheet cancel js=[{}]", r.unwrap_or_default()));
        self.close_dl_sheet();
    }

    fn dl_sheet_confirm(&mut self) {
        if self.dl_offer.as_ref().map(|o| o.is_image).unwrap_or(false) {
            self.save_image_confirm();
            return;
        }
        let r = if let Some(ref mut m) = self.mar {
            m.eval_content(
                "if(window.__ffxDlGo){window.__ffxDlGo(); window.__ffxDl=null; return 'go';} window.__ffxDl=null; return 'no';",
            )
        } else {
            None
        };
        self.log(&format!("dl sheet confirm js=[{}]", r.unwrap_or_default()));
        self.dl_js_t = 0;
        self.close_dl_sheet();
    }

    /// Xác nhận "Lưu ảnh": tải ảnh trong tiến trình chrome (system principal,
    /// không bị CORS, kèm cookie) rồi ghi thẳng vào /opt/state/Downloads bằng
    /// IOUtils; giống probe đã chạy được trên máy.
    fn save_image_confirm(&mut self) {
        let Some(o) = self.dl_offer.clone() else {
            return;
        };
        self.log(&format!(
            "img save start name=[{}] url=[{}]",
            o.name,
            trunc(&o.url, 1, 160)
        ));
        self.close_dl_sheet();
        if self.mar.is_none() {
            self.ensure_mar();
        }
        let script = build_save_image_script(&o.url, &o.name);
        let (val, raw) = match self.mar {
            Some(ref mut m) => m.eval_async_t(&script, 12000),
            None => (None, "no_marionette".into()),
        };
        let s = val.clone().unwrap_or_default();
        if let Some(rest) = s.strip_prefix("ok:") {
            let mut it = rest.splitn(3, ':');
            let path = it.next().unwrap_or("").to_string();
            let bytes: u64 = it.next().and_then(|v| v.parse().ok()).unwrap_or(0);
            let name = path
                .rsplit('/')
                .next()
                .filter(|v| !v.is_empty())
                .unwrap_or(&o.name)
                .to_string();
            self.log(&format!("img saved path=[{}] bytes={}", path, bytes));
            let now = now_ms();
            self.dl_card = Some(DlCard {
                path,
                name: name.clone(),
                cur: bytes,
                total: bytes,
                active: false,
                shown_until: now + 5000,
                local: true,
            });
            self.dl_link_t = now;
            self.load_dl_entries();
            self.toast(&format!("Đã lưu ảnh: {}", trunc(&name, 1, 40)));
            self.sync_windows();
            self.dirty = true;
        } else {
            self.log(&format!(
                "img save fail val=[{}] raw=[{}]",
                trunc(&s, 1, 160),
                trunc(&raw.replace('\n', " "), 1, 200)
            ));
            self.toast("Không thể lưu ảnh");
        }
    }

    fn tap_dl_sheet(&mut self, _ax: i32, ay: i32) {
        if ay >= 2085 {
            self.dl_sheet_cancel();
        } else if ay >= 1965 {
            self.dl_sheet_confirm();
        } else if ay < 1641 {
            self.dl_sheet_cancel();
        }
    }

    /// Cài móc bắt liên kết tải xuống trong trang rồi đọc lời mời mới (nếu có).
    fn dl_link_poll(&mut self) {
        // WebDriver:ExecuteScript chạy mã như THÂN hàm → phải có `return` thì
        // giá trị của IIFE (JS_DL_HOOK) mới được trả về (trước đây thiếu nên
        // bấm liên kết tải xuống không mở được sheet xác nhận).
        let res = if let Some(ref mut m) = self.mar {
            m.eval_content(&format!("return {}", JS_DL_HOOK))
        } else {
            None
        };
        let Some(s) = res else {
            return;
        };
        let json = if let Some(r) = s.strip_prefix("inst:") {
            r
        } else if let Some(r) = s.strip_prefix("has:") {
            r
        } else {
            if !s.is_empty() {
                self.log(&format!("dl hook odd=[{}]", trunc(&s, 1, 120)));
            }
            return;
        };
        if json.is_empty() {
            return;
        }
        let url = json_field_str(json, "url").unwrap_or_default();
        let name = json_field_str(json, "name").unwrap_or_else(|| "download".into());
        let size = json_field_num(json, "size").unwrap_or(-1);
        let ts = json_field_num(json, "ts").unwrap_or(0).max(0) as u64;
        if url.is_empty() || ts == 0 || ts == self.dl_offer_ts {
            return;
        }
        self.dl_offer_ts = ts;
        let mut size = size;
        // Trang không đọc được Content-Length (CORS) → hỏi HEAD từ tiến trình
        // chrome (system principal, không bị CORS); chờ tối đa 0,9 s để sheet
        // vẫn mở nhanh khi mạng chậm.
        if size < 0 && (url.starts_with("http://") || url.starts_with("https://")) {
            let script = format!(
                "var cb=arguments[arguments.length-1];try{{fetch({},{{method:\"HEAD\"}}).then(function(r){{cb(String(r.headers.get(\"content-length\")||\"\"));}}).catch(function(e){{cb(\"\");}});}}catch(e){{cb(\"\");}}",
                json_str(&url)
            );
            if let Some(ref mut m) = self.mar {
                let (v, _) = m.eval_async_t(&script, 900);
                if let Some(t) = v {
                    let n: i64 = t.trim().parse().unwrap_or(-1);
                    if n > 0 {
                        size = n;
                    }
                }
            }
        }
        let domain = domain_of(&url);
        self.open_dl_sheet(DlOffer {
            url,
            name,
            domain,
            size,
            is_image: false,
        });
    }

    /// Hỏi Gecko danh sách tải xuống (Downloads.PUBLIC) -> cập nhật thẻ thông báo.
    fn dl_gecko_poll(&mut self, now: u64) {
        let res = match self.mar {
            Some(ref mut m) => m.eval_async(JS_DL_LIST),
            None => return,
        };
        let (val, raw) = res;
        let Some(s) = val else {
            if !raw.contains("read_err") && !raw.contains("write_err") {
                self.log(&format!(
                    "dl list no-val [{}]",
                    trunc(&raw.replace('\n', " "), 1, 160)
                ));
            }
            return;
        };
        if s.starts_with("ERR:") || s.starts_with("EXC:") {
            if self.dl_gecko_raw != s {
                self.dl_gecko_raw = s.clone();
                self.log(&format!("dl list error [{}]", trunc(&s, 1, 200)));
            }
            return;
        }
        // Dòng cuối cùng có đường đích = tải xuống mới nhất.
        let mut last: Option<(String, String, u64, u64, bool, bool)> = None;
        for row in s.split('\u{1d}') {
            if row.is_empty() {
                continue;
            }
            let c: Vec<&str> = row.split('\u{1c}').collect();
            if c.len() < 9 || c[0].is_empty() {
                continue;
            }
            let path = c[0].to_string();
            let name = if c[1].is_empty() {
                path.rsplit('/').next().unwrap_or("download").to_string()
            } else {
                c[1].to_string()
            };
            let cur: u64 = c[4].trim().parse().unwrap_or(0);
            let tot: u64 = c[5].trim().parse().unwrap_or(0);
            let ok = c[6].trim() == "1";
            let can = c[8].trim() == "1";
            let failed = !ok && (!c[7].is_empty() || can);
            last = Some((path, name, cur, tot, ok, failed));
        }
        // Thẻ "đã lưu ảnh" do UI tự tạo không đến từ Gecko Downloads: giữ
        // nguyên cho tới khi hết hạn (dl_tick).
        if self.dl_card.as_ref().map(|c| c.local).unwrap_or(false) {
            return;
        }
        match last {
            None => {
                if self.dl_card.is_some() {
                    self.log("dl card clear (list empty)");
                    self.dl_card = None;
                    self.dirty = true;
                }
            }
            Some((path, name, cur, tot, ok, failed)) => {
                if failed {
                    if self.dl_card.as_ref().map(|c| c.path == path).unwrap_or(false) {
                        self.log(&format!("dl card clear failed name=[{}]", name));
                        self.dl_card = None;
                        self.dirty = true;
                    }
                } else if !ok {
                    let changed = match self.dl_card {
                        Some(ref c) => {
                            c.path != path
                                || !c.active
                                || c.cur != cur
                                || c.total != tot
                                || c.name != name
                        }
                        None => true,
                    };
                    if changed {
                        self.log(&format!(
                            "dl card progress name=[{}] cur={} total={}",
                            name, cur, tot
                        ));
                        // Tải lại cùng đường đích (người dùng tải lại tệp): cho
                        // phép hiện thẻ "đã xong" một lần nữa khi hoàn tất.
                        if self.dl_done_path == path {
                            self.dl_done_path.clear();
                        }
                        self.dl_card = Some(DlCard {
                            path,
                            name,
                            cur,
                            total: tot,
                            active: true,
                            shown_until: 0,
                            local: false,
                        });
                        self.dirty = true;
                    }
                } else {
                    let is_new = match self.dl_card {
                        Some(ref c) => c.path != path || c.active,
                        None => self.dl_done_path != path,
                    };
                    if is_new {
                        self.log(&format!("dl card done name=[{}] size={}", name, cur));
                        self.dl_done_path = path.clone();
                        self.dl_card = Some(DlCard {
                            path,
                            name,
                            cur,
                            total: tot,
                            active: false,
                            shown_until: now + 12000,
                            local: false,
                        });
                        self.dirty = true;
                    }
                }
            }
        }
    }

    fn tap_dl_card(&mut self, ax: i32, ay: i32) {
        let Some(c) = self.dl_card.clone() else {
            return;
        };
        if ay < DL_CARD_Y
            || ay >= DL_CARD_Y + DL_CARD_H
            || ax < DL_CARD_X
            || ax >= DL_CARD_X + DL_CARD_W
        {
            return;
        }
        if c.active && ax >= 900 {
            self.log(&format!("dl card cancel name=[{}]", c.name));
            let script = JS_DL_CANCEL.replace("__PATH__", &json_str(&c.path));
            let (r, _) = match self.mar {
                Some(ref mut m) => m.eval_async(&script),
                None => (None, String::new()),
            };
            self.log(&format!("dl cancel js=[{}]", r.unwrap_or_default()));
            self.dl_card = None;
            self.dl_js_t = 0;
            self.sync_windows();
            self.dirty = true;
        } else {
            self.log(&format!("dl card open downloads name=[{}]", c.name));
            self.dl_card = None;
            self.dl_link_t = 0;
            self.open_downloads(Screen::Browser);
        }
    }

    /// Gọi mỗi vòng lặp chính: hết hạn thẻ, làm mới danh sách, hỏi Gecko.
    fn dl_tick(&mut self, now: u64) {
        if let Some(ref c) = self.dl_card {
            if !c.active && now >= c.shown_until {
                self.log("dl card expire");
                self.dl_card = None;
                self.dirty = true;
            }
        }
        if self.scr == Screen::Downloads && now.wrapping_sub(self.dl_entries_t) >= 700 {
            if self.load_dl_entries() {
                self.dirty = true;
            }
        }
        if self.scr == Screen::Browser && self.mar.is_some() && !self.kbd_visible {
            if now.wrapping_sub(self.dl_js_t) >= 550 {
                self.dl_js_t = now;
                self.dl_gecko_poll(now);
            }
            if now.wrapping_sub(self.dl_link_t) >= 450 {
                self.dl_link_t = now;
                self.dl_link_poll();
            }
        }
        let v = self.dl_card_visible();
        if v != self.dl_card_on {
            self.sync_windows();
            self.dirty = true;
        }
    }

    // ---- text buffer ----

    fn buf_str(&self) -> String {
        String::from_utf8_lossy(&self.kbuf[..self.klen.min(511)]).into_owned()
    }
    fn set_buf(&mut self, s: &str) {
        let b = s.as_bytes();
        let n = b.len().min(511);
        self.kbuf[..n].copy_from_slice(&b[..n]);
        self.klen = n;
        self.kbuf[n] = 0;
    }
    fn buf_push_byte(&mut self, c: u8) {
        if self.klen < 511 {
            self.kbuf[self.klen] = c;
            self.klen += 1;
            self.kbuf[self.klen] = 0;
        }
    }
    fn buf_push_str(&mut self, s: &str) {
        for b in s.bytes() {
            if b == b'\n' || b == b'\r' || b == b'\t' {
                self.buf_push_byte(b' ');
            } else if b >= 32 {
                self.buf_push_byte(b);
            }
        }
    }
    fn buf_pop_char(&mut self) {
        if self.klen == 0 {
            return;
        }
        let mut n = self.klen - 1;
        while n > 0 && (self.kbuf[n] & 0xc0) == 0x80 {
            n -= 1;
        }
        self.klen = n;
        self.kbuf[n] = 0;
    }

    // ---- XTest text injection (page inputs) ----

    fn is_upper_cp(cp: u32) -> bool {
        if cp >= 'A' as u32 && cp <= 'Z' as u32 {
            return true;
        }
        if cp >= 0xC0 && cp <= 0xDE && cp != 0xD7 {
            return true;
        }
        if cp >= 0x100 && cp <= 0x17F {
            return (cp & 1) == 0;
        }
        if cp >= 0x1E00 && cp <= 0x1EFF {
            return (cp & 1) == 0;
        }
        false
    }

    fn send_ksym(&self, ks: u64) {
        let kc = unsafe { ffx_kc_for_keysym(ks) };
        if kc != 0 {
            unsafe { ffx_key_tap(kc, 0) };
        }
    }

    fn send_cp(&self, cp: u32) {
        if cp == 10 || cp == 13 {
            self.send_ksym(0xff0d);
            return;
        }
        if cp == 9 {
            self.send_ksym(0xff09);
            return;
        }
        if cp < 0x20 {
            return;
        }
        let ks = if cp < 0x100 {
            cp as u64
        } else {
            0x01000000u64 | cp as u64
        };
        let kc = unsafe { ffx_kc_for_keysym(ks) };
        if kc == 0 {
            return;
        }
        unsafe { ffx_key_tap(kc, if Self::is_upper_cp(cp) { 1 } else { 0 }) };
    }

    fn inject_diff(&self, old: &[u8]) {
        unsafe { ffx_focus_firefox() };
        let new = &self.kbuf[..self.klen];
        let mut p = 0;
        while p < old.len() && p < new.len() && old[p] == new[p] {
            p += 1;
        }
        let mut del = 0;
        for &b in &old[p..] {
            if (b & 0xc0) != 0x80 {
                del += 1;
            }
        }
        for _ in 0..del {
            self.send_ksym(0xff08);
        }
        let mut q = p;
        while q < new.len() {
            let (cp, adv) = utf8_next(&new[q..]);
            q += adv;
            self.send_cp(cp);
        }
    }

    // ---- windows & keyboard ----

    fn sync_windows(&mut self) {
        let browser = self.scr == Screen::Browser;
        let show_card = self.dl_card_visible();
        self.dl_card_on = show_card;
        if browser {
            unsafe {
                ffx_unmap(2);
                ffx_map(3);
                if self.kbd_visible {
                    ffx_unmap(4);
                } else {
                    ffx_map(4);
                }
            }
            let bottom = if self.kbd_visible { KB_Y } else { BROWSER_BOT_Y };
            let h = (bottom - (TOP_Y + TOP_H)).max(200);
            let r = unsafe { ffx_firefox_fit(0, TOP_Y + TOP_H, SW, h) };
            if r == 2 && !self.ff_seen {
                self.ff_seen = true;
                self.log(&format!("firefox window -> 0,{} {}x{}", TOP_Y + TOP_H, SW, h));
            }
            unsafe {
                if self.kbd_visible {
                    ffx_raise(5);
                } else {
                    ffx_raise(3);
                    ffx_raise(4);
                }
                if show_card {
                    ffx_map(7);
                    ffx_raise(7);
                } else {
                    ffx_unmap(7);
                }
            }
        } else {
            unsafe {
                ffx_unmap(3);
                ffx_unmap(4);
                ffx_unmap(7);
                ffx_map(2);
                ffx_raise(2);
                ffx_firefox_fit(0, TOP_Y + TOP_H, SW, BROWSER_BOT_Y - (TOP_Y + TOP_H));
            }
        }
        if !browser {
            self.text_sel = TextSelectionUi::default();
            self.selection_unmap_windows();
        }
        if self.kbd_visible {
            unsafe {
                ffx_map(5);
                ffx_raise(5);
            }
        } else {
            unsafe { ffx_unmap(5) };
        }
        if self.volume_visible {
            unsafe {
                ffx_map(6);
                ffx_raise(6);
            }
        }
    }

    /// Đưa cửa sổ trình duyệt (thanh trên/dưới, bàn phím, thẻ thông báo tải
    /// xuống) lên trên cửa sổ Firefox sau khi cửa sổ Firefox được map lại.
    fn raise_browser_windows(&self) {
        unsafe {
            if self.kbd_visible {
                ffx_raise(5);
            } else {
                ffx_raise(3);
                ffx_raise(4);
                if self.dl_card_visible() {
                    ffx_map(7);
                    ffx_raise(7);
                }
            }
            if self.volume_visible {
                ffx_raise(6);
            }
        }
    }

    fn show_kbd(&mut self) {
        if self.kbd_visible {
            return;
        }
        self.kbd_visible = true;
        self.sync_windows();
        self.log("kbd show");
        self.dirty = true;
    }

    fn hide_kbd(&mut self) {
        if !self.kbd_visible {
            return;
        }
        self.kbd_visible = false;
        self.kb_clip_open = false;
        self.sync_windows();
        self.log("kbd hide");
        self.dirty = true;
    }

    fn kb_reset_state(&mut self) {
        self.kb_page = 0;
        self.kb_shift = false;
        self.kb_clip_open = false;
        self.kb_clip_off = 0;
        self.klen = 0;
        self.kbuf[0] = 0;
        self.ktl = KbTelex::default();
    }

    fn kb_save_vi(&self) {
        let _ = std::fs::write(
            "/opt/state/kb_vi",
            format!("{}\n", if self.kb_vi { 1 } else { 0 }),
        );
    }

    fn kb_geo(&self) -> KbGeo {
        let mut g = KbGeo::default();
        unsafe { kb_layout(self.kb_page, SAFE_BOTTOM, 1, &mut g) };
        g
    }

    fn draw_kbd(&mut self) {
        let g = self.kb_geo();
        if self.kb_clip_open {
            unsafe { kb_clip_draw(&g, self.kb_clip_off) };
        } else {
            fill(0, g.y, SW, g.h, BG);
            unsafe {
                kb_draw_toolbar(&g, std::ptr::null());
                kb_draw(
                    &g,
                    self.kb_page,
                    if self.kb_shift { 1 } else { 0 },
                    if self.kb_vi { 1 } else { 0 },
                    std::ptr::null(),
                );
            }
        }
        fill(0, g.y, SW, 2, CARD2);
        unsafe { ffx_put(5) };
    }

    fn kbd_tap(&mut self, ax: i32, ay: i32) {
        let g = self.kb_geo();
        if ay < g.y || ay >= g.y + g.h {
            return;
        }
        if self.kb_clip_open {
            let rows = unsafe { kb_clip_rows(&g) };
            let r = unsafe { kb_clip_tap(&g, self.kb_clip_off, ax, ay) };
            if r >= 0 {
                let mut payload = [0 as c_char; 4096];
                if unsafe { kb_clip_payload(r, payload.as_mut_ptr(), 4096) } == 0 {
                    let s = unsafe { CStr::from_ptr(payload.as_ptr()) }
                        .to_string_lossy()
                        .into_owned();
                    let old = self.kbuf[..self.klen].to_vec();
                    let ktl_ptr = &mut self.ktl as *mut KbTelex;
                    unsafe { kb_telex_end(ktl_ptr) };
                    self.buf_push_str(&s);
                    if self.page_input {
                        self.inject_diff(&old);
                    }
                    self.log(&format!("clip paste idx={} buf=[{}]", r, self.buf_str()));
                }
                self.kb_clip_open = false;
            } else if r == -2 {
                self.kb_clip_off = if self.kb_clip_off > rows {
                    self.kb_clip_off - rows
                } else {
                    0
                };
            } else if r == -3 {
                let total = unsafe { kb_clip_total() };
                if self.kb_clip_off + rows < total {
                    self.kb_clip_off += rows;
                }
            } else if r == -1 {
                self.kb_clip_open = false;
            }
            self.dirty = true;
            return;
        }
        let tool = unsafe { kb_tool_hit(&g, ax, ay) };
        if tool >= 0 {
            if tool == 5 {
                self.kb_clip_open = true;
                self.kb_clip_off = 0;
                self.log(&format!("tool clipboard total={}", unsafe { kb_clip_total() }));
            } else if tool == 6 {
                let vr = unsafe { ffx_voice_toggle() };
                if vr < 0 {
                    self.toast("Thiếu nova-kb-voice hoặc không mở được mic");
                } else if vr == 1 {
                    self.toast("Đang nghe… chạm mic để dừng");
                }
                self.log(&format!("tool mic vr={}", vr));
            }
            self.dirty = true;
            return;
        }
        let kptr = unsafe { kb_hit(&g, self.kb_page, ax, ay) };
        if kptr.is_null() {
            return;
        }
        let code = unsafe { (*kptr).code };
        let label = {
            let lp = unsafe { (*kptr).label };
            if lp.is_null() {
                String::new()
            } else {
                unsafe { CStr::from_ptr(lp) }.to_string_lossy().into_owned()
            }
        };
        let old = self.kbuf[..self.klen].to_vec();
        let mut inject = true;
        match code {
            0 => {
                let mut ch = label.chars().next().unwrap_or(' ');
                if ch.is_ascii_lowercase() && self.kb_shift {
                    ch = ch.to_ascii_uppercase();
                    self.kb_shift = false;
                }
                let alpha = ch.is_ascii_alphabetic();
                if self.kb_vi && alpha {
                    let mut len = self.klen as c_int;
                    let kbuf_ptr = self.kbuf.as_mut_ptr() as *mut c_char;
                    let ktl_ptr = &mut self.ktl as *mut KbTelex;
                    unsafe { kb_telex_key(ktl_ptr, kbuf_ptr, &mut len, 512, ch as c_char) };
                    self.klen = (len.max(0) as usize).min(511);
                    self.kbuf[self.klen] = 0;
                } else {
                    let ktl_ptr = &mut self.ktl as *mut KbTelex;
                    unsafe { kb_telex_end(ktl_ptr) };
                    let mut tmp = [0u8; 4];
                    let s = ch.encode_utf8(&mut tmp).to_string();
                    self.buf_push_str(&s);
                }
            }
            1 => {
                self.kb_shift = !self.kb_shift;
                inject = false;
            }
            2 => {
                if self.kb_vi && self.ktl.active != 0 {
                    let mut len = self.klen as c_int;
                    let kbuf_ptr = self.kbuf.as_mut_ptr() as *mut c_char;
                    let ktl_ptr = &mut self.ktl as *mut KbTelex;
                    unsafe { kb_telex_backspace(ktl_ptr, kbuf_ptr, &mut len, 512) };
                    self.klen = (len.max(0) as usize).min(511);
                    self.kbuf[self.klen] = 0;
                } else {
                    let ktl_ptr = &mut self.ktl as *mut KbTelex;
                    unsafe { kb_telex_end(ktl_ptr) };
                    if self.klen > 0 {
                        self.buf_pop_char();
                    } else if self.page_input {
                        self.send_ksym(0xff08);
                        inject = false;
                    }
                }
            }
            3 => {
                let ktl_ptr = &mut self.ktl as *mut KbTelex;
                unsafe { kb_telex_end(ktl_ptr) };
                self.kb_page = if self.kb_page == 0 { 1 } else { 0 };
                inject = false;
            }
            8 => {
                let ktl_ptr = &mut self.ktl as *mut KbTelex;
                unsafe { kb_telex_end(ktl_ptr) };
                self.kb_vi = !self.kb_vi;
                self.kb_save_vi();
                let msg = if self.kb_vi {
                    "Telex: tiếng Việt bật"
                } else {
                    "Telex: tiếng Việt tắt"
                };
                self.toast(msg);
                inject = false;
            }
            5 => {
                let ktl_ptr = &mut self.ktl as *mut KbTelex;
                unsafe { kb_telex_end(ktl_ptr) };
                self.buf_push_byte(b' ');
            }
            6 => {
                let ktl_ptr = &mut self.ktl as *mut KbTelex;
                unsafe { kb_telex_end(ktl_ptr) };
                if self.edit_mode {
                    self.commit_address();
                } else if self.page_input {
                    self.send_ksym(0xff0d);
                    self.klen = 0;
                    self.kbuf[0] = 0;
                }
                inject = false;
            }
            7 => {
                self.toast("Bàn phím OS không có emoji");
                inject = false;
            }
            4 => {
                self.toast("Chỉ có tiếng Anh và tiếng Việt (Telex)");
                inject = false;
            }
            _ => {
                inject = false;
            }
        }
        if inject && self.page_input {
            self.inject_diff(&old);
        }
        self.log(&format!(
            "key label={} code={} page={} shift={} vi={} buf=[{}]",
            label,
            code,
            self.kb_page,
            if self.kb_shift { 1 } else { 0 },
            if self.kb_vi { 1 } else { 0 },
            self.buf_str()
        ));
        self.dirty = true;
    }

    // ---- navigation ----

    fn ensure_mar(&mut self) {
        if self.mar.is_some() {
            return;
        }
        let t = now_ms();
        if t.wrapping_sub(self.last_mar_try) < 700 {
            return;
        }
        self.last_mar_try = t;
        if let Some(m) = Marionette::connect() {
            self.log("marionette connected");
            self.mar = Some(m);
            self.last_poll = 0;
        }
    }

    fn poll_mar(&mut self) {
        let res = if let Some(ref mut m) = self.mar {
            m.eval(JS_STATE)
        } else {
            None
        };
        match res {
            Some(s) => {
                if let Some(st) = parse_state(&s) {
                    let now = now_ms();
                    if let Some(target) = self.pending_url.clone() {
                        let reached = same_page(&st.url, &target);
                        let moved = st.url != self.pending_from
                            && !st.url.is_empty()
                            && !is_home_url(&st.url);
                        if reached || moved || now > self.pending_until {
                            self.log(&format!(
                                "nav settled target=[{}] url=[{}] reached={} moved={}",
                                target, st.url, reached, moved
                            ));
                            self.pending_url = None;
                        }
                    }
                    if self.pending_url.is_some() {
                        // Firefox còn đang hiển thị trang cũ (vd. tab khởi động):
                        // giữ đích đến trên thanh địa chỉ + khay Thẻ, không để
                        // URL/tiêu đề cũ (Wikipedia) nhảy ngược lên UI.
                        if st.tabs.len() != self.tabs.len() || st.sel != self.sel {
                            self.tabs = st.tabs;
                            self.sel = st.sel;
                            if self.tabs.is_empty() {
                                self.tabs.push(Tab {
                                    title: "Trang chủ".into(),
                                    url: "about:blank".into(),
                                });
                            }
                            if self.sel >= self.tabs.len() {
                                self.sel = 0;
                            }
                            self.dirty = true;
                        }
                        let tgt = self.pending_url.clone().unwrap_or_default();
                        let lbl = self.title.clone();
                        if self.sel < self.tabs.len() {
                            self.tabs[self.sel].url = tgt;
                            self.tabs[self.sel].title = lbl;
                        }
                        return;
                    }
                    let changed = st.url != self.url
                        || st.title != self.title
                        || st.sel != self.sel
                        || st.back != self.can_back
                        || st.fwd != self.can_fwd
                        || st.tabs.len() != self.tabs.len();
                    self.tabs = st.tabs;
                    self.sel = st.sel;
                    self.url = st.url;
                    self.title = st.title;
                    self.can_back = st.back;
                    self.can_fwd = st.fwd;
                    if self.tabs.is_empty() {
                        self.tabs.push(Tab {
                            title: "Trang chủ".into(),
                            url: "about:blank".into(),
                        });
                    }
                    if self.sel >= self.tabs.len() {
                        self.sel = 0;
                    }
                    if self.scr == Screen::Browser
                        && is_home_url(&self.url)
                        && !self.can_back
                        && now > self.pending_until
                    {
                        // Quay lại tab trống (vd. Back từ trang đầu tiên) -> Trang chủ.
                        self.log(&format!(
                            "auto-home url=[{}] title=[{}] raw=[{}]",
                            self.url, self.title, s
                        ));
                        self.scr = Screen::Home;
                        self.edit_mode = false;
                        self.page_input = false;
                        self.kbd_visible = false;
                        self.sync_windows();
                        self.dirty = true;
                    } else if changed {
                        self.dirty = true;
                    }
                }
            }
            None => {
                self.mar = None;
                self.last_mar_try = 0;
            }
        }
    }

    // Gửi lệnh điều hướng đang chờ khi Marionette đã sẵn sàng.
    fn flush_nav(&mut self) {
        let url = match self.nav_pending.clone() {
            Some(u) => u,
            None => return,
        };
        let now = now_ms();
        if now.wrapping_sub(self.nav_try) < 800 {
            return;
        }
        self.nav_try = now;
        let ok = match self.mar {
            Some(ref mut m) => m.navigate(&url),
            None => return,
        };
        self.log(&format!("navigate [{}] ok={}", url, ok));
        if ok {
            self.nav_pending = None;
            self.pending_until = now + NAV_PENDING_MS;
            self.last_poll = 0;
        }
    }

    fn open_url(&mut self, url: &str) {
        self.selection_reset_ui();
        let u = url.to_string();
        if u == "about:downloads" {
            self.clear_download_badge();
        }
        self.edit_mode = false;
        self.page_input = false;
        self.hide_kbd();
        self.scr = Screen::Browser;
        self.pending_until = now_ms() + NAV_PENDING_MS;
        self.pending_from = std::mem::replace(&mut self.url, u.clone());
        self.pending_url = Some(u.clone());
        self.nav_pending = Some(u.clone());
        self.title = "Đang tải…".into();
        self.can_back = false;
        self.can_fwd = false;
        if self.sel < self.tabs.len() {
            self.tabs[self.sel].url = u.clone();
            self.tabs[self.sel].title = self.title.clone();
        }
        self.ensure_mar();
        self.nav_try = 0;
        self.flush_nav();
        self.sync_windows();
        self.last_poll = 0;
        self.dirty = true;
    }


/// Self-test of the `nova-selection` crate linked into the browser binary.
/// Exercised by the debug channel (`selftest`) so the standalone selection
/// pipeline (long press -> word selection -> overlay -> Copy/Cut/Paste with a
/// Vietnamese clipboard) can be verified on the device without a page.
fn selection_selftest() -> String {
    use nova_selection::*;

    // 1. Long press inside "chào" on a simple page: word selection + toolbar.
    let mut doc = Document::new();
    let body = doc.add_element(None, 0, ElementData::new("body"));
    doc.add_text(
        Some(body),
        0,
        TextData::wrapped("Xin chào thế giới Việt Nam", Point::new(40.0, 300.0), 900.0, 60.0, 30.0),
    );
    let mut vp = Viewport::new(Rect::new(0.0, 228.0, 1080.0, 1812.0));
    let mut ctl = SelectionController::new();
    let p = Point::new(200.0, 330.0 + 228.0);
    let mut haptic = false;
    for o in ctl.on_touch(&doc, &mut vp, TouchInput::down(p, 1000)) {
        if matches!(o, GestureOutput::Haptic { kind: HapticKind::Light }) {
            haptic = true;
        }
    }
    for o in ctl.on_tick(&doc, &mut vp, 1420) {
        if matches!(o, GestureOutput::Haptic { kind: HapticKind::Light }) {
            haptic = true;
        }
    }
    ctl.on_touch(&doc, &mut vp, TouchInput::up(p, 1450));
    let selected = ctl.sel.selected_text(&doc);
    let mut clip = ClipboardService::new(MemoryClipboard::new());
    let copied = matches!(
        ctl.run_action(ToolbarAction::Copy, &mut doc, &mut clip, 1500),
        Ok(ToolbarOutcome::Copied(Some(_)))
    );
    let ov = ctl.overlay(&doc, &vp, false, 1500);
    let tb = match ov.toolbar {
        Some(ref t) => format!("{:.0},{:.0},{:.0}x{:.0}", t.rect.x, t.rect.y, t.rect.w, t.rect.h),
        None => "none".into(),
    };
    let pass_text = selected == "chào" && haptic && copied && !ov.highlights.is_empty() && ov.toolbar.is_some();

    // 2. Editable textarea: Cut then Paste Vietnamese multi-line restores text.
    let mut doc2 = Document::new();
    let host = doc2.add_element(None, 0, ElementData::textarea(Rect::new(40.0, 400.0, 900.0, 400.0)));
    let child = doc2.add_text(
        Some(host),
        0,
        TextData::single_line("Xin chào thế giới", Rect::new(60.0, 420.0, 510.0, 60.0), 30.0),
    );
    let mut ctl2 = SelectionController::new();
    let p2 = Point::new(220.0, 450.0 + 228.0);
    ctl2.on_touch(&doc2, &mut vp, TouchInput::down(p2, 0));
    ctl2.on_tick(&doc2, &mut vp, 420);
    ctl2.on_touch(&doc2, &mut vp, TouchInput::up(p2, 450));
    let mut clip2 = ClipboardService::new(MemoryClipboard::new());
    let cut_ok = matches!(
        ctl2.run_action(ToolbarAction::Cut, &mut doc2, &mut clip2, 500),
        Ok(ToolbarOutcome::Cut(Some(ref t))) if t == "chào"
    );
    let after_cut = doc2.text(child).map(|t| t.text.clone()).unwrap_or_default();
    let paste_ok = matches!(
        ctl2.run_action(ToolbarAction::Paste, &mut doc2, &mut clip2, 600),
        Ok(ToolbarOutcome::Pasted(Some(_)))
    );
    let after_paste = doc2.text(child).map(|t| t.text.clone()).unwrap_or_default();
    let pass_edit = cut_ok && paste_ok && after_cut == "Xin  thế giới" && after_paste == "Xin chào thế giới";

    format!(
        "sel={} haptic={} hl={} tb={} copied={} cut={} paste={} cut_text=[{}] pasted=[{}] => {}",
        selected,
        haptic,
        ov.highlights.len(),
        tb,
        copied,
        cut_ok,
        paste_ok,
        after_cut,
        after_paste,
        if pass_text && pass_edit { "PASS" } else { "FAIL" }
    )
}

/// Self-test of the `nova-zoom` crate linked into the browser binary.
/// Exercised by the debug channel (`zoomselftest`): pinch focal anchor +
/// settle re-raster, double-tap 1x->2x->1x, selection highlight at 200 %,
/// rotation at 150 % and the default parameter table.
fn zoom_selftest() -> String {
    use nova_selection::*;
    use nova_zoom::*;

    let content = Rect::new(0.0, 228.0, 1080.0, 1812.0);
    let doc = Document::new();

    // 1. Pinch at the bottom-right corner: focal doc point stays under fingers.
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content, Size::new(4000.0, 8000.0));
    ctl.zoom.scroll = Point::new(1000.0, 3000.0);
    let focal = Point::new(1000.0, 1980.0);
    let before = ctl.zoom.screen_to_doc(focal);
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(950.0, 1980.0), 0));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, Point::new(1050.0, 1980.0), 10));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(900.0, 1980.0), 30));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(1100.0, 1980.0), 40));
    let scale1 = ctl.zoom.visual_scale;
    let after = ctl.zoom.screen_to_doc(focal);
    ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(900.0, 1980.0), 100));
    let done = ctl.on_tick(&mut sel, &doc, 220);
    let reraster = done.iter().filter(|o| matches!(o, ZoomOutput::Reraster(_))).count();
    let after_settle = ctl.zoom.screen_to_doc(focal);
    let anchor_err = (after.x - before.x)
        .abs()
        .max((after.y - before.y).abs())
        .max((after_settle.x - before.x).abs());
    let pinch_ok = (scale1 - 2.0).abs() < 0.01 && anchor_err < 0.01 && reraster == 1;

    // 2. Double-tap 1.0x -> 2.0x, tap again -> 1.0x.
    let mut ctl2 = ZoomController::new(content, Size::new(4000.0, 8000.0));
    let mut sel2 = SelectionController::new();
    let p = Point::new(500.0, 800.0);
    for (t0, t1) in [(1000u64, 1050u64), (1150, 1200)] {
        ctl2.on_touch(&mut sel2, &doc, ZoomTouch::down(3, p, t0));
        ctl2.on_touch(&mut sel2, &doc, ZoomTouch::up(3, p, t1));
    }
    let _ = ctl2.on_tick(&mut sel2, &doc, 1420);
    let zoomed = ctl2.zoom.visual_scale;
    for (t0, t1) in [(2000u64, 2050u64), (2150, 2200)] {
        ctl2.on_touch(&mut sel2, &doc, ZoomTouch::down(3, p, t0));
        ctl2.on_touch(&mut sel2, &doc, ZoomTouch::up(3, p, t1));
    }
    let _ = ctl2.on_tick(&mut sel2, &doc, 2420);
    let back = ctl2.zoom.visual_scale;
    let dt_ok = (zoomed - 2.0).abs() < 0.01 && (back - 1.0).abs() < 0.01;

    // 3. Selection at 200 %: long-press "chào" and drag End handle; highlight
    //    rects stay on the exact screen line.
    let mut tdoc = Document::new();
    let body = tdoc.add_element(None, 0, ElementData::new("body"));
    tdoc.add_text(
        Some(body),
        0,
        TextData::wrapped("Xin chào thế giới", Point::new(60.0, 300.0), 900.0, 60.0, 30.0),
    );
    let mut sel3 = SelectionController::new();
    let mut ctl3 = ZoomController::new(content, Size::new(1600.0, 3000.0));
    ctl3.zoom = ViewportZoom::new(content, Size::new(1600.0, 3000.0))
        .with_visual_scale(2.0)
        .with_scroll(40.0, 200.0);
    let down = ctl3.zoom.doc_to_screen(Point::new(255.0, 330.0));
    ctl3.on_touch(&mut sel3, &tdoc, ZoomTouch::down(0, down, 1000));
    let _ = ctl3.on_tick(&mut sel3, &tdoc, 1420);
    ctl3.on_touch(&mut sel3, &tdoc, ZoomTouch::up(0, down, 1450));
    let word = sel3.sel.selected_text(&tdoc);
    let vp3 = ctl3.effective_viewport();
    let hl = sel3.sel.highlight_rects(&tdoc, &vp3);
    let (hx, hy, hw, hh) = match hl.first() {
        Some(r) => (r.rect.x, r.rect.y, r.rect.w, r.rect.h),
        None => (-1.0, -1.0, 0.0, 0.0),
    };
    let sel_ok = word == "chào"
        && (hx - 280.0).abs() < 0.5
        && (hy - 428.0).abs() < 0.5
        && (hw - 240.0).abs() < 0.5
        && (hh - 120.0).abs() < 0.5;

    // 4. Rotation at 150 %: scroll re-clamped, visible area inside content.
    let mut z4 = ViewportZoom::new(Rect::new(0.0, 0.0, 720.0, 1560.0), Size::new(1600.0, 3000.0))
        .with_page_zoom(1.5)
        .with_scroll(1000.0, 1800.0);
    z4.set_rotation(Rotation::Deg90, &ZoomLimits::default());
    let vis = z4.visible_doc_rect();
    let max4 = z4.max_scroll();
    let rot_ok = vis.x >= -0.01
        && vis.y >= -0.01
        && vis.right() <= 1600.01
        && vis.bottom() <= 3000.01
        && z4.scroll.x >= 0.0
        && z4.scroll.x <= max4.x + 0.01
        && z4.scroll.y >= 0.0
        && z4.scroll.y <= max4.y + 0.01;

    let cfg = ZoomConfig::default();
    let cfg_ok = cfg.min_scale == 0.5
        && cfg.max_scale == 4.0
        && cfg.double_tap_ms == 300
        && cfg.double_tap_slop == 24.0
        && cfg.reraster_delay_ms == 120
        && cfg.rubber_band_factor == 0.35;

    format!(
        "pinch scale={:.2} anchor_err={:.3} reraster={} | dt 2x={:.2} back={:.2} | sel=[{}] hl={:.0},{:.0} {:.0}x{:.0} | rot vis={:.0},{:.0} {:.0}x{:.0} scroll={:.0},{:.0} | cfg={} => {}",
        scale1,
        anchor_err,
        reraster,
        zoomed,
        back,
        word,
        hx,
        hy,
        hw,
        hh,
        vis.x,
        vis.y,
        vis.w,
        vis.h,
        z4.scroll.x,
        z4.scroll.y,
        cfg_ok,
        if pinch_ok && dt_ok && sel_ok && rot_ok && cfg_ok {
            "PASS"
        } else {
            "FAIL"
        }
    )
}

    // Kênh gỡ lỗi đơn giản: ghi một dòng vào $BASE/dbg.cmd rồi đọc kết quả
    // trong gesture.log. Lệnh: text | eval <js trang> | chrome <js chrome> |
    // open <url>.
    fn debug_channel(&mut self) {
        let p = "/opt/state/novabrowser-gecko/dbg.cmd";
        let txt = match std::fs::read_to_string(p) {
            Ok(t) => t,
            Err(_) => return,
        };
        let _ = std::fs::remove_file(p);
        let line = txt.trim().to_string();
        if line.is_empty() {
            return;
        }
        self.log(&format!("dbg cmd=[{}]", line));
        if line == "text" {
            let out = match self.mar {
                Some(ref mut m) => m.eval_content(
                    "return document.body?document.body.innerText.replace(/\\s+/g,' ').slice(0,1200):'';",
                ),
                None => None,
            };
            self.log(&format!("dbg text=[{}]", out.unwrap_or_default()));
        } else if let Some(rest) = line.strip_prefix("eval ") {
            let out = match self.mar {
                Some(ref mut m) => m.eval_content(rest),
                None => None,
            };
            self.log(&format!("dbg eval=[{}]", out.unwrap_or_default()));
        } else if let Some(rest) = line.strip_prefix("chrome ") {
            let out = match self.mar {
                Some(ref mut m) => m.eval(rest),
                None => None,
            };
            self.log(&format!("dbg chrome=[{}]", out.unwrap_or_default()));
        } else if let Some(rest) = line.strip_prefix("chromeasync ") {
            let (out, dbg) = match self.mar {
                Some(ref mut m) => m.eval_async(rest),
                None => (None, String::new()),
            };
            self.log(&format!(
                "dbg chromeasync=[{}] {}",
                out.unwrap_or_default(),
                trunc(&dbg.replace('\n', " "), 1, 160)
            ));
        } else if line == "selftest" {
            let msg = Self::selection_selftest();
            self.log(&format!("dbg selftest=[{}]", msg));
        } else if line == "zoomselftest" {
            let msg = Self::zoom_selftest();
            self.log(&format!("dbg zoomselftest=[{}]", msg));
        } else if let Some(rest) = line.strip_prefix("seldown ") {
            let mut it = rest.split_whitespace();
            if let (Some(x), Some(y)) = (
                it.next().and_then(|v| v.parse::<i32>().ok()),
                it.next().and_then(|v| v.parse::<i32>().ok()),
            ) {
                self.selection_touch(1, x, y);
            }
        } else if let Some(rest) = line.strip_prefix("selmove ") {
            let mut it = rest.split_whitespace();
            if let (Some(x), Some(y)) = (
                it.next().and_then(|v| v.parse::<i32>().ok()),
                it.next().and_then(|v| v.parse::<i32>().ok()),
            ) {
                self.selection_touch(2, x, y);
            }
        } else if line == "selup" {
            self.selection_touch(3, 0, 0);
        } else if let Some(rest) = line.strip_prefix("selword ") {
            let mut it = rest.split_whitespace();
            if let (Some(x), Some(y)) = (
                it.next().and_then(|v| v.parse::<i32>().ok()),
                it.next().and_then(|v| v.parse::<i32>().ok()),
            ) {
                self.selection_touch(1, x, y);
                self.selection_touch(3, x, y);
            }
        } else if let Some(rest) = line.strip_prefix("selaction ") {
            let act = match rest.trim() {
                "copy" => Some(ToolbarAction::Copy),
                "cut" => Some(ToolbarAction::Cut),
                "paste" => Some(ToolbarAction::Paste),
                "all" => Some(ToolbarAction::SelectAll),
                _ => None,
            };
            if let Some(a) = act {
                self.selection_action(a);
            }
        } else if line == "selclear" {
            self.selection_clear_js();
        } else if line == "selinfo" {
            self.log(&format!(
                "dbg selinfo active={} text=[{}] editable={:?} rects={} toolbar={:?} items={:?}",
                self.text_sel.active,
                trunc(&self.text_sel.text.replace('\n', " "), 1, 160),
                self.text_sel.editable,
                self.text_sel.rects.len(),
                self.text_sel.toolbar_rect,
                self.text_sel.toolbar_items
            ));
        } else if line == "dl" {
            let (out, dbg) = match self.mar {
                Some(ref mut m) => m.eval_async(JS_DL_LIST),
                None => (None, String::new()),
            };
            self.log(&format!(
                "dbg dl=[{}] {}",
                out.unwrap_or_default().replace('\u{1c}', "|").replace('\u{1d}', " || "),
                trunc(&dbg.replace('\n', " "), 1, 160)
            ));
        } else if let Some(rest) = line.strip_prefix("offer ") {
            // Thử sheet tải xuống mà không cần mạng: offer <url>
            let u = rest.trim().to_string();
            let name = u
                .rsplit('/')
                .next()
                .unwrap_or("download")
                .split('?')
                .next()
                .unwrap_or("download")
                .to_string();
            let domain = domain_of(&u);
            self.open_dl_sheet(DlOffer {
                url: u,
                name,
                domain,
                size: 7123456,
                is_image: false,
            });
        } else if line == "dlconfirm" {
            if self.scr == Screen::DlSheet {
                self.dl_sheet_confirm();
            }
        } else if line == "dlcancel" {
            if self.scr == Screen::DlSheet {
                self.dl_sheet_cancel();
            }
        } else if let Some(rest) = line.strip_prefix("img ") {
            // Thử thẻ "Lưu ảnh" trực tiếp với một URL ảnh.
            let u = rest.trim().to_string();
            if !u.is_empty() {
                self.open_image_sheet(&u);
            }
        } else if let Some(rest) = line.strip_prefix("open ") {
            let u = normalize_input(rest);
            self.open_url(&u);
        }
    }

    fn start_address_edit(&mut self, from: Screen) {
        self.log(&format!("edit from={:?}", from));
        self.edit_from = from;
        self.edit_mode = true;
        self.page_input = false;
        self.kb_reset_state();
        if from == Screen::Browser && !is_home_url(&self.url) {
            let u = self.url.clone();
            self.set_buf(&u);
        } else {
            self.set_buf("");
        }
        self.show_kbd();
        self.dirty = true;
    }

    fn commit_address(&mut self) {
        let s = self.buf_str().trim().to_string();
        self.edit_mode = false;
        self.hide_kbd();
        if s.is_empty() {
            self.dirty = true;
            return;
        }
        let url = normalize_input(&s);
        self.log(&format!("commit [{}] -> [{}]", s, url));
        self.open_url(&url);
    }

    fn open_menu(&mut self) {
        self.menu_from = self.scr;
        // Chụp trang đang hiển thị TRƯỚC khi cửa sổ UI che lên Firefox
        // (XGetImage trên cửa sổ bị che trả nền đen nếu X không có backing store).
        self.menu_page = false;
        if self.menu_from == Screen::Browser && !self.kbd_visible {
            let (pw, ph) = (540, 906);
            let mut buf = vec![0u32; (pw * ph) as usize];
            if unsafe { ffx_capture(buf.as_mut_ptr(), pw, ph) } != 0 {
                self.preview = buf;
                self.preview_w = pw;
                self.preview_h = ph;
                self.preview_ok = true;
                self.preview_url = self.url.clone();
                self.menu_page = true;
            }
        }
        self.log(&format!("open menu from={:?} page_preview={}", self.menu_from, self.menu_page));
        self.scr = Screen::Menu;
        self.edit_mode = false;
        self.hide_kbd();
        self.sync_windows();
        self.dirty = true;
    }

    fn open_settings(&mut self) {
        self.log(&format!("open settings from={:?}", self.menu_from));
        self.settings_from = self.menu_from;
        self.scr = Screen::Settings;
        self.sync_windows();
        self.dirty = true;
    }

    fn open_tabs(&mut self) {
        let from = self.scr;
        let home_tab = is_home_url(&self.url);
        if from == Screen::Browser && !home_tab {
            // Giữ đúng tỉ lệ cửa sổ Firefox 1080x1812 (0,596) khi thu vào thẻ.
            let w = 300;
            let h = 504;
            let mut buf = vec![0u32; (w * h) as usize];
            let ok = unsafe { ffx_capture(buf.as_mut_ptr(), w, h) } != 0;
            if ok {
                self.preview = buf;
                self.preview_w = w;
                self.preview_h = h;
                self.preview_ok = true;
                self.preview_url = self.url.clone();
            } else {
                self.preview_ok = false;
            }
        } else {
            self.preview_ok = false;
        }
        if self.tabs.is_empty() {
            self.tabs.push(Tab {
                title: "Trang chủ".into(),
                url: "about:blank".into(),
            });
        }
        if self.sel >= self.tabs.len() {
            self.sel = 0;
        }
        self.log(&format!(
            "open tabs from={:?} n={} sel={} home={} preview={}",
            from,
            self.tabs.len(),
            self.sel,
            home_tab,
            self.preview_ok
        ));
        self.scr = Screen::Tabs;
        self.edit_mode = false;
        self.hide_kbd();
        self.sync_windows();
        self.dirty = true;
    }

    fn open_list(&mut self, kind: u8) {
        self.list_from = self.menu_from;
        self.list_kind = kind;
        self.list_title = if kind == 0 { "Dấu trang".into() } else { "Lịch sử".into() };
        self.list_items.clear();
        self.scr = Screen::List;
        self.edit_mode = false;
        self.page_input = false;
        self.hide_kbd();
        self.ensure_mar();
        let script = if kind == 0 { JS_LIST_BOOKMARKS } else { JS_LIST_HISTORY };
        let (res, dbg) = if let Some(ref mut m) = self.mar {
            m.eval_async(script)
        } else {
            (None, String::new())
        };
        self.log(&format!(
            "open list kind={} from={:?} raw_len={} resp=[{}]",
            kind,
            self.list_from,
            res.as_ref().map(|s| s.len()).unwrap_or(0),
            trunc(&dbg.replace('\n', " "), 1, 300)
        ));
        if let Some(s) = res {
            for row in s.split('\u{1d}') {
                let mut it = row.splitn(2, '\u{1c}');
                let t = it.next().unwrap_or("").to_string();
                let u = it.next().unwrap_or("").to_string();
                if !u.is_empty() && !u.starts_with("place:") && !u.starts_with("javascript:") {
                    self.list_items.push(Tab { title: t, url: u });
                }
            }
        }
        self.log(&format!("list items={}", self.list_items.len()));
        self.sync_windows();
        self.dirty = true;
    }

    fn new_tab(&mut self) {
        self.selection_reset_ui();
        self.log(&format!("new tab from={:?} n={}", self.scr, self.tabs.len()));
        self.ensure_mar();
        if let Some(ref mut m) = self.mar {
            m.new_tab();
        }
        self.url = "about:blank".into();
        self.title = "Trang chủ".into();
        self.pending_until = now_ms() + 1500;
        self.pending_url = None;
        self.nav_pending = None;
        self.can_back = false;
        self.can_fwd = false;
        self.scr = Screen::Home;
        self.edit_mode = false;
        self.page_input = false;
        self.hide_kbd();
        self.kb_reset_state();
        self.sync_windows();
        self.last_poll = 0;
        self.dirty = true;
    }

    fn close_current_tab(&mut self) {
        self.ensure_mar();
        let multi = self.tabs.len() > 1;
        self.log(&format!("close tab sel={} n={} multi={}", self.sel, self.tabs.len(), multi));
        if multi {
            if let Some(ref mut m) = self.mar {
                m.close_tab(self.sel);
            }
            // Bỏ thẻ khỏi lưới ngay để khay Thẻ cập nhật tức thì (vòng poll
            // Marionette sau đó sẽ đồng bộ lại danh sách thật).
            if self.sel < self.tabs.len() {
                self.tabs.remove(self.sel);
            }
            if self.sel >= self.tabs.len() {
                self.sel = self.tabs.len().saturating_sub(1);
            }
            if let Some(t) = self.tabs.get(self.sel) {
                self.url = t.url.clone();
                self.title = t.title.clone();
            }
        } else {
            if let Some(ref mut m) = self.mar {
                m.navigate("about:blank");
            }
            self.url = "about:blank".into();
            self.title = "Trang chủ".into();
        }
        self.pending_url = None;
        self.nav_pending = None;
        self.last_poll = 0;
        self.dirty = true;
    }

    fn go_home(&mut self) {
        self.selection_reset_ui();
        self.log("go home");
        self.scr = Screen::Home;
        self.edit_mode = false;
        self.page_input = false;
        self.hide_kbd();
        self.sync_windows();
        self.dirty = true;
    }

    // ---- text selection (Gecko long-press -> native toolbar -> clipboard) ----

    fn selection_viewport(&self) -> Viewport {
        let bottom = if self.kbd_visible { KB_Y } else { BROWSER_BOT_Y };
        let h = (bottom - (TOP_Y + TOP_H)).max(1) as f32;
        Viewport::new(SelRect::new(
            0.0,
            (TOP_Y + TOP_H) as f32,
            SW as f32,
            h,
        ))
        .with_scale(self.sel_scale.max(0.5))
    }

    fn selection_refresh_scale(&mut self) {
        let resp = match self.mar {
            Some(ref mut m) => m.eval_content("return String(window.devicePixelRatio || 1);"),
            None => None,
        };
        if let Some(s) = resp {
            if let Ok(v) = s.trim().parse::<f32>() {
                if v >= 0.5 && v <= 8.0 {
                    self.sel_scale = v;
                }
            }
        }
    }

    fn selection_unmap_windows(&self) {
        unsafe {
            ffx_unmap(SEL_TOOLBAR_WIN);
            ffx_unmap(SEL_START_WIN);
            ffx_unmap(SEL_END_WIN);
        }
    }

    fn selection_reset_ui(&mut self) {
        self.text_sel = TextSelectionUi::default();
        self.selection_unmap_windows();
        self.dirty = true;
    }

    fn selection_clear_js(&mut self) {
        if let Some(ref mut m) = self.mar {
            let _ = m.eval_content(
                "(() => { try { const s=window.getSelection(); if(s) s.removeAllRanges(); } catch(e) {} try { const a=document.activeElement; if(a && a.setSelectionRange){ const p=(a.selectionEnd||a.selectionStart||0); a.setSelectionRange(p,p); } } catch(e) {} return 'ok=1'; })()",
            );
        }
        self.selection_reset_ui();
    }

    fn selection_update_toolbar(&mut self, vp: &Viewport) {
        let editable = self.text_sel.editable.is_some();
        let has_clip = {
            let mut clip = ClipboardService::new(OsClipboard::new());
            clip.has_text()
        };
        let actions =
            nova_selection::toolbar::ToolbarActions::for_state(true, editable, has_clip);
        let list = actions.list();
        self.text_sel.toolbar_items = list.clone();
        self.text_sel.toolbar_rect = None;
        if self.text_sel.toolbar_visible && !list.is_empty() {
            let bbox = if self.text_sel.rects.is_empty() {
                // Ô nhập rỗng (không có văn bản/rect để neo): đặt toolbar ngay
                // phía trên điểm giữ chạm để vẫn có nút «Dán» / «Chọn tất cả».
                let a = self.text_sel.anchor_screen;
                Some(SelRect::new(a.x, a.y, 1.0, 40.0))
            } else {
                let mut b = self.text_sel.rects[0];
                for r in &self.text_sel.rects[1..] {
                    b = b.union(*r);
                }
                Some(b)
            };
            if let Some(bbox) = bbox {
                let spec = ToolbarSpec::default();
                self.text_sel.toolbar_rect =
                    place_toolbar(vp, bbox, list.len(), &spec).map(|a| a.rect);
            }
        }
    }

    fn selection_apply_info(&mut self, info: GeckoSelectionInfo, show_toolbar: bool) {
        let vp = self.selection_viewport();
        let mut rects = Vec::new();
        for r in &info.rects {
            let sr = page_css_rect_to_screen(&vp, *r);
            if sr.w > 1.0 && sr.h > 1.0 {
                rects.push(sr);
            }
        }
        if !info.has_selection || info.text.is_empty() || rects.is_empty() {
            self.text_sel.active = false;
            self.text_sel.text.clear();
            self.text_sel.editable = None;
            self.text_sel.rects.clear();
            self.text_sel.toolbar_visible = false;
            self.text_sel.toolbar_rect = None;
            self.text_sel.toolbar_items.clear();
            self.selection_unmap_windows();
            self.dirty = true;
            return;
        }
        self.text_sel.active = true;
        self.text_sel.text = info.text;
        self.text_sel.editable = info.editable;
        self.text_sel.rects = rects;
        self.text_sel.toolbar_visible = show_toolbar;
        self.selection_update_toolbar(&vp);
        self.dirty = true;
    }

    fn selection_touch(&mut self, phase: i32, sx: i32, sy: i32) {
        if self.scr != Screen::Browser {
            return;
        }
        self.ensure_mar();
        if phase == 1 {
            self.selection_refresh_scale();
        }
        let vp = self.selection_viewport();
        let css = screen_to_page_css(&vp, SelPoint::new(sx as f32, sy as f32));
        match phase {
            1 => {
                self.text_sel = TextSelectionUi::default();
                self.selection_unmap_windows();
                // Giữ chạm vào ảnh (<img>) -> thẻ xác nhận "Lưu ảnh" thay vì
                // chọn chữ (ảnh không có văn bản để chọn).
                let hit_script = format!("return {};", js_hit_test(css.x, css.y));
                let hit = match self.mar {
                    Some(ref mut m) => m.eval_content(&hit_script),
                    None => None,
                };
                if let Some(h) = hit.as_deref().and_then(parse_hit) {
                    if let Some(src) = h.image_src.clone().filter(|s| !s.is_empty()) {
                        self.log(&format!(
                            "sel image ({},{}) src=[{}] alt=[{}]",
                            sx,
                            sy,
                            trunc(&src, 1, 160),
                            trunc(h.image_alt.as_deref().unwrap_or(""), 1, 60)
                        ));
                        self.open_image_sheet(&src);
                        return;
                    }
                }
                let script = format!("return {};", js_select_word(css.x, css.y));
                let resp = match self.mar {
                    Some(ref mut m) => m.eval_content(&script),
                    None => None,
                };
                if let Some(info) = resp.as_deref().and_then(parse_selection_info) {
                    self.log(&format!(
                        "sel word ({},{}) has={} text_len={} rects={} editable={:?}",
                        sx,
                        sy,
                        info.has_selection,
                        info.text.chars().count(),
                        info.rects.len(),
                        info.editable
                    ));
                    self.text_sel.anchor_css = css;
                    self.text_sel.anchor_screen = SelPoint::new(sx as f32, sy as f32);
                    if info.has_selection && !info.text.is_empty() {
                        self.selection_apply_info(info, false);
                    } else if let Some(ed) = info.editable {
                        // Ô nhập rỗng/chưa có đoạn chọn vẫn cần giữ trạng thái
                        // editable để thanh công cụ hiện nút «Dán».
                        self.text_sel.active = true;
                        self.text_sel.editable = Some(ed);
                        self.dirty = true;
                    }
                } else {
                    self.log(&format!("sel word ({},{}) no reply", sx, sy));
                }
            }
            2 => {
                if !self.text_sel.active {
                    return;
                }
                let script =
                    format!("return {};", js_select_extend(self.text_sel.anchor_css, css.x, css.y));
                let resp = match self.mar {
                    Some(ref mut m) => m.eval_content(&script),
                    None => None,
                };
                if let Some(info) = resp.as_deref().and_then(parse_selection_info) {
                    if info.has_selection && !info.text.is_empty() {
                        self.selection_apply_info(info, false);
                    } else if let Some(ed) = info.editable {
                        self.text_sel.editable = Some(ed);
                    }
                }
            }
            3 => {
                if !self.text_sel.active {
                    return;
                }
                self.text_sel.toolbar_visible = true;
                let vp = self.selection_viewport();
                self.selection_update_toolbar(&vp);
                self.log(&format!(
                    "sel up text_len={} editable={:?} rects={} toolbar={:?}",
                    self.text_sel.text.chars().count(),
                    self.text_sel.editable,
                    self.text_sel.rects.len(),
                    self.text_sel.toolbar_rect
                ));
                self.dirty = true;
            }
            _ => {}
        }
    }

    fn selection_action(&mut self, action: ToolbarAction) {
        match action {
            ToolbarAction::Copy => {
                let text = self.text_sel.text.clone();
                if text.is_empty() {
                    self.toast("Không có văn bản được chọn");
                    return;
                }
                let mut clip = ClipboardService::new(OsClipboard::new());
                match clip.user_copy(&text) {
                    Ok(n) => self.log(&format!("sel copy bytes={}", n)),
                    Err(e) => self.log(&format!("sel copy err={:?}", e)),
                }
                self.toast("Đã sao chép");
                self.selection_clear_js();
            }
            ToolbarAction::Cut => {
                if self.text_sel.editable.is_none() {
                    self.toast("Không thể cắt ở đây");
                    return;
                }
                let text = self.text_sel.text.clone();
                if text.is_empty() {
                    return;
                }
                let mut clip = ClipboardService::new(OsClipboard::new());
                if let Err(e) = clip.user_copy(&text) {
                    self.log(&format!("sel cut copy err={:?}", e));
                    self.toast("Không thể cắt");
                    return;
                }
                let resp = match self.mar {
                    Some(ref mut m) => {
                        let script = format!("return {};", js_delete_selection());
                        m.eval_content(&script)
                    }
                    None => None,
                };
                let len = resp.as_deref().and_then(parse_replace_result);
                self.log(&format!("sel cut bytes={} deleted={:?}", text.len(), len));
                self.toast("Đã cắt");
                self.selection_clear_js();
            }
            ToolbarAction::Paste => {
                if self.text_sel.editable.is_none() {
                    self.toast("Không thể dán ở đây");
                    return;
                }
                let mut clip = ClipboardService::new(OsClipboard::new());
                let raw = clip.user_paste_text(now_ms()).unwrap_or_default();
                if raw.is_empty() {
                    self.toast("Clipboard trống");
                    return;
                }
                let multiline = !matches!(
                    self.text_sel.editable,
                    Some(GeckoEditable::Input)
                );
                let clean = sanitize_paste(&raw, multiline);
                let resp = match self.mar {
                    Some(ref mut m) => {
                        let script = format!("return {};", js_replace_selection(&clean));
                        m.eval_content(&script)
                    }
                    None => None,
                };
                let len = resp.as_deref().and_then(parse_replace_result);
                self.log(&format!(
                    "sel paste chars={} inserted={:?}",
                    clean.chars().count(),
                    len
                ));
                self.toast("Đã dán");
                self.selection_clear_js();
            }
            ToolbarAction::SelectAll => {
                let editable_only = self.text_sel.editable.is_some();
                let resp = match self.mar {
                    Some(ref mut m) => {
                        let script = format!("return {};", js_select_all(editable_only));
                        m.eval_content(&script)
                    }
                    None => None,
                };
                if let Some(info) = resp.as_deref().and_then(parse_selection_info) {
                    self.log(&format!(
                        "sel all editable_only={} text_len={} rects={}",
                        editable_only,
                        info.text.chars().count(),
                        info.rects.len()
                    ));
                    if info.has_selection && !info.text.is_empty() {
                        self.selection_apply_info(info, true);
                        return;
                    }
                }
                self.toast("Không có văn bản để chọn");
            }
        }
    }

    fn draw_selection_overlay(&mut self) {
        if self.scr != Screen::Browser
            || !self.text_sel.active
            || (self.text_sel.rects.is_empty() && self.text_sel.toolbar_rect.is_none())
        {
            self.selection_unmap_windows();
            return;
        }
        // Tay nắm đầu/cuối (chỉ hiển thị; kéo mở rộng được xử lý trong lúc
        // giữ ngón tay qua js_select_extend).
        let handles = match (self.text_sel.rects.first(), self.text_sel.rects.last()) {
            (Some(&f), Some(&l)) => Some((f, l)),
            _ => None,
        };
        if let Some((f, l)) = handles {
            let hw = 48;
            let hh = 72;
            let mut pts = [(0i32, 0i32); 2];
            pts[0] = (
                (f.x - hw as f32 / 2.0).round() as i32,
                (f.y + f.h - 36.0).round() as i32,
            );
            pts[1] = (
                (l.x + l.w - hw as f32 / 2.0).round() as i32,
                (l.y + l.h - 36.0).round() as i32,
            );
            for (i, win) in [SEL_START_WIN, SEL_END_WIN].iter().enumerate() {
                let (hx, hy) = pts[i];
                unsafe {
                    ffx_move(*win, hx, hy, hw, hh);
                    ffx_shape_round(*win, 22);
                }
                rrect(hx, hy, hw, hh, 22, 0xf4f2f8);
                rrect_outline(hx, hy, hw, hh, 21, 2, ACCENT);
                fill(hx + 21, hy + 18, 6, 36, 0x6b58b8);
                unsafe {
                    ffx_put(*win);
                    ffx_map(*win);
                    ffx_raise(*win);
                }
            }
        } else {
            unsafe {
                ffx_unmap(SEL_START_WIN);
                ffx_unmap(SEL_END_WIN);
            }
        }
        if self.text_sel.toolbar_visible {
            if let Some(r) = self.text_sel.toolbar_rect {
                let x = r.x.round() as i32;
                let y = r.y.round() as i32;
                let w = r.w.round() as i32;
                let h = r.h.round() as i32;
                let items = self.text_sel.toolbar_items.clone();
                let spec = ToolbarSpec::default();
                unsafe {
                    ffx_move(SEL_TOOLBAR_WIN, x, y, w, h);
                    ffx_shape_round(SEL_TOOLBAR_WIN, 24);
                }
                rrect(x, y, w, h, 24, 0x2a2932);
                rrect_outline(x, y, w, h, 23, 2, 0x4a4854);
                let item_w = spec.item_w as i32;
                let pad = spec.pad_x as i32;
                for (i, act) in items.iter().enumerate() {
                    let ix = x + pad + i as i32 * item_w;
                    let cx = ix + item_w / 2;
                    if i > 0 {
                        fill(ix, y + 20, 2, h - 40, 0x45424e);
                    }
                    text_px_c(cx, y + (h - 26) / 2, 26, TEXT, act.label());
                }
                unsafe {
                    ffx_put(SEL_TOOLBAR_WIN);
                    ffx_map(SEL_TOOLBAR_WIN);
                    ffx_raise(SEL_TOOLBAR_WIN);
                }
            } else {
                unsafe { ffx_unmap(SEL_TOOLBAR_WIN) };
            }
        } else {
            unsafe { ffx_unmap(SEL_TOOLBAR_WIN) };
        }
    }

    // ---- event handling ----

    fn tap(&mut self, which: i32, x: i32, y: i32) {
        if which == SEL_TOOLBAR_WIN {
            if self.scr == Screen::Browser
                && self.text_sel.active
                && self.text_sel.toolbar_visible
            {
                let spec = ToolbarSpec::default();
                let rel = x as f32 - spec.pad_x;
                if rel >= 0.0 {
                    let idx = (rel / spec.item_w).floor() as usize;
                    if let Some(action) = self.text_sel.toolbar_items.get(idx).copied() {
                        self.selection_action(action);
                    }
                }
            }
            self.dirty = true;
            return;
        }
        let ax = x;
        let ay = match which {
            2 => y + TOP_Y,
            3 => y + TOP_Y,
            4 => y + BROWSER_BOT_Y,
            5 => y + KB_Y,
            7 => y + DL_CARD_Y,
            _ => y,
        };
        if which == 5 && self.kbd_visible {
            self.kbd_tap(ax, ay);
            return;
        }
        if which == 7 {
            self.tap_dl_card(ax, ay);
            self.dirty = true;
            return;
        }
        match self.scr {
            Screen::Home => self.tap_home(ax, ay),
            Screen::Browser => self.tap_browser(ax, ay, which),
            Screen::Menu => self.tap_menu(ax, ay),
            Screen::Settings => self.tap_settings(ax, ay),
            Screen::Tabs => self.tap_tabs(ax, ay),
            Screen::List => self.tap_list(ax, ay),
            Screen::Downloads => self.tap_downloads(ax, ay),
            Screen::DlSheet => self.tap_dl_sheet(ax, ay),
        }
        self.dirty = true;
    }

    fn tap_home(&mut self, ax: i32, ay: i32) {
        if self.edit_mode {
            if ax > 960 && ay > TOP_Y && ay < TOP_Y + 150 {
                self.edit_mode = false;
                self.hide_kbd();
                return;
            }
            return;
        }
        for i in 0..8 {
            let col = i % 4;
            let row = i / 4;
            let cx = 147 + col * 268;
            let ty = if row == 0 { 466 } else { 778 };
            if ax >= cx - 92 && ax < cx + 92 && ay >= ty - 12 && ay < ty + 240 {
                if i < 7 {
                    let (name, url) = (SHORTCUTS[i as usize].name, SHORTCUTS[i as usize].url);
                    self.log(&format!("home shortcut {} -> {}", name, url));
                    self.open_url(url);
                } else {
                    self.start_address_edit(Screen::Home);
                }
                return;
            }
        }
        if ay >= 1110 && ay <= 1220 && ax >= 230 && ax <= 850 {
            self.toast("Trình theo dõi bị chặn: 1");
            return;
        }
        if ay >= 2010 && ay <= 2140 && ax >= 24 && ax <= 1056 {
            self.start_address_edit(Screen::Home);
            return;
        }
        if ay >= 2140 && ay <= 2268 {
            if ax < 216 {
                self.toast("Không có trang trước");
            } else if ax < 432 {
                self.toast("Không có trang tiếp theo");
            } else if ax < 648 {
                self.start_address_edit(Screen::Home);
            } else if ax < 864 {
                self.open_menu();
            } else {
                self.open_tabs();
            }
        }
    }

    fn tap_browser(&mut self, ax: i32, ay: i32, which: i32) {
        if which == 3 || (ay >= TOP_Y && ay < TOP_Y + TOP_H) {
            if ax < 120 {
                self.open_menu();
            } else if ax >= 120 && ax < 812 {
                if !self.edit_mode {
                    self.start_address_edit(Screen::Browser);
                }
            } else if ax >= 824 && ax <= 1052 {
                self.toast("Đăng nhập Firefox chưa được hỗ trợ");
            }
            return;
        }
        if which == 4 || (ay >= BROWSER_BOT_Y && ay < SH - SAFE_BOTTOM) {
            if ay < BROWSER_BOT_Y + 108 {
                if ax < 120 {
                    let u = self.url.clone();
                    let c = cstr(&u);
                    unsafe { ffx_clip_add_text(c.as_ptr()) };
                    self.toast("Đã sao chép địa chỉ");
                } else if ax >= 940 {
                    let ok = if let Some(ref mut m) = self.mar {
                        m.reload()
                    } else {
                        false
                    };
                    self.log(&format!("reload ok={}", ok));
                    self.toast("Đang tải lại…");
                } else if !self.edit_mode {
                    self.start_address_edit(Screen::Browser);
                }
            } else {
                if ax < 216 {
                    if let Some(ref mut m) = self.mar {
                        m.go_back();
                    }
                    self.log("back");
                    self.last_poll = 0;
                } else if ax < 432 {
                    if let Some(ref mut m) = self.mar {
                        m.go_forward();
                    }
                    self.log("forward");
                    self.last_poll = 0;
                } else if ax < 648 {
                    self.new_tab();
                } else if ax < 864 {
                    self.open_menu();
                } else {
                    self.open_tabs();
                }
            }
        }
    }

    fn tap_menu(&mut self, ax: i32, ay: i32) {
        if ay < 1236 {
            let dest = self.menu_from;
            self.log(&format!("menu close -> {:?}", dest));
            self.scr = dest;
            self.sync_windows();
            return;
        }
        if ax >= 950 && ax <= 1040 && ay >= 1290 && ay <= 1370 {
            let dest = self.menu_from;
            self.log(&format!("menu close -> {:?}", dest));
            self.scr = dest;
            self.sync_windows();
            return;
        }
        if ay >= 1506 && ay <= 1682 && ax >= 48 && ax <= 1032 {
            let col = ((ax - 48) / 246).clamp(0, 3);
            self.log(&format!("menu shortcut col={}", col));
            match col {
                0 => self.open_list(0), // Dấu trang
                1 => self.open_list(1), // Lịch sử
                2 => {
                    let from = self.menu_from;
                    self.open_downloads(from);
                }
                _ => self.open_url("about:logins"),
            }
            return;
        }
        if ay >= 1718 && ay <= 1888 && ax >= 48 && ax <= 1032 {
            self.toast("Đăng nhập Firefox chưa được hỗ trợ");
            return;
        }
        if ay > 1888 && ay <= 2090 && ax >= 48 && ax <= 1032 {
            self.open_settings();
            return;
        }
        if ay >= 1292 && ay <= 1488 && ax >= 48 && ax <= 1032 {
            self.toast("Firefox đã là trình duyệt mặc định");
        }
    }

    fn tap_settings(&mut self, ax: i32, ay: i32) {
        if ax >= 860 && ax <= 1056 && ay >= 140 && ay <= 270 {
            let dest = if self.settings_from == Screen::Browser {
                Screen::Browser
            } else {
                Screen::Home
            };
            self.log(&format!("settings done -> {:?}", dest));
            self.scr = dest;
            self.sync_windows();
            return;
        }
        self.toast("Tính năng đang được phát triển");
    }

    // Thẻ đầu tiên của trang lưới đang hiển thị (mỗi trang 2x3 = 6 thẻ, luôn
    // chứa thẻ đang chọn).
    fn tab_page_start(&self, n: usize) -> usize {
        if n <= TAB_PAGE {
            0
        } else {
            (self.sel.min(n - 1) / TAB_PAGE) * TAB_PAGE
        }
    }

    // Đóng riêng thẻ `idx` (nút × trên thẻ trong khay Thẻ). Thẻ khác vẫn
    // giữ nguyên; nếu thẻ đang chọn bị đóng thì chọn sang thẻ kế bên.
    fn close_tab_idx(&mut self, idx: usize) {
        if idx >= self.tabs.len() {
            return;
        }
        let n = self.tabs.len();
        self.log(&format!(
            "close tab idx={} sel={} n={} url=[{}]",
            idx, self.sel, n, self.tabs[idx].url
        ));
        if n <= 1 {
            // Thẻ cuối cùng: Firefox tạo thẻ trắng mới sau khi đóng -> về Home.
            self.ensure_mar();
            if let Some(ref mut m) = self.mar {
                m.navigate("about:blank");
            }
            self.sel = 0;
            self.url = "about:blank".into();
            self.title = "Trang chủ".into();
            self.pending_url = None;
            self.nav_pending = None;
            self.pending_until = 0;
            self.last_poll = 0;
            self.go_home();
            return;
        }
        self.ensure_mar();
        if let Some(ref mut m) = self.mar {
            m.close_tab(idx);
        }
        // Cập nhật lưới ngay; vòng poll Marionette sau sẽ đồng bộ lại.
        self.tabs.remove(idx);
        if idx < self.sel {
            self.sel -= 1;
        } else if idx == self.sel {
            if self.sel >= self.tabs.len() {
                self.sel = self.tabs.len() - 1;
            }
            // removeTab của Gecko tự chọn thẻ khác: ép chọn đúng thẻ `sel`.
            if let Some(ref mut m) = self.mar {
                m.select_tab(self.sel);
            }
            self.can_back = false;
            self.can_fwd = false;
        }
        if let Some(t) = self.tabs.get(self.sel) {
            self.url = t.url.clone();
            self.title = t.title.clone();
        }
        self.pending_url = None;
        self.nav_pending = None;
        self.pending_until = 0;
        self.last_poll = 0;
        self.dirty = true;
    }

    // Chọn thẻ `idx` rồi rời khay Thẻ để xem thẻ đó (Trang chủ nếu là tab trống).
    fn select_tab_idx(&mut self, idx: usize) {
        self.selection_reset_ui();
        if idx >= self.tabs.len() {
            return;
        }
        if idx != self.sel {
            self.ensure_mar();
            self.log(&format!(
                "select tab idx={} from={} url=[{}]",
                idx, self.sel, self.tabs[idx].url
            ));
            if let Some(ref mut m) = self.mar {
                m.select_tab(idx);
            }
            self.sel = idx;
            self.url = self.tabs[idx].url.clone();
            self.title = self.tabs[idx].title.clone();
            self.pending_url = None;
            self.nav_pending = None;
            self.pending_until = 0;
            self.can_back = false;
            self.can_fwd = false;
            self.last_poll = 0;
        } else {
            self.log(&format!("select tab idx={} (current)", idx));
        }
        if is_home_url(&self.url) {
            self.go_home();
        } else {
            self.scr = Screen::Browser;
            self.edit_mode = false;
            self.page_input = false;
            self.hide_kbd();
            self.sync_windows();
            self.dirty = true;
        }
    }

    fn tap_tabs(&mut self, ax: i32, ay: i32) {
        let n = self.tabs.len();
        if n == 0 {
            return;
        }
        let ws = self.tab_page_start(n);
        let vis = (n - ws).min(TAB_PAGE);
        for i in 0..vis {
            let col = (i % TAB_COLS) as i32;
            let row = (i / TAB_COLS) as i32;
            let x = TAB_CARD_X0 + col * TAB_COL_PITCH;
            let y = TAB_CARD_Y0 + row * TAB_ROW_PITCH;
            // Gồm cả viền gradient (nới 8px) và nhãn logo + tên dưới thẻ.
            if ax >= x - 8
                && ax <= x + TAB_CARD_W + 8
                && ay >= y - 8
                && ay <= y + TAB_CARD_H + 86
            {
                // Nút × (góc trên-phải) đóng riêng thẻ này, ưu tiên trước
                // vùng chọn thẻ.
                let bx = x + TAB_CARD_W - TAB_CLOSE_DX;
                let by = y + TAB_CLOSE_DY;
                if (ax - bx).abs() <= TAB_CLOSE_HIT && (ay - by).abs() <= TAB_CLOSE_HIT {
                    self.close_tab_idx(ws + i);
                    return;
                }
                self.select_tab_idx(ws + i);
                return;
            }
        }
        // Thanh phân đoạn «Riêng tư | Thẻ | Đồng bộ hóa».
        if ay >= TAB_SEG_Y && ay <= TAB_SEG_Y + TAB_SEG_H {
            if ax >= 470 && ax <= 610 {
                return;
            }
            self.toast("Chỉ hỗ trợ thẻ thường");
            return;
        }
        // 3 nút tròn: thùng rác (đóng thẻ đang chọn), «+» (thẻ mới), dấu tích tím.
        let near = |cx: i32| ax >= cx - 70 && ax <= cx + 70 && (ay - TAB_BTN_Y).abs() <= 70;
        if near(TAB_TRASH_X) {
            let multi = self.tabs.len() > 1;
            self.close_current_tab();
            if !multi {
                self.scr = Screen::Home;
                self.sync_windows();
                self.dirty = true;
            }
        } else if near(TAB_ADD_X) {
            self.new_tab();
        } else if near(TAB_CHECK_X) {
            let idx = self.sel;
            self.select_tab_idx(idx);
        }
    }

    fn handle_invoker(&mut self, op: i32) {
        self.log(&format!("invoker op={}", op));
        match op {
            1 => {
                if !self.edit_mode {
                    self.page_input = true;
                    self.kb_reset_state();
                    self.show_kbd();
                }
            }
            2 => {
                if self.page_input {
                    self.page_input = false;
                    self.hide_kbd();
                }
            }
            3 => {
                if self.kbd_visible && !self.edit_mode {
                    self.page_input = false;
                    self.hide_kbd();
                } else if !self.edit_mode {
                    self.page_input = true;
                    self.show_kbd();
                }
            }
            _ => {}
        }
    }

    fn tap_list(&mut self, ax: i32, ay: i32) {
        if ay < TOP_Y + TOP_H {
            if ax < 140 {
                let dest = self.list_from;
                self.log(&format!("list close -> {:?}", dest));
                self.scr = dest;
                self.sync_windows();
            }
            return;
        }
        if ay >= LIST_Y0 {
            let idx = (ay - LIST_Y0) / LIST_ROW_H;
            if idx >= 0
                && (idx as usize) < self.list_items.len()
                && (idx as usize) < LIST_MAX_ROWS
            {
                let u = self.list_items[idx as usize].url.clone();
                self.log(&format!("list open idx={} url=[{}]", idx, u));
                self.open_url(&u);
            }
        }
    }

    // ---- drawing ----

    fn draw_all(&mut self) {
        match self.scr {
            Screen::Home => {
                self.draw_home();
                if self.edit_mode {
                    self.draw_edit_bar();
                }
                unsafe { ffx_put(2) };
            }
            Screen::Menu => {
                let mut drew_page = false;
                if self.menu_page && self.preview_ok && !self.preview.is_empty() {
                    fill(0, TOP_Y, SW, SH - STATUS_H - SAFE_BOTTOM, BG);
                    blit_u32(
                        &self.preview,
                        self.preview_w.max(1),
                        self.preview_h.max(1),
                        0,
                        TOP_Y + TOP_H,
                        SW,
                        BROWSER_BOT_Y - (TOP_Y + TOP_H),
                    );
                    drew_page = true;
                }
                if !drew_page {
                    self.draw_home();
                }
                blend_rect(0, TOP_Y, SW, SH - STATUS_H - SAFE_BOTTOM, 0x0c0b10, 168);
                self.draw_menu();
                unsafe { ffx_put(2) };
            }
            Screen::Settings => {
                self.draw_settings();
                unsafe { ffx_put(2) };
            }
            Screen::Tabs => {
                self.draw_tabs();
                unsafe { ffx_put(2) };
            }
            Screen::List => {
                self.draw_list();
                unsafe { ffx_put(2) };
            }
            Screen::Downloads => {
                self.draw_downloads();
                unsafe { ffx_put(2) };
            }
            Screen::DlSheet => {
                self.draw_dl_sheet();
                unsafe { ffx_put(2) };
            }
            Screen::Browser => {
                self.draw_browser_top();
                unsafe { ffx_put(3) };
                if !self.kbd_visible {
                    self.draw_browser_bottom();
                    unsafe { ffx_put(4) };
                }
                if self.dl_card_visible() {
                    self.draw_dl_card();
                    unsafe { ffx_put(7) };
                }
            }
        }
        if self.kbd_visible {
            self.draw_kbd();
        }
        if !self.kmsg.is_empty() && now_ms() < self.kmsg_until {
            self.draw_toast();
            match self.scr {
                Screen::Browser => unsafe { ffx_put(3) },
                _ => unsafe { ffx_put(2) },
            }
            if self.kbd_visible {
                unsafe { ffx_put(5) };
            }
        }
        if self.scr == Screen::Browser {
            self.draw_selection_overlay();
        } else {
            self.selection_unmap_windows();
        }
        self.dirty = false;
    }

    fn draw_volume_hud(&self) {
        // The OS volume HUD, rendered by the shared nova-volume-hud.h code
        // (exactly the same geometry/colors/state as the DRM framebuffer path).
        // Window 6 is shaped to the pill + mute silhouette, so the pixels
        // around the rounded shapes reveal the underlying Firefox content.
        unsafe {
            nvx_volume_hud_draw(0);
            ffx_put(6);
        }
    }

    fn volume_hud_tick(&mut self, now: u64) {
        if self.volume_visible && now >= self.volume_until {
            unsafe { ffx_unmap(6) };
            self.volume_visible = false;
        }
    }

    fn draw_toast(&self) {
        let msg = trunc(&self.kmsg, 2, 900);
        let tw = textw(2, &msg);
        let pw = (tw + 80).min(1000);
        let x = (SW - pw) / 2;
        let y = if self.kbd_visible { KB_Y - 120 } else { 1500 };
        rrect(x, y, pw, 76, 38, 0x333238);
        text_c(SW / 2, y + 20, 2, TEXT, &msg);
    }

    fn draw_home(&self) {
        fill(0, TOP_Y, SW, SH - STATUS_H - SAFE_BOTTOM, BG);
        blit_rgba(FF_LOGO, 128, 128, 346, 212, 112, 112);
        text_bold(472, 234, 4, TEXT, "Firefox");
        for i in 0..8 {
            let col = i % 4;
            let row = i / 4;
            let cx = 147 + col * 268;
            let ty = if row == 0 { 466 } else { 778 };
            if i < 7 {
                let s = &SHORTCUTS[i as usize];
                rrect(cx - 80, ty, 160, 160, 38, s.tile);
                blit_rgba(s.icon, 96, 96, cx - 58, ty + 22, 116, 116);
                let name = trunc(s.name, 2, 236);
                text_c(cx, ty + 178, 2, TEXT, &name);
                if !s.sub.is_empty() {
                    let sub = trunc(s.sub, 2, 236);
                    text_c(cx, ty + 218, 2, DIM, &sub);
                }
            } else {
                rrect(cx - 80, ty, 160, 160, 38, CARD);
                icon(cx, ty + 80, 64, TEXT, I_ADD);
                let name = trunc("Thêm lối tắt", 2, 236);
                text_c(cx, ty + 178, 2, TEXT, &name);
            }
        }
        rrect(238, 1115, 604, 96, 48, CARD);
        icon(300, 1163, 44, ACCENT, I_SHIELD);
        text(352, 1147, 2, TEXT, "Trình theo dõi bị chặn: 1");
        rrect(24, 2016, 1032, 120, 60, CARD2);
        text_c(540, 2060, 2, TEXT, "Tìm kiếm hoặc nhập địa chỉ");
        icon(108, 2202, 48, MUTED, I_BACK);
        icon(324, 2202, 48, MUTED, I_FWD);
        icon(540, 2202, 48, TEXT, I_SEARCH);
        icon(756, 2202, 52, TEXT, I_MORE);
        draw_tabs_badge(972, 2202, TEXT, self.tabs.len());
    }

    fn draw_edit_bar(&self) {
        rrect(24, TOP_Y + 24, 1032, 108, 54, CARD);
        icon(76, TOP_Y + 78, 36, DIM, I_SEARCH);
        let s = self.buf_str();
        if s.is_empty() {
            text(122, TOP_Y + 60, 2, MUTED, "Tìm kiếm hoặc nhập địa chỉ");
        } else {
            let shown = trunc(&s, 2, 760);
            text(122, TOP_Y + 60, 2, TEXT, &shown);
            let tw = textw(2, &s).min(760);
            fill(122 + tw + 4, TOP_Y + 54, 3, 46, TEXT);
        }
        icon(1008, TOP_Y + 78, 40, TEXT, I_CLOSE);
    }

    fn draw_browser_top(&self) {
        fill(0, TOP_Y, SW, TOP_H, BG_BAR);
        icon(64, TOP_Y + 78, 48, TEXT, I_MENU);
        rrect(120, TOP_Y + 30, 692, 96, 48, CARD2);
        if self.edit_mode {
            icon(164, TOP_Y + 78, 34, DIM, I_SEARCH);
            let s = self.buf_str();
            if s.is_empty() {
                text(198, TOP_Y + 62, 2, MUTED, "Tìm kiếm hoặc nhập địa chỉ");
            } else {
                let shown = trunc(&s, 2, 540);
                text(198, TOP_Y + 62, 2, TEXT, &shown);
                let tw = textw(2, &s).min(540);
                fill(198 + tw + 4, TOP_Y + 56, 3, 44, TEXT);
            }
        } else {
            icon(164, TOP_Y + 78, 32, DIM, I_LOCK);
            let d = domain_of(&self.url);
            let shown = trunc(&d, 2, 560);
            text(198, TOP_Y + 62, 2, TEXT, &shown);
        }
        rrect(824, TOP_Y + 32, 224, 92, 46, BLUE);
        text_c(936, TOP_Y + 62, 2, TEXT, "Đăng nhập");
    }

    fn draw_browser_bottom(&self) {
        fill(0, BROWSER_BOT_Y, SW, BOT_H, BG_BAR);
        icon(64, BROWSER_BOT_Y + 54, 46, TEXT, I_SHARE);
        rrect(120, BROWSER_BOT_Y + 6, 936, 96, 48, CARD2);
        icon(166, BROWSER_BOT_Y + 54, 32, DIM, I_LOCK);
        let d = domain_of(&self.url);
        let shown = trunc(&d, 2, 680);
        text_c(580, BROWSER_BOT_Y + 38, 2, TEXT, &shown);
        icon(1006, BROWSER_BOT_Y + 54, 40, TEXT, I_REFRESH);
        let by = BROWSER_BOT_Y + 162;
        let bc = if self.can_back { TEXT } else { 0x6a6870 };
        let fc = if self.can_fwd { TEXT } else { 0x6a6870 };
        icon(108, by, 48, bc, I_BACK);
        icon(324, by, 48, fc, I_FWD);
        icon(540, by, 52, TEXT, I_ADD);
        icon(756, by, 52, TEXT, I_MORE);
        draw_tabs_badge(972, by, TEXT, self.tabs.len());
    }

    fn draw_settings(&self) {
        fill(0, TOP_Y, SW, SH - STATUS_H - SAFE_BOTTOM, BG);
        text_bold_c(540, 186, 3, TEXT, "Cài đặt");
        rrect(876, 152, 168, 96, 48, 0x3a2d55);
        text_c(960, 182, 2, 0xd7bbff, "Xong");
        rrect(24, 300, 1032, 140, 40, CARD);
        text(64, 344, 2, TEXT, "Đặt làm trình duyệt mặc định");
        text(64, 476, 2, DIM, "Đặt các liên kết từ trang web, email và");
        text(64, 516, 2, DIM, "tin nhắn để tự động mở trong Firefox.");
        text(64, 640, 2, 0xb0aeb6, "TÀI KHOẢN");
        rrect(24, 700, 1032, 132, 40, CARD);
        icon(92, 766, 48, TEXT, I_SYNC);
        text(140, 750, 2, TEXT, "Đồng bộ hóa và lưu dữ liệu");
        icon(1000, 766, 40, DIM, I_FWD);
        text(64, 880, 2, DIM, "Đăng nhập để đồng bộ các thẻ, dấu");
        text(64, 920, 2, DIM, "trang, mật khẩu, v.v.");
        text(64, 1040, 2, 0xb0aeb6, "TỔNG QUÁT");
        rrect(24, 1104, 1032, 1300, 40, CARD);
        let rows = [
            ("Duyệt", ""),
            ("Tìm kiếm", "Google"),
            ("Thẻ mới", "Trang chủ Firefox"),
            ("Trang chủ", "Trang chủ Firefox"),
            ("Giao diện", ""),
            ("Thanh địa chỉ", ""),
            ("Thông báo", ""),
            ("Quyền riêng tư và bảo mật", ""),
            ("Xoá dữ liệu duyệt web", ""),
        ];
        for (i, (label, val)) in rows.iter().enumerate() {
            let ry = 1104 + i as i32 * 128;
            text(64, ry + 44, 2, TEXT, label);
            if !val.is_empty() {
                text_r(948, ry + 44, 2, DIM, val);
            }
            icon(1000, ry + 64, 40, 0xb0aeb6, I_FWD);
            if i + 1 < rows.len() {
                fill(64, ry + 127, 992, 2, DIVIDER);
            }
        }
    }

    fn draw_tabs(&self) {
        fill(0, TOP_Y, SW, SH - STATUS_H - SAFE_BOTTOM, BG);
        let n = self.tabs.len();
        if n == 0 {
            return;
        }
        // Lưới thẻ: 2 cột x 3 hàng, trang chứa thẻ đang chọn.
        let ws = self.tab_page_start(n);
        let vis = (n - ws).min(TAB_PAGE);
        for i in 0..vis {
            let idx = ws + i;
            let col = (i % TAB_COLS) as i32;
            let row = (i / TAB_COLS) as i32;
            let x = TAB_CARD_X0 + col * TAB_COL_PITCH;
            let y = TAB_CARD_Y0 + row * TAB_ROW_PITCH;
            if idx == self.sel {
                // Thẻ đang chọn: viền gradient dày 9px nới ra ngoài thân thẻ.
                rrect_ring_conic(
                    x - 9,
                    y - 9,
                    TAB_CARD_W + 18,
                    TAB_CARD_H + 18,
                    38,
                    9,
                    &TAB_RING_STOPS,
                );
                rrect(x - 1, y - 1, TAB_CARD_W + 2, TAB_CARD_H + 2, 30, BG);
            } else {
                // Thẻ thường: viền mỏng màu xám.
                rrect_outline(x, y, TAB_CARD_W, TAB_CARD_H, 28, 3, 0x413e48);
                rrect(x + 3, y + 3, TAB_CARD_W - 6, TAB_CARD_H - 6, 25, BG);
            }
            let (px, py, pw, ph) = (x + 4, y + 4, TAB_CARD_W - 8, TAB_CARD_H - 8);
            self.draw_tab_preview(idx, px, py, pw, ph);
            // Nút × đóng riêng thẻ này ở góc trên-phải (cùng kiểu nút tròn
            // nền tối viền mảnh của khay Thẻ).
            let (bx, by) = (x + TAB_CARD_W - TAB_CLOSE_DX, y + TAB_CLOSE_DY);
            rrect(
                bx - TAB_CLOSE_R,
                by - TAB_CLOSE_R,
                TAB_CLOSE_R * 2,
                TAB_CLOSE_R * 2,
                TAB_CLOSE_R,
                0x1d1b26,
            );
            rrect_outline(
                bx - TAB_CLOSE_R,
                by - TAB_CLOSE_R,
                TAB_CLOSE_R * 2,
                TAB_CLOSE_R * 2,
                TAB_CLOSE_R - 1,
                2,
                0x3d3a49,
            );
            icon(bx, by, 34, 0xfafafc, I_CLOSE);
            self.draw_tab_label(idx, x + TAB_CARD_W / 2, y + TAB_CARD_H);
        }
        // Thanh phân đoạn «Riêng tư | Thẻ | Đồng bộ hóa».
        rrect(40, TAB_SEG_Y, 1000, TAB_SEG_H, 57, 0x1a1822);
        rrect_outline(40, TAB_SEG_Y, 1000, TAB_SEG_H, 57, 2, 0x34323c);
        rrect(TAB_PILL_X, TAB_SEG_Y + 12, TAB_PILL_W, 92, 46, 0x121214);
        text_px_bold_c_sp(338, TAB_SEG_Y + 32, 50, DIM, "Riêng tư");
        text_px_bold_c_sp(539, TAB_SEG_Y + 32, 50, TEXT, "Thẻ");
        text_px_bold_c_sp(785, TAB_SEG_Y + 32, 50, DIM, "Đồng bộ hóa");
        // 3 nút tròn: thùng rác, «+» (nền trong, viền mảnh, glyph trắng) và
        // nút dấu tích tím đặc.
        self.draw_tab_round_btn(TAB_TRASH_X, false);
        self.draw_tab_round_btn(TAB_ADD_X, false);
        self.draw_tab_round_btn(TAB_CHECK_X, true);
        self.draw_trash_glyph(TAB_TRASH_X, TAB_BTN_Y);
        icon(TAB_ADD_X + 2, TAB_BTN_Y + 2, 64, 0xfafafc, I_ADD);
        self.draw_check_glyph(TAB_CHECK_X, TAB_BTN_Y);
    }

    fn draw_tab_round_btn(&self, cx: i32, filled: bool) {
        let r = TAB_BTN_R;
        if filled {
            rrect(cx - r, TAB_BTN_Y - r, r * 2, r * 2, r, 0xb194ff);
        } else {
            rrect(cx - r, TAB_BTN_Y - r, r * 2, r * 2, r, 0x1d1b26);
            rrect_outline(cx - r, TAB_BTN_Y - r, r * 2, r * 2, r - 1, 2, 0x3d3a49);
        }
    }

    // Glyph thùng rác nét mảnh (quai + nắp + thân bo góc + 2 vạch dọc) vẽ
    // bằng hình khối để không phụ thuộc bộ icon (bộ icon OS chỉ có bản đặc).
    fn draw_trash_glyph(&self, cx: i32, cy: i32) {
        let c = 0xfafafc;
        // Quai trên.
        rrect_outline(cx - 10, cy - 25, 22, 18, 9, 5, c);
        // Nắp.
        rrect(cx - 23, cy - 15, 46, 6, 3, c);
        // Thân.
        rrect_outline(cx - 18, cy - 11, 41, 37, 10, 5, c);
        // Hai vạch dọc bên trong.
        fill(cx - 6, cy - 4, 5, 20, c);
        fill(cx + 5, cy - 4, 5, 20, c);
    }

    // Dấu tích nét tròn dày kiểu ảnh thiết kế: nét gấp khúc 2 đoạn bo tròn
    // đầu (icon «check» trong bộ Material Icons quá cao và mảnh so với ảnh).
    fn draw_check_glyph(&self, cx: i32, cy: i32) {
        let c = 0x1e1042;
        thick_seg(cx - 16, cy + 1, cx - 1, cy + 10, 2.8, c);
        thick_seg(cx - 1, cy + 10, cx + 20, cy - 9, 2.8, c);
    }

    // Ảnh xem trước bên trong thẻ: tab Trang chủ vẽ trang chủ thu nhỏ; tab
    // thường dùng ảnh chụp cửa sổ Firefox nếu có, còn lại là khung giữ chỗ.
    fn draw_tab_preview(&self, idx: usize, px: i32, py: i32, pw: i32, ph: i32) {
        let t = &self.tabs[idx];
        if is_home_url(&t.url) {
            self.draw_mini_home(px, py, pw, ph);
        } else if self.preview_ok
            && !self.preview.is_empty()
            && !self.preview_url.is_empty()
            && same_page(&self.preview_url, &t.url)
        {
            fill(px, py, pw, ph, 0x232227);
            let sw = self.preview_w.max(1);
            let sh = self.preview_h.max(1);
            let (dw, dh) = if sw * ph > sh * pw {
                (pw, (sh * pw / sw).max(1))
            } else {
                ((sw * ph / sh).max(1), ph)
            };
            let dx = px + (pw - dw) / 2;
            let dy = py + (ph - dh) / 2;
            blit_u32(&self.preview, sw, sh, dx, dy, dw, dh);
        } else {
            fill(px, py, pw, ph, 0x26252b);
            let label = if t.title.is_empty() {
                domain_of(&t.url)
            } else {
                t.title.clone()
            };
            let l1 = trunc(&label, 2, pw - 48);
            text_c(px + pw / 2, py + ph / 2 - 36, 2, DIM, &l1);
            let d = domain_of(&t.url);
            let l2 = trunc(&d, 1, pw - 48);
            text_c(px + pw / 2, py + ph / 2 + 14, 1, MUTED, &l2);
        }
    }

    // Logo Firefox + tên thẻ, canh giữa theo thẻ, nằm ngay dưới thẻ.
    fn draw_tab_label(&self, idx: usize, ccx: i32, card_bottom: i32) {
        let t = &self.tabs[idx];
        let label = if is_home_url(&t.url) {
            "Trang chủ".to_string()
        } else if t.title.is_empty() {
            domain_of(&t.url)
        } else {
            t.title.clone()
        };
        let lab = trunc_px(&label, 49, 400);
        let tw = textw_px_bsp(49, &lab) + 2;
        let (logo, gap) = (47, 8);
        let gx = ccx - (logo + gap + tw) / 2;
        blit_rgba(FF_LOGO, 128, 128, gx, card_bottom + 27, logo, logo);
        text_px_bold_sp(gx + logo + gap - 1, card_bottom + 24, 49, TEXT, &lab);
    }

    fn draw_list(&self) {
        fill(0, TOP_Y, SW, SH - STATUS_H - SAFE_BOTTOM, BG);
        fill(0, TOP_Y, SW, TOP_H, BG_BAR);
        icon(72, TOP_Y + 78, 50, TEXT, I_BACK);
        text_bold(148, TOP_Y + 54, 3, TEXT, &self.list_title);
        fill(0, TOP_Y + TOP_H, SW, 2, DIVIDER);
        if self.list_items.is_empty() {
            let msg = if self.list_kind == 0 {
                "Chưa có dấu trang"
            } else {
                "Chưa có lịch sử duyệt web"
            };
            text_c(SW / 2, LIST_Y0 + 220, 2, MUTED, msg);
            return;
        }
        let cp = if self.list_kind == 0 { I_STAR } else { I_HISTORY };
        for (i, it) in self.list_items.iter().take(LIST_MAX_ROWS).enumerate() {
            let ry = LIST_Y0 + i as i32 * LIST_ROW_H;
            rrect(36, ry + 16, 104, 104, 30, CARD);
            icon(88, ry + 68, 44, ACCENT, cp);
            let t = trunc(&it.title, 2, 800);
            text(164, ry + 30, 2, TEXT, &t);
            let d = domain_of(&it.url);
            let sub = trunc(&d, 1, 800);
            text(164, ry + 78, 1, MUTED, &sub);
            fill(164, ry + LIST_ROW_H - 1, 880, 2, DIVIDER);
        }
    }

    fn draw_downloads(&self) {
        fill(0, TOP_Y, SW, SH - STATUS_H - SAFE_BOTTOM, 0x1d1a21);
        text_px_bold_c(540, 191, 70, TEXT, "Tải xuống");
        // Nút «Xong» có viền bo tròn (chỉ viền, nền cùng màu màn hình).
        rrect_outline(825, 168, 205, 112, 56, 2, 0x3a383c);
        text_px(867, 191, 70, TEXT, "Xong");
        // Dải lọc loại nội dung: ngôi sao + khay, đồng hồ, tải xuống, sách mở.
        vgrad_rrect(37, 305, 1005, 103, 51, 0x3e3d43, 0x434248);
        rrect(548, 312, 238, 90, 30, 0x515056);
        icon(162, 349, 46, 0xfbfbfd, I_STAR);
        arc_seg(162, 355, 21.5, 2.4, 42.0, 138.0, 0xfbfbfd);
        icon(413, 358, 58, 0xfbfbfd, I_SCHEDULE);
        icon_download_outline(665, 358, 1.05, 0xfbfbfd);
        icon_book_outline(915, 358, 49, 46, 0xfbfbfd);
        if self.dl_entries.is_empty() {
            text_c(SW / 2, DL_ROW_Y0 + 220, 2, MUTED, "Chưa có tệp tải xuống");
            return;
        }
        let now = now_ms() / 1000;
        let newest = self.dl_entries[0].mtime;
        let hdr = rel_time_vn(now.saturating_sub(newest));
        text_px_bold(88, 467, 70, TEXT, &hdr);
        for (i, e) in self.dl_entries.iter().take(DL_MAX_CARDS).enumerate() {
            let cy = DL_ROW_Y0 + i as i32 * DL_ROW_H;
            rrect(51, cy, 976, 175, 55, 0x312e35);
            if i > 0 {
                fill(205, cy, 822, 2, 0x403d44);
            }
            rrect_outline(91, cy + 53, 68, 69, 15, 3, 0x8c8991);
            let ext = ext_label(&e.name);
            if !ext.is_empty() {
                text_px_c(126, cy + 77, 31, 0x9a97a0, &ext);
            }
            let nm = trunc_px(&e.name, 71, 783);
            text_px(202, cy + 24, 71, 0xf2f0f6, &nm);
            // Dòng cỡ tệp ngay dưới tên (xám nhạt, 68 px).
            let sz = fmt_size_vn(e.size);
            text_px(201, cy + 93, 68, 0xa3a0a8, &sz);
        }
    }

    fn draw_dl_sheet(&self) {
        fill(0, TOP_Y, SW, SH - STATUS_H - SAFE_BOTTOM, 0x141416);
        if self.menu_page && self.preview_ok && !self.preview.is_empty() {
            blit_u32(
                &self.preview,
                self.preview_w.max(1),
                self.preview_h.max(1),
                0,
                TOP_Y + TOP_H,
                SW,
                BROWSER_BOT_Y - (TOP_Y + TOP_H),
            );
        }
        blend_rect(0, TOP_Y, SW, SH - STATUS_H - SAFE_BOTTOM, 0x0c0b10, 145);
        let Some(ref o) = self.dl_offer else {
            return;
        };
        // Thẻ xác nhận: ba dải ngăn bởi hai đường kẻ mảnh; nút «Huỷ bỏ» là
        // viên thuốc riêng nằm dưới thẻ.
        rrect(33, 1641, 1012, 440, 37, 0x252525);
        fill(33, 1756, 1012, 2, 0x2f2f31);
        fill(33, 1954, 1012, 2, 0x3c3c3c);
        let small = trunc_px(&o.name, 57, 900);
        text_px(77, 1675, 57, 0xd9d9dc, &small);
        let big = trunc_px(&o.name, 75, 830);
        text_px_bold(71, 1784, 75, 0xffffff, &big);
        let sub = if o.is_image {
            if o.size >= 0 {
                format!("Ảnh — {} — {}", fmt_size_vn(o.size as u64), o.domain)
            } else {
                format!("Ảnh — {}", o.domain)
            }
        } else if o.size >= 0 {
            format!("{} — {}", fmt_size_vn(o.size as u64), o.domain)
        } else {
            o.domain.clone()
        };
        text_px(72, 1853, 57, 0xe8e8eb, &trunc_px(&sub, 57, 840));
        // Biểu tượng tờ tệp (cạnh tên) và mũi tên tải xuống (cạnh CTA).
        icon_doc_outline(956, 1816, 41, 53, 13, 0xf5f5f7);
        let cta = if o.is_image { "Lưu ảnh" } else { "Tải xuống ngay" };
        text_px(73, 1988, 70, 0xffffff, cta);
        icon_download_outline(976, 2024, 1.0, 0xf5f5f7);
        vgrad_rrect(33, 2096, 1012, 143, 46, 0x343436, 0x29292b);
        text_px_bold_c(540, 2138, 76, 0xb99ff6, "Huỷ bỏ");
    }

    fn draw_dl_card(&self) {
        let Some(ref c) = self.dl_card else {
            return;
        };
        if c.active {
            rrect(DL_CARD_X, DL_CARD_Y, DL_CARD_W, DL_CARD_H, DL_CARD_R, DL_CARD_BG);
            if c.total > 0 {
                let frac = (c.cur as f64 / c.total as f64).clamp(0.0, 1.0);
                let fw = ((DL_CARD_W as f64) * frac).round() as i32;
                if fw > 0 {
                    dl_card_fill(
                        DL_CARD_X,
                        DL_CARD_Y,
                        DL_CARD_W,
                        DL_CARD_H,
                        DL_CARD_R,
                        fw,
                        DL_CARD_PROG,
                    );
                }
            }
            icon_download_outline(110, 1875, 1.05, DL_CARD_INK);
            let nm = trunc_px(&c.name, 65, 720);
            text_px(161, 1820, 65, DL_CARD_INK, &nm);
            if c.total > 0 {
                let prog = format!("{} MB/{} MB", fmt_mb_vn(c.cur), fmt_mb_vn(c.total));
                text_px_bold(160, 1879, 54, DL_CARD_INK, &prog);
            }
            // Nút × nét mảnh.
            thick_seg(938, 1864, 960, 1886, 2.0, DL_CARD_INK);
            thick_seg(960, 1864, 938, 1886, 2.0, DL_CARD_INK);
        } else {
            rrect(DL_CARD_X, DL_DONE_Y, DL_CARD_W, DL_DONE_H, DL_CARD_R, DL_CARD_BG);
            // Dấu tích nét mảnh.
            thick_seg(93, 1878, 105, 1889, 2.0, DL_CARD_INK);
            thick_seg(105, 1889, 131, 1867, 2.0, DL_CARD_INK);
            let nm = trunc_px(&c.name, 65, 560);
            text_px(162, 1851, 65, DL_CARD_INK, &nm);
            // Nút «Tải xuống» viền tím, chữ tím đậm, nền trong suốt.
            rrect_outline(
                DL_DONE_PILL_X,
                DL_DONE_PILL_Y,
                DL_DONE_PILL_W,
                DL_DONE_PILL_H,
                DL_DONE_PILL_R,
                3,
                DL_DONE_PILL_BORDER,
            );
            text_px_r(979, 1845, 64, DL_DONE_PILL_INK, "Tải xuống");
        }
    }

    // Trang chủ thu nhỏ trong ảnh xem trước của thẻ (vùng x,y,w,h ≈ 465x496):
    // thẻ thông báo cập nhật (gradient dọc, nút ×, nút tím «Tìm hiểu thêm») ở
    // trên, lưới 8 lối tắt 4 cột x 2 hàng có favicon và tên bên dưới.
    fn draw_mini_home(&self, x: i32, y: i32, w: i32, h: i32) {
        fill(x, y, w, h, BG);
        let bx = x + 12;
        let bw = w - 24;
        // Thẻ thông báo cập nhật: nền gradient dọc, bo góc 24.
        vgrad_rrect(bx, y, bw, 176, 24, 0x3c3b41, 0x56545c);
        let tx = bx + 20;
        text_px(tx, y + 16, 24, 0xcfcdd6, "Chúng tôi đã cập nhật trình duyệt");
        text_px(tx, y + 38, 24, 0xcfcdd6, "Firefox để cung cấp các tính năng mới nhất");
        text_px(tx, y + 62, 24, 0xcfcdd6, "trong Firefox.");
        // Nút × đóng thông báo ở góc trên phải.
        icon(bx + bw - 33, y + 44, 44, 0xd9d7de, I_CLOSE);
        // Nút tím «Tìm hiểu thêm».
        let btw = bw - 36;
        rrect(tx, y + 104, btw, 52, 26, 0xb194ff);
        let btn = "Tìm hiểu thêm";
        let lw = textw(2, btn);
        text_bold(tx + (btw - lw) / 2, y + 115, 2, 0x1b1035, btn);
        // Lưới lối tắt 4 cột x 2 hàng.
        for i in 0..8 {
            let col = i % 4;
            let row = i / 4;
            let ccx = x + 62 + col * 114;
            let ty = y + 217 + row * 138;
            if i < 7 {
                let s = &SHORTCUTS[i as usize];
                rrect(ccx - 35, ty, 70, 70, 18, s.tile);
                blit_rgba(s.icon, 96, 96, ccx - 25, ty + 10, 50, 50);
                let name = trunc_px(s.name, 24, 112);
                text_px_c(ccx, ty + 75, 24, 0xe6e4ec, &name);
                if !s.sub.is_empty() {
                    let sub = trunc_px(s.sub, 24, 112);
                    text_px_c(ccx, ty + 99, 24, 0x8f8d96, &sub);
                }
            } else {
                rrect(ccx - 35, ty, 70, 70, 18, CARD);
                icon(ccx, ty + 35, 32, TEXT, I_ADD);
                let name = trunc_px("Thêm lối tắt", 24, 112);
                text_px_c(ccx, ty + 75, 24, 0xe6e4ec, &name);
            }
        }
    }

    fn draw_menu(&self) {
        rrect(24, 1236, 1032, 1100, 56, SHEET);
        fill(24, 1236 + 56, 1032, 2268 - (1236 + 56), SHEET);
        rrect(492, 1258, 96, 10, 5, 0x5a5860);
        rrect(48, 1292, 984, 196, 40, CARD);
        text_bold(88, 1314, 2, TEXT, "Đặt Firefox làm trình duyệt");
        text_bold(88, 1352, 2, TEXT, "mặc định của bạn");
        text(88, 1400, 2, DIM, "Chỉ mất vài giây. Có thể thay đổi bất");
        text(88, 1434, 2, DIM, "cứ lúc nào.");
        icon(992, 1322, 38, TEXT, I_CLOSE);
        blit_rgba(FF_LOGO, 128, 128, 866, 1362, 112, 112);
        rrect(48, 1506, 984, 176, 40, CARD);
        let items: [(u32, &str); 4] = [
            (I_STAR, "Dấu trang"),
            (I_HISTORY, "Lịch sử"),
            (I_DOWNLOAD, "Tải xuống"),
            (I_KEY, "Mật khẩu"),
        ];
        for (i, (cp, label)) in items.iter().enumerate() {
            let cx = 171 + i as i32 * 246;
            icon(cx, 1556, 44, TEXT, *cp);
            text_c(cx, 1588, 2, TEXT, label);
        }
        rrect(48, 1718, 984, 372, 40, CARD);
        text_bold(88, 1746, 2, TEXT, "Đăng nhập");
        text(88, 1790, 2, DIM, "Đồng bộ hóa dấu trang, mật khẩu, thẻ");
        text(88, 1826, 2, DIM, "và nhiều thứ khác");
        icon(986, 1776, 48, TEXT, I_ACCOUNT);
        fill(88, 1888, 904, 2, DIVIDER);
        text(88, 1930, 2, TEXT, "Cài đặt");
        icon(986, 1950, 46, TEXT, I_SETTINGS);
    }
}

struct Shortcut {
    name: &'static str,
    sub: &'static str,
    url: &'static str,
    icon: &'static [u8],
    tile: u32,
}

const SHORTCUTS: [Shortcut; 7] = [
    Shortcut {
        name: "Google",
        sub: "",
        url: "https://www.google.com",
        icon: FAV_GOOGLE,
        tile: 0xffffff,
    },
    Shortcut {
        name: "Skyscanner",
        sub: "Được tài trợ",
        url: "https://www.skyscanner.net",
        icon: FAV_SKYSCANNER,
        tile: 0x1f7ae0,
    },
    Shortcut {
        name: "Traveloka",
        sub: "Được tài trợ",
        url: "https://www.traveloka.com",
        icon: FAV_TRAVELOKA,
        tile: 0xffffff,
    },
    Shortcut {
        name: "Facebook",
        sub: "",
        url: "https://www.facebook.com",
        icon: FAV_FACEBOOK,
        tile: 0x1877f2,
    },
    Shortcut {
        name: "YouTube",
        sub: "",
        url: "https://www.youtube.com",
        icon: FAV_YOUTUBE,
        tile: 0x2b2a2f,
    },
    Shortcut {
        name: "Amazon",
        sub: "",
        url: "https://www.amazon.com",
        icon: FAV_AMAZON,
        tile: 0xffffff,
    },
    Shortcut {
        name: "Wikipedia",
        sub: "",
        url: "https://www.wikipedia.org",
        icon: FAV_WIKIPEDIA,
        tile: 0xffffff,
    },
];

fn utf8_next(b: &[u8]) -> (u32, usize) {
    if b.is_empty() {
        return (0, 0);
    }
    let c = b[0];
    if c >= 0xf0 && b.len() >= 4 {
        (
            (((c & 7) as u32) << 18)
                | (((b[1] & 0x3f) as u32) << 12)
                | (((b[2] & 0x3f) as u32) << 6)
                | ((b[3] & 0x3f) as u32),
            4,
        )
    } else if c >= 0xe0 && b.len() >= 3 {
        (
            (((c & 0xf) as u32) << 12)
                | (((b[1] & 0x3f) as u32) << 6)
                | ((b[2] & 0x3f) as u32),
            3,
        )
    } else if c >= 0xc0 && b.len() >= 2 {
        ((((c & 0x1f) as u32) << 6) | ((b[1] & 0x3f) as u32), 2)
    } else {
        (c as u32, 1)
    }
}

fn url_encode(s: &str) -> String {
    let mut out = String::new();
    for b in s.bytes() {
        let ok = b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_' | b'.' | b'~');
        if ok {
            out.push(b as char);
        } else if b == b' ' {
            out.push('+');
        } else {
            out.push_str(&format!("%{:02X}", b));
        }
    }
    out
}

fn normalize_input(s: &str) -> String {
    let t = s.trim();
    if t.is_empty() {
        return "about:blank".into();
    }
    let lower = t.to_ascii_lowercase();
    if lower.starts_with("http://")
        || lower.starts_with("https://")
        || lower.starts_with("file://")
        || lower.starts_with("about:")
        || lower.starts_with("chrome://")
    {
        return t.to_string();
    }
    if !t.contains(' ') && (t.contains('.') || lower == "localhost") {
        return format!("https://{}", t);
    }
    format!("https://www.google.com/search?q={}", url_encode(t))
}

fn draw_status_and_bottom() {
    unsafe {
        ffx_draw_status();
        ffx_draw_bottom();
    }
}

#[no_mangle]
pub extern "C" fn firefox_ui_main(argc: c_int, argv: *const *const c_char) -> c_int {
    let stopfile = if argc > 1 && !argv.is_null() {
        unsafe { CStr::from_ptr(*argv.add(1)) }
            .to_string_lossy()
            .into_owned()
    } else {
        "/opt/state/novabrowser-gecko/run.stop".into()
    };
    let logfile = if argc > 2 && !argv.is_null() {
        unsafe { CStr::from_ptr(*argv.add(2)) }
            .to_string_lossy()
            .into_owned()
    } else {
        String::new()
    };

    unsafe {
        nvx_init(SW, SH);
        let pix = nvx_pixels();
        ffx_set_pix(pix);
        if ffx_open() == 0 {
            return 1;
        }
        ffx_create(0, 0, 0, SW, STATUS_H, cstr("firefox-statusbar").as_ptr(), 0);
        ffx_create(
            1,
            0,
            SH - SAFE_BOTTOM,
            SW,
            SAFE_BOTTOM,
            cstr("firefox-home-indicator").as_ptr(),
            0,
        );
        ffx_create(
            2,
            0,
            TOP_Y,
            SW,
            SH - STATUS_H - SAFE_BOTTOM,
            cstr("firefox-ui").as_ptr(),
            1,
        );
        ffx_create(3, 0, TOP_Y, SW, TOP_H, cstr("firefox-topbar").as_ptr(), 1);
        ffx_create(
            4,
            0,
            BROWSER_BOT_Y,
            SW,
            BOT_H,
            cstr("firefox-bottombar").as_ptr(),
            1,
        );
        let mut kg = KbGeo::default();
        kb_layout(0, SAFE_BOTTOM, 1, &mut kg);
        ffx_create(5, 0, kg.y, SW, kg.h, cstr("firefox-keyboard").as_ptr(), 1);
        let mut hx = 0;
        let mut hy = 0;
        let mut hw = 0;
        let mut hh = 0;
        unsafe { nvx_volume_hud_bounds(0, &mut hx, &mut hy, &mut hw, &mut hh) };
        ffx_create(
            6,
            hx,
            hy,
            hw,
            hh,
            cstr("nova-volume-hud").as_ptr(),
            0,
        );
        unsafe { ffx_shape_hud(6, 0) };
                ffx_create(
                    7,
                    0,
                    DL_CARD_Y,
                    SW,
                    DL_CARD_H,
                    cstr("firefox-dlcard").as_ptr(),
                    1,
                );
                ffx_create(
                    8,
                    0,
                    0,
                    596,
                    96,
                    cstr("firefox-selection-toolbar").as_ptr(),
                    1,
                );
                ffx_create(
                    9,
                    0,
                    0,
                    48,
                    72,
                    cstr("firefox-selection-start").as_ptr(),
                    0,
                );
                ffx_create(
                    10,
                    0,
                    0,
                    48,
                    72,
                    cstr("firefox-selection-end").as_ptr(),
                    0,
                );
                ffx_shape_round(8, 24);
                ffx_shape_round(9, 22);
                ffx_shape_round(10, 22);
                ffx_map(0);
                ffx_map(1);
    }

    let mut app = App::new(&stopfile, &logfile);
    app.clear_download_badge();
    app.init_downloads(now_ms());
    app.log(&format!(
        "start {}x{} status={} bottom={} vi={}",
        SW,
        SH,
        STATUS_H,
        SAFE_BOTTOM,
        if app.kb_vi { 1 } else { 0 }
    ));
    draw_status_and_bottom();
    app.sync_windows();
    app.draw_all();

    loop {
        if !app.stopfile.is_empty() && std::path::Path::new(&app.stopfile).exists() {
            break;
        }
        let mut ev = FfxEv {
            typ: 0,
            which: -1,
            x: 0,
            y: 0,
            op: 0,
        };
        let got = unsafe { ffx_poll(&mut ev, 60) };
        if got != 0 {
            match ev.typ {
                1 => {
                    app.tap(ev.which, ev.x, ev.y);
                }
                2 => {
                    app.handle_invoker(ev.op);
                }
                3 => {
                    if ev.which == 0 {
                        unsafe { ffx_draw_status() };
                    } else if ev.which == 1 {
                        unsafe { ffx_draw_bottom() };
                    } else if ev.which == 6 {
                        if app.volume_visible {
                            app.draw_volume_hud();
                        }
                    } else {
                        app.dirty = true;
                    }
                }
                4 => {
                    app.sync_windows();
                    if app.scr == Screen::Browser {
                        app.raise_browser_windows();
                    }
                    app.dirty = true;
                }
                5 => {
                    if ev.x > 0 {
                        app.volume_until = now_ms() + 1600;
                        app.volume_visible = true;
                        unsafe {
                            ffx_map(6);
                            ffx_raise(6);
                        }
                        app.draw_volume_hud();
                    }
                }
                6 => {
                    app.selection_touch(ev.op, ev.x, ev.y);
                }
                _ => {}
            }
        }
        let t = now_ms();
        app.volume_hud_tick(t);
        app.download_tick(t);
        app.dl_tick(t);
        if app.mar.is_none() {
            app.ensure_mar();
        }
        if app.mar.is_some() && app.nav_pending.is_some() {
            app.flush_nav();
        }
        if app.mar.is_some() && t.wrapping_sub(app.last_poll) >= 260 {
            app.last_poll = t;
            app.poll_mar();
        }
        if t.wrapping_sub(app.dbg_t) >= 400 {
            app.dbg_t = t;
            app.debug_channel();
        }
        if app.page_input || app.edit_mode {
            if t.wrapping_sub(app.voice_t) >= 400 {
                app.voice_t = t;
                let mut buf = [0 as c_char; 512];
                let st = unsafe { ffx_voice_poll(buf.as_mut_ptr(), 512) };
                if st == 3 {
                    let s = unsafe { CStr::from_ptr(buf.as_ptr()) }
                        .to_string_lossy()
                        .into_owned();
                    if !s.is_empty() {
                        let old = app.kbuf[..app.klen].to_vec();
                        let ktl_ptr = &mut app.ktl as *mut KbTelex;
                        unsafe { kb_telex_end(ktl_ptr) };
                        app.buf_push_str(&s);
                        if app.page_input {
                            app.inject_diff(&old);
                        }
                        app.log(&format!("voice text=[{}]", s));
                        app.dirty = true;
                    }
                }
            }
        }
        // Vẽ lại thanh trạng thái mỗi giây để đồng hồ nhảy đúng phút như
        // thanh mặc định của OS (trước đây 5 giây -> hiển thị trễ).
        if t.wrapping_sub(app.last_status) >= 1000 {
            app.last_status = t;
            unsafe { ffx_draw_status() };
        }
        if !app.kmsg.is_empty() && t >= app.kmsg_until {
            app.kmsg.clear();
            app.dirty = true;
        }
        if app.dirty {
            app.draw_all();
        }
    }
    app.log("stop");
    0
}
