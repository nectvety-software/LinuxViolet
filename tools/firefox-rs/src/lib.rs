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

use std::ffi::{CStr, CString};
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::os::raw::{c_char, c_int, c_uint, c_void};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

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
    fn ffx_put(which: c_int);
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
const I_CHECK: u32 = 0xe5ca;
const I_CLOSE: u32 = 0xe5cd;
const I_STAR: u32 = 0xe838;
const I_HISTORY: u32 = 0xe889;
const I_DOWNLOAD: u32 = 0xe2c4;
const I_KEY: u32 = 0xe0da;
const I_SETTINGS: u32 = 0xe8b8;
const I_ACCOUNT: u32 = 0xe853;
const I_TRASH: u32 = 0xe872;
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

fn rrect_outline_gradient(
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    r: i32,
    t: i32,
    c1: u32,
    c2: u32,
) {
    let pix = unsafe { nvx_pixels() };
    if pix.is_null() {
        return;
    }
    let r1 = (c1 >> 16) & 0xff;
    let g1 = (c1 >> 8) & 0xff;
    let b1 = c1 & 0xff;
    let r2 = (c2 >> 16) & 0xff;
    let g2 = (c2 >> 8) & 0xff;
    let b2 = c2 & 0xff;
    for py in y..y + h {
        if py < 0 || py >= SH {
            continue;
        }
        for px in x..x + w {
            if px < 0 || px >= SW {
                continue;
            }
            let outer = in_rrect(px, py, x, y, w, h, r);
            let inner = in_rrect(px, py, x + t, y + t, w - 2 * t, h - 2 * t, (r - t).max(0));
            if outer && !inner {
                let k = ((px - x) as u32 * 1000 / w.max(1) as u32) as u32;
                let rr = (r1 * (1000 - k) + r2 * k) / 1000;
                let gg = (g1 * (1000 - k) + g2 * k) / 1000;
                let bb = (b1 * (1000 - k) + b2 * k) / 1000;
                unsafe {
                    *pix.add((py * SW + px) as usize) = (rr << 16) | (gg << 8) | bb;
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

fn is_home_url(url: &str) -> bool {
    let u = url.trim();
    u.is_empty() || u == "about:blank" || u == "about:newtab" || u == "about:home"
}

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
        let params = format!(
            "{{\"script\":{},\"args\":[],\"scriptTimeout\":5000}}",
            json_str(script)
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

const LIST_Y0: i32 = TOP_Y + TOP_H + 24;
const LIST_ROW_H: i32 = 136;
const LIST_MAX_ROWS: usize = 14;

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
    ff_seen: bool,
    log_path: String,
    stopfile: String,
    preview: Vec<u32>,
    preview_w: i32,
    preview_h: i32,
    preview_ok: bool,
    menu_page: bool,
    pending_until: u64,
    voice_t: u64,
    list_kind: u8,
    list_title: String,
    list_items: Vec<Tab>,
    list_from: Screen,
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
            ff_seen: false,
            log_path: logfile.to_string(),
            stopfile: stopfile.to_string(),
            preview: Vec::new(),
            preview_w: 0,
            preview_h: 0,
            preview_ok: false,
            menu_page: false,
            pending_until: 0,
            voice_t: 0,
            list_kind: 0,
            list_title: String::new(),
            list_items: Vec::new(),
            list_from: Screen::Home,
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
            }
        } else {
            unsafe {
                ffx_unmap(3);
                ffx_unmap(4);
                ffx_map(2);
                ffx_raise(2);
                ffx_firefox_fit(0, TOP_Y + TOP_H, SW, BROWSER_BOT_Y - (TOP_Y + TOP_H));
            }
        }
        unsafe {
            if self.kbd_visible {
                ffx_map(5);
                ffx_raise(5);
            } else {
                ffx_unmap(5);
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
                        && now_ms() > self.pending_until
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

    fn open_url(&mut self, url: &str) {
        let u = url.to_string();
        self.edit_mode = false;
        self.page_input = false;
        self.hide_kbd();
        self.scr = Screen::Browser;
        self.pending_until = now_ms() + 2500;
        self.url = u.clone();
        self.title = String::new();
        self.can_back = false;
        self.can_fwd = false;
        self.ensure_mar();
        let ok = if let Some(ref mut m) = self.mar {
            m.navigate(&u)
        } else {
            false
        };
        self.log(&format!("navigate [{}] ok={}", u, ok));
        self.sync_windows();
        self.last_poll = 0;
        self.dirty = true;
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
            // Giữ đúng tỉ lệ cửa sổ Firefox 1080x1812 (0,596) trong thẻ 464x504.
            let w = 300;
            let h = 504;
            let mut buf = vec![0u32; (w * h) as usize];
            let ok = unsafe { ffx_capture(buf.as_mut_ptr(), w, h) } != 0;
            if ok {
                self.preview = buf;
                self.preview_w = w;
                self.preview_h = h;
                self.preview_ok = true;
            } else {
                self.preview_ok = false;
            }
        } else {
            self.preview_ok = false;
        }
        self.log(&format!("open tabs from={:?} n={} preview={}", from, self.tabs.len(), self.preview_ok));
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
        self.log(&format!("new tab from={:?} n={}", self.scr, self.tabs.len()));
        self.ensure_mar();
        if let Some(ref mut m) = self.mar {
            m.new_tab();
        }
        self.url = "about:blank".into();
        self.title = "Trang chủ".into();
        self.pending_until = now_ms() + 1500;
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
        } else {
            if let Some(ref mut m) = self.mar {
                m.navigate("about:blank");
            }
            self.url = "about:blank".into();
            self.title = "Trang chủ".into();
        }
        self.last_poll = 0;
        self.dirty = true;
    }

    fn go_home(&mut self) {
        self.log("go home");
        self.scr = Screen::Home;
        self.edit_mode = false;
        self.page_input = false;
        self.hide_kbd();
        self.sync_windows();
        self.dirty = true;
    }

    // ---- event handling ----

    fn tap(&mut self, which: i32, x: i32, y: i32) {
        let ax = x;
        let ay = match which {
            2 => y + TOP_Y,
            3 => y + TOP_Y,
            4 => y + BROWSER_BOT_Y,
            5 => y + KB_Y,
            _ => y,
        };
        if which == 5 && self.kbd_visible {
            self.kbd_tap(ax, ay);
            return;
        }
        match self.scr {
            Screen::Home => self.tap_home(ax, ay),
            Screen::Browser => self.tap_browser(ax, ay, which),
            Screen::Menu => self.tap_menu(ax, ay),
            Screen::Settings => self.tap_settings(ax, ay),
            Screen::Tabs => self.tap_tabs(ax, ay),
            Screen::List => self.tap_list(ax, ay),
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
                2 => self.open_url("about:downloads"),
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

    fn tap_tabs(&mut self, ax: i32, ay: i32) {
        if ax >= 24 && ax <= 504 && ay >= 210 && ay <= 730 {
            if is_home_url(&self.url) {
                self.go_home();
            } else {
                self.scr = Screen::Browser;
                self.sync_windows();
            }
            return;
        }
        if ay >= 1928 && ay <= 2032 {
            if ax >= 430 && ax <= 650 {
                return;
            }
            self.toast("Chỉ hỗ trợ thẻ thường");
            return;
        }
        if ay >= 2100 && ay <= 2240 {
            if ax < 300 {
                self.close_current_tab();
                if self.tabs.len() <= 1 {
                    self.scr = Screen::Home;
                    self.sync_windows();
                }
            } else if ax < 760 {
                self.new_tab();
            } else if is_home_url(&self.url) {
                self.go_home();
            } else {
                self.scr = Screen::Browser;
                self.sync_windows();
            }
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
            Screen::Browser => {
                self.draw_browser_top();
                unsafe { ffx_put(3) };
                if !self.kbd_visible {
                    self.draw_browser_bottom();
                    unsafe { ffx_put(4) };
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
        self.dirty = false;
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
        let (cx, cy, cw, ch) = (24, 210, 480, 520);
        rrect_outline_gradient(cx, cy, cw, ch, 32, 6, 0xe88ab4, 0xb69df8);
        rrect(cx + 6, cy + 6, cw - 12, ch - 12, 26, BG);
        if is_home_url(&self.url) {
            self.draw_mini_home(cx + 8, cy + 8, cw - 16, ch - 16);
        } else if self.preview_ok && !self.preview.is_empty() {
            let pw = self.preview_w.max(1);
            let ph = self.preview_h.max(1);
            let iw = cw - 16;
            let ih = ch - 16;
            let (dw, dh) = if pw * ih > ph * iw {
                (iw, (ph * iw / pw).max(1))
            } else {
                ((pw * ih / ph).max(1), ih)
            };
            let dx = cx + 8 + (iw - dw) / 2;
            let dy = cy + 8 + (ih - dh) / 2;
            fill(cx + 8, cy + 8, iw, ih, BG);
            blit_u32(&self.preview, pw, ph, dx, dy, dw, dh);
        } else {
            fill(cx + 8, cy + 8, cw - 16, ch - 16, 0x2a2930);
            let d = domain_of(&self.url);
            text_c(cx + cw / 2, cy + ch / 2 - 20, 2, DIM, &trunc(&d, 2, 420));
        }
        blit_rgba(FF_LOGO, 128, 128, 52, 752, 48, 48);
        let label = if is_home_url(&self.url) {
            "Trang chủ".to_string()
        } else if self.title.is_empty() {
            domain_of(&self.url)
        } else {
            self.title.clone()
        };
        text(118, 764, 2, TEXT, &trunc(&label, 2, 880));
        rrect(24, 1928, 1032, 104, 52, 0x1b1a1f);
        rrect_outline(24, 1928, 1032, 104, 52, 2, DIVIDER);
        rrect(478, 1938, 124, 84, 42, 0x3a3942);
        text_c(318, 1962, 2, DIM, "Riêng tư");
        text_c(540, 1962, 2, TEXT, "Thẻ");
        text_c(762, 1962, 2, DIM, "Đồng bộ hóa");
        let by = 2168;
        rrect(100 - 54, by - 54, 108, 108, 54, CARD2);
        icon(100, by, 44, TEXT, I_TRASH);
        rrect(540 - 54, by - 54, 108, 108, 54, CARD2);
        icon(540, by, 52, TEXT, I_ADD);
        rrect(980 - 54, by - 54, 108, 108, 54, 0xb69df8);
        icon(980, by, 48, 0x1c1b1f, I_CHECK);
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

    fn draw_mini_home(&self, x: i32, y: i32, w: i32, h: i32) {
        fill(x, y, w, h, BG);
        blit_rgba(FF_LOGO, 128, 128, x + w / 2 - 20, y + 34, 40, 40);
        text_bold_c(x + w / 2 + 26, y + 44, 1, TEXT, "Firefox");
        let tiles = [
            0xffffff, 0x1f7ae0, 0xffffff, 0x1877f2, 0x2b2a2f, 0xffffff, 0xffffff, 0x2e2d33,
        ];
        for i in 0..8 {
            let col = i % 4;
            let row = i / 4;
            let tx = x + 30 + col * 104;
            let ty = y + 128 + row * 104;
            rrect(tx, ty, 76, 76, 18, tiles[i as usize]);
            if i == 7 {
                icon(tx + 38, ty + 38, 34, TEXT, I_ADD);
            }
        }
        rrect(x + w / 2 - 96, y + 372, 192, 38, 19, CARD);
        icon(x + w / 2 - 64, y + 391, 22, ACCENT, I_SHIELD);
        text_c(x + w / 2 + 16, y + 381, 1, TEXT, "Theo dõi: 1");
        rrect(x + 24, h + y - 70, w - 48, 46, 23, CARD2);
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
        ffx_map(0);
        ffx_map(1);
    }

    let mut app = App::new(&stopfile, &logfile);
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
                    } else {
                        app.dirty = true;
                    }
                }
                4 => {
                    app.sync_windows();
                    if app.scr == Screen::Browser {
                        unsafe {
                            if app.kbd_visible {
                                ffx_raise(5);
                            } else {
                                ffx_raise(3);
                                ffx_raise(4);
                            }
                        }
                    }
                    app.dirty = true;
                }
                _ => {}
            }
        }
        let t = now_ms();
        if app.mar.is_none() {
            app.ensure_mar();
        }
        if app.mar.is_some() && t.wrapping_sub(app.last_poll) >= 260 {
            app.last_poll = t;
            app.poll_mar();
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
        if t.wrapping_sub(app.last_status) >= 5000 {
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
