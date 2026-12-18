//! Drawing and hit-testing for every Nova Browser screen.

use browser_core as core;
use browser_download::DownloadState;
use browser_ui as ui;

use crate::app::{self, App, KbTarget, Overlay};

#[derive(Clone, Copy, PartialEq)]
pub enum Action {
    None,
    Stop,
    Reload,
    Back,
    Forward,
    EditOmnibox,
    Tabs,
    Menu,
    Shortcut(usize),
    RecentOpen(usize),
    TabActivate(usize),
    TabClose(usize),
    NewTab,
    CloseOverlay,
    MenuReload,
    MenuBookmark,
    MenuBookmarks,
    MenuHistory,
    MenuSettings,
    MenuDesktop,
    MenuCloseTab,
    MenuHome,
    BmOpen(usize),
    BmDel(usize),
    HistOpen(usize),
    HistDel(usize),
    HistClear,
    CacheClear,
    CookiesClear,
    SetEngine,
    SetTheme,
    SetSuggest,
    About,
    RestartEngine,
    Kb(ui::KbKey),
    KbTool(i32),
    KbClip(i32),
    CtxNewTab,
    CtxSaveImage,
    CtxCopyImage,
    CtxCopy,
    CtxPaste,
    CtxShare,
    CtxSearch,
    CtxReload,
    CtxBookmark,
    MenuDownloads,
    DlDel(usize),
    DlOpen(usize),
    DlCancel(usize),
    DlClear,
    SetDlDir,
    EditClear,
    EditGo,
    Suggestion(usize),
    YtBack,
    YtHome,
    YtReload,
    InstallClose,
    InstallRetry,
}

fn pal(app: &App) -> ui::Palette {
    app.pal()
}

/* Material Icons codepoints (fonts.google.com/icons). */
const MI_SEARCH: u32 = 0xE8B6;
const MI_MIC: u32 = 0xE029;
const MI_QR: u32 = 0xF206;
const MI_SETTINGS: u32 = 0xE8B8;
const MI_ACCOUNT: u32 = 0xE853;
const MI_PREMIUM: u32 = 0xE7EF;
const MI_TAB: u32 = 0xE8D8;
const MI_MENU: u32 = 0xE5D2;
const MI_MORE: u32 = 0xE5D4;
const MI_BACK: u32 = 0xE5C4;
const MI_FORWARD: u32 = 0xE5C8;
const MI_CLOSE: u32 = 0xE5CD;
const MI_ADD: u32 = 0xE145;
const MI_FOLDER: u32 = 0xE2C7;
const MI_HISTORY: u32 = 0xE889;
const MI_DELETE: u32 = 0xE872;
const MI_DOWNLOAD: u32 = 0xE171;
const MI_STAR_BORDER: u32 = 0xE83A;
const MI_HOME: u32 = 0xE88A;
const MI_REFRESH: u32 = 0xE5D5;
const MI_DESKTOP: u32 = 0xE30A;
const MI_BOOKMARKS: u32 = 0xE98B;
const MI_PUBLIC: u32 = 0xE80B;
const MI_TUNE: u32 = 0xE429;
const MI_CHEVRON: u32 = 0xE5CC;
const MI_INFO: u32 = 0xE88E;
const MI_CHECK: u32 = 0xE5CA;

fn icon(cx: i32, cy: i32, size: i32, cp: u32, col: u32) {
    ui::icon(cx, cy, size, cp, col);
}

// ---------------- chrome ----------------

fn toolbar_top() -> i32 {
    ui::h() - app::toolbar_h()
}

fn chrome_slot(i: i32) -> i32 {
    (ui::w() / 5) * i + (ui::w() / 5) / 2
}
fn chrome_search_rect() -> (i32, i32, i32, i32) {
    let bw = ui::dp(112);
    let bh = ui::dp(44);
    (
        chrome_slot(2) - bw / 2,
        toolbar_top() + (app::toolbar_h() - bh) / 2,
        bw,
        bh,
    )
}

fn ntp_pad() -> i32 {
    ui::dp(16)
}
fn ntp_top_y() -> i32 {
    ui::status_h() + ui::dp(10)
}
fn ntp_hero() -> (i32, i32, i32, i32) {
    let pad = ntp_pad();
    (
        pad,
        ui::status_h() + ui::dp(62),
        ui::w() - 2 * pad,
        ui::dp(180),
    )
}
fn ntp_search() -> (i32, i32, i32, i32) {
    let pad = ntp_pad();
    let (_, hy, _, hh) = ntp_hero();
    (pad, hy + hh + ui::dp(14), ui::w() - 2 * pad, ui::dp(52))
}
fn ntp_shortcut(i: usize) -> (i32, i32, i32, i32) {
    let pad = ntp_pad();
    let gap = ui::dp(8);
    let cols = 4;
    let cw = (ui::w() - 2 * pad - (cols - 1) * gap) / cols;
    let (_, sy, _, sh) = ntp_search();
    let gy = sy + sh + ui::dp(18);
    let col = i as i32 % cols;
    let row = i as i32 / cols;
    (
        pad + col * (cw + gap),
        gy + row * ui::dp(94),
        cw,
        ui::dp(90),
    )
}
fn ntp_recent() -> (i32, i32, i32, i32) {
    let pad = ntp_pad();
    let gy = ntp_shortcut(4).1 + ui::dp(94);
    (pad, gy, ui::w() - 2 * pad, ui::dp(66))
}
fn ntp_toolbar_top() -> i32 {
    ui::h() - ui::dp(60)
}

fn draw_chrome_logo(cx: i32, cy: i32, r: i32) {
    ui::disc(cx, cy, r, 0xffffff);
    let rr = r * 72 / 100;
    let t = r * 55 / 100;
    ui::arc_deg(cx, cy, rr, -150.0, -30.0, t, 0xea4335);
    ui::arc_deg(cx, cy, rr, -30.0, 90.0, t, 0xfbbc05);
    ui::arc_deg(cx, cy, rr, 90.0, 210.0, t, 0x34a853);
    ui::disc(cx, cy, r * 42 / 100, 0x4285f4);
    let sep = (r / 12).max(2);
    for angle in [-30.0f32, 90.0, 210.0] {
        let a = angle.to_radians();
        let inner = r * 42 / 100;
        ui::line(
            cx + (inner as f32 * a.cos()) as i32,
            cy + (inner as f32 * a.sin()) as i32,
            cx + (r as f32 * a.cos()) as i32,
            cy + (r as f32 * a.sin()) as i32,
            sep,
            0xffffff,
        );
    }
}

pub fn draw_chrome(app: &App) {
    let w = ui::w();
    let sy = toolbar_top();
    let th = app::toolbar_h();
    ui::fill(0, sy, w, th, 0x1B1B1D);
    ui::fill(0, sy, w, 1, 0x2E2E31);
    let cy = sy + th / 2;
    icon(chrome_slot(0), cy, ui::dp(22), MI_BACK, 0xF0F0F2);
    icon(chrome_slot(1), cy, ui::dp(22), MI_FORWARD, 0xF0F0F2);
    let (sx, sy2, sw, sh) = chrome_search_rect();
    ui::rrect(sx, sy2, sw, sh, sh / 2, 0x2B2B2E);
    icon(chrome_slot(2), cy, ui::dp(22), MI_SEARCH, 0xF0F0F2);
    let tw = ui::dp(42);
    let tx = chrome_slot(3) - tw / 2;
    let ty = cy - tw / 2;
    ui::rrect_out(tx, ty, tw, tw, ui::dp(10), 2, 0xE7E7EA);
    let n = app.tabs.len().max(1).to_string();
    let nw = ui::textw(1, &n);
    ui::text(
        tx + (tw - nw) / 2,
        ty + (tw - ui::text_h(1)) / 2,
        1,
        0xFFFFFF,
        &n,
    );
    icon(chrome_slot(4), cy, ui::dp(24), MI_MENU, 0xF0F0F2);
}

/// Chromeless YouTube app bar: the page keeps the whole 1080x2100 content
/// area and this strip fills the space the browser toolbar would have used.
pub fn draw_youtube_bar(_app: &App) {
    // Local-video app mode: the page owns the whole content area,
    // including where this strip would be.
    if app::video_mode() {
        return;
    }
    let w = ui::w();
    let h = ui::h();
    let th = app::toolbar_h();
    let y = h - th;
    ui::fill(0, y, w, th, 0xFF0F0F0F);
    ui::fill(0, y, w, ui::dp(3), 0xFFFF0000);
    let ink = 0xFFF1F1F1;
    let s = ui::dp(26);
    let cy = y + (th - s) / 2;
    let one = w / 3;
    ui::icons::draw("back", one / 2 - s / 2, cy, s, ink);
    ui::icons::draw("home", one + one / 2 - s / 2, cy, s, ink);
    ui::icons::draw("reload", 2 * one + one / 2 - s / 2, cy, s, ink);
}

// ---------------- new tab page ----------------

pub fn draw_ntp(app: &App) {
    let w = ui::w();
    let h = ui::h();
    // Warm Vivaldi-style start page: orange gradient, hero, speed dials.
    let top = 0xFF7A3D;
    let bot = 0xD93616;
    for y in 0..h {
        ui::fill(0, y, w, 1, ui::mix(top, bot, y * 255 / (h - 1).max(1)));
    }
    ui::fill(0, 0, w, ui::status_h() + ui::dp(44), 0x8E2614);

    // top account row
    let ty = ntp_top_y();
    let th = ui::dp(36);
    ui::rrect(ntp_pad(), ty, ui::dp(74), th, th / 2, 0x4A1B12);
    icon(
        ntp_pad() + ui::dp(20),
        ty + th / 2,
        ui::dp(18),
        MI_PREMIUM,
        0xFFD45A,
    );
    ui::text(
        ntp_pad() + ui::dp(38),
        ty + (th - ui::text_h(1)) / 2,
        1,
        0xFFF4E4,
        "0",
    );
    let av = ui::dp(19);
    ui::disc(w - ntp_pad() - av, ty + th / 2, av, 0xD8D8D8);
    icon(
        w - ntp_pad() - av,
        ty + th / 2,
        ui::dp(24),
        MI_ACCOUNT,
        0x555555,
    );
    icon(
        w - ntp_pad() - ui::dp(62),
        ty + th / 2,
        ui::dp(20),
        MI_SETTINGS,
        0xFFF4E4,
    );
    icon(
        w - ntp_pad() - ui::dp(104),
        ty + th / 2,
        ui::dp(20),
        MI_TAB,
        0xFFF4E4,
    );

    // hero banner (abstract, no remote promotional artwork)
    let (hx, hy, hw, hh) = ntp_hero();
    ui::rrect(hx, hy, hw, hh, ui::dp(20), 0xE23A2E);
    ui::disc(hx + hw - ui::dp(120), hy + ui::dp(70), ui::dp(70), 0xF7A03B);
    ui::disc(
        hx + hw - ui::dp(50),
        hy + hh - ui::dp(40),
        ui::dp(40),
        0xD92B23,
    );
    ui::text(hx + ui::dp(22), hy + ui::dp(26), 5, 0xFFFFFF, "NOVA");
    ui::text(hx + ui::dp(24), hy + ui::dp(98), 3, 0xFFD45A, "WEB");
    ui::text(
        hx + ui::dp(24),
        hy + ui::dp(134),
        2,
        0xFFF1E6,
        "Khám phá web không giới hạn",
    );
    ui::rrect(
        hx + hw - ui::dp(154),
        hy + ui::dp(22),
        ui::dp(132),
        ui::dp(34),
        ui::dp(17),
        0xFFD45A,
    );
    let badge = "TÌM NHANH";
    let bw = ui::textw(1, badge);
    ui::text(
        hx + hw - ui::dp(154) + (ui::dp(132) - bw) / 2,
        hy + ui::dp(22) + (ui::dp(34) - ui::text_h(1)) / 2,
        1,
        0x7A260D,
        badge,
    );

    // search
    let (sx, sy, sw, sh) = ntp_search();
    ui::rrect(sx, sy, sw, sh, sh / 2, 0x5A241B);
    icon(sx + ui::dp(24), sy + sh / 2, ui::dp(20), MI_MIC, 0xFFE9DE);
    let hint = "Tìm kiếm hoặc gõ URL";
    let hw2 = ui::textw(2, hint);
    ui::text(
        sx + (sw - hw2) / 2,
        sy + (sh - ui::text_h(2)) / 2,
        2,
        0xFFD8C9,
        hint,
    );
    icon(
        sx + sw - ui::dp(26),
        sy + sh / 2,
        ui::dp(20),
        MI_QR,
        0xFFE9DE,
    );

    // speed dial: seven shortcuts plus an add tile
    let count = app.store.shortcuts.len().min(7);
    for (i, sc) in app.store.shortcuts.iter().take(count).enumerate() {
        let (x, y, cw, _) = ntp_shortcut(i);
        let d = ui::dp(54);
        let cxx = x + cw / 2;
        ui::rrect(
            cxx - d / 2,
            y + ui::dp(28) - d / 2,
            d,
            d,
            ui::dp(16),
            0xF2F2F2,
        );
        ui::rrect(
            cxx - d / 2 + ui::dp(5),
            y + ui::dp(28) - d / 2 + ui::dp(5),
            d - ui::dp(10),
            d - ui::dp(10),
            ui::dp(10),
            sc.color,
        );
        let letter: String = sc.title.chars().next().unwrap_or('?').to_string();
        let lw = ui::textw(3, &letter);
        ui::text(
            cxx - lw / 2,
            y + ui::dp(28) - ui::dp(24),
            3,
            0xFFFFFF,
            &letter,
        );
        let label = ui::truncate(2, &sc.title, cw - ui::dp(2));
        let tw = ui::textw(2, &label);
        ui::text(x + (cw - tw) / 2, y + ui::dp(64), 2, 0xFFFFFF, &label);
    }
    if count < 8 {
        let (x, y, cw, _) = ntp_shortcut(count.min(7));
        let d = ui::dp(54);
        let cxx = x + cw / 2;
        ui::rrect(
            cxx - d / 2,
            y + ui::dp(28) - d / 2,
            d,
            d,
            ui::dp(16),
            0x8F2C17,
        );
        icon(cxx, y + ui::dp(28), ui::dp(24), MI_ADD, 0xFFFFFF);
        let tw = ui::textw(2, "Thêm");
        ui::text(x + (cw - tw) / 2, y + ui::dp(64), 2, 0xFFFFFF, "Thêm");
    }

    // last visit
    let (rx, ry, rw, rh) = ntp_recent();
    ui::rrect(rx, ry, rw, rh, ui::dp(16), 0x7C2718);
    icon(
        rx + ui::dp(24),
        ry + rh / 2,
        ui::dp(22),
        MI_HISTORY,
        0xFFE9DE,
    );
    let last = app.store.history.last();
    if let Some(e) = last {
        let title = if e.title.is_empty() { &e.url } else { &e.title };
        ui::text(
            rx + ui::dp(52),
            ry + ui::dp(10),
            2,
            0xFFFFFF,
            &ui::truncate(2, title, rw - ui::dp(92)),
        );
        ui::text(
            rx + ui::dp(52),
            ry + ui::dp(36),
            1,
            0xFFCDB8,
            &ui::truncate(1, &e.url, rw - ui::dp(92)),
        );
    } else {
        ui::text(
            rx + ui::dp(52),
            ry + (rh - ui::text_h(2)) / 2,
            2,
            0xFFFFFF,
            "Lần duyệt web trước",
        );
    }
    icon(
        rx + rw - ui::dp(22),
        ry + rh / 2,
        ui::dp(20),
        MI_CHEVRON,
        0xFFE9DE,
    );

    // news toggle / feedback line above the toolbar
    let ny = ntp_toolbar_top() - ui::dp(34);
    let news = "Tin tức · Đang ẩn";
    let nw2 = ui::textw(1, news);
    ui::text((w - nw2) / 2, ny, 1, 0xFFD8C9, news);
    icon(
        (w + nw2) / 2 + ui::dp(14),
        ny + ui::text_h(1) / 2,
        ui::dp(14),
        MI_TUNE,
        0xFFD8C9,
    );

    // bottom toolbar
    let by = ntp_toolbar_top();
    let bh = ui::dp(60);
    ui::fill(0, by, w, bh, 0x1B1B1D);
    ui::fill(0, by, w, 1, 0x2E2E31);
    let cy = by + bh / 2;
    icon(w / 10, cy, ui::dp(22), MI_BACK, 0x77777B);
    icon(w * 3 / 10, cy, ui::dp(22), MI_FORWARD, 0x77777B);
    ui::disc(w / 2, cy, ui::dp(24), 0x2B2B2E);
    icon(w / 2, cy, ui::dp(24), MI_SEARCH, 0xFFFFFF);
    let tw = ui::dp(42);
    let tx = w * 7 / 10 - tw / 2;
    let ty2 = cy - tw / 2;
    ui::rrect_out(tx, ty2, tw, tw, ui::dp(10), 2, 0xE7E7EA);
    let n = app.tabs.len().max(1).to_string();
    let nw = ui::textw(1, &n);
    ui::text(
        tx + (tw - nw) / 2,
        ty2 + (tw - ui::text_h(1)) / 2,
        1,
        0xFFFFFF,
        &n,
    );
    icon(w * 9 / 10, cy, ui::dp(24), MI_MENU, 0xFFFFFF);
}

// ---------------- page ----------------

pub fn draw_page(app: &App) {
    let p = pal(app);
    // Fullscreen: the page (video) owns the whole panel — no toolbar, no
    // status, no loading bar. Frames whose aspect does not match the
    // emulated viewport (the brief 800x600 surface switch on entry) draw
    // as black instead of a stretched smear until the metrics reapply.
    if app.is_fullscreen() {
        ui::fill(0, 0, ui::w(), ui::h(), 0x000000);
        if let Some(t) = app.active_tab() {
            if let Some((rgb, fw, fh)) = &t.frame {
                let vw = browser_engine::viewport_width(app.store.desktop) as f32;
                let vh = browser_engine::viewport_height(app.store.desktop) as f32;
                let want = vw / vh;
                let got = *fw as f32 / (*fh as f32).max(1.0);
                if (got - want).abs() / want < 0.03 {
                    let (ox, oy, dw, dh) = app.fs_view_rect();
                    ui::blit(ox, oy, dw, dh, rgb, *fw, *fh);
                }
            }
        }
        return;
    }
    let cy = app::content_y();
    let ch = app::content_h();
    let frame = app.active_tab().and_then(|t| t.frame.as_ref());
    if frame.is_none() {
        ui::fill(0, cy, ui::w(), ch, p.bg);
    }

    if let Some(t) = app.active_tab() {
        if let Some((rgb, fw, fh)) = &t.frame {
            ui::blit(0, cy, ui::w(), ch, rgb, *fw, *fh);
        } else if t.loading {
            draw_spinner(app, ui::w() / 2, cy + ch / 2 - ui::dp(20));
            let msg = "Đang tải trang...";
            let mw = ui::textw(2, msg);
            ui::text(
                (ui::w() - mw) / 2,
                cy + ch / 2 + ui::dp(30),
                2,
                p.text2,
                msg,
            );
        } else {
            let msg = t
                .failed
                .clone()
                .unwrap_or_else(|| "Chưa có nội dung".into());
            let mw = ui::textw(2, &msg);
            ui::text((ui::w() - mw) / 2, cy + ch / 2, 2, p.text2, &msg);
        }

        if t.loading {
            let bar_w = (ui::w() as f32 * 0.25) as i32;
            let phase = (app.spinner as i32 % 100) as f32 / 100.0;
            let bx = ((ui::w() + bar_w) as f32 * phase) as i32 - bar_w;
            ui::fill(
                bx.max(0),
                cy,
                bar_w.min(ui::w() - bx.max(0)),
                ui::dp(3),
                p.accent,
            );
        }
    }
}

fn draw_spinner(app: &App, cx: i32, cy: i32) {
    let p = pal(app);
    let r = ui::dp(18);
    ui::ring(cx, cy, r, 2, p.surface3);
    let a0 = (app.spinner as f32) * 0.28;
    ui::arc_deg(cx, cy, r, a0, a0 + 110.0, 3, p.accent);
}

// ---------------- overlays ----------------

fn tabs_grid(i: usize) -> (i32, i32, i32, i32) {
    let pad = ui::dp(20);
    let gap = ui::dp(16);
    let cw = (ui::w() - 2 * pad - gap) / 2;
    let ch = ui::dp(160);
    let y0 = ui::status_h() + ui::dp(74);
    let col = i as i32 % 2;
    let row = i as i32 / 2;
    (pad + col * (cw + gap), y0 + row * (ch + gap), cw, ch)
}
fn tabs_close_rect(i: usize) -> (i32, i32, i32, i32) {
    let (x, y, cw, _) = tabs_grid(i);
    (x + cw - ui::dp(42), y + ui::dp(6), ui::dp(36), ui::dp(36))
}
fn tabs_search_rect() -> (i32, i32, i32, i32) {
    (
        ui::dp(16),
        ui::status_h() + ui::dp(8),
        ui::dp(48),
        ui::dp(48),
    )
}
fn tabs_more_rect() -> (i32, i32, i32, i32) {
    (
        ui::w() - ui::dp(64),
        ui::status_h() + ui::dp(8),
        ui::dp(48),
        ui::dp(48),
    )
}
fn tabs_new_rect() -> (i32, i32, i32, i32) {
    let d = ui::dp(56);
    (ui::w() / 2 - d / 2, ui::h() - ui::dp(82), d, d)
}
fn tabs_done_rect() -> (i32, i32, i32, i32) {
    let w = ui::dp(112);
    let h = ui::dp(48);
    (ui::w() - ui::dp(24) - w, ui::h() - ui::dp(78), w, h)
}

pub fn draw_tabs(app: &App) {
    ui::fill(0, 0, ui::w(), ui::h(), 0x0B0B0C);
    let (sx, sy, sw, sh) = tabs_search_rect();
    ui::disc(sx + sw / 2, sy + sh / 2, ui::dp(24), 0x232326);
    icon(sx + sw / 2, sy + sh / 2, ui::dp(22), MI_SEARCH, 0xECECEF);
    let (mx, my, mw, mh) = tabs_more_rect();
    ui::disc(mx + mw / 2, my + mh / 2, ui::dp(24), 0x232326);
    icon(mx + mw / 2, my + mh / 2, ui::dp(22), MI_MORE, 0xECECEF);
    let title = format!("Thẻ  {}", app.tabs.len());
    let tw = ui::textw(2, &title);
    ui::text(
        (ui::w() - tw) / 2,
        ui::status_h() + ui::dp(20),
        2,
        0xB7BBC2,
        &title,
    );

    for (i, t) in app.tabs.iter().enumerate().take(6) {
        let (x, y, cw, ch) = tabs_grid(i);
        ui::rrect(x, y, cw, ch, ui::dp(20), 0x232326);
        if i == app.active {
            ui::rrect_out(x, y, cw, ch, ui::dp(20), 3, 0x1ED760);
        }
        ui::disc(x + ui::dp(24), y + ui::dp(24), ui::dp(15), 0x3A3A3E);
        match &t.icon {
            Some((rgba, iw, ih)) => ui::blit_rgba(
                x + ui::dp(11),
                y + ui::dp(11),
                ui::dp(26),
                ui::dp(26),
                rgba,
                *iw,
                *ih,
            ),
            None => icon(
                x + ui::dp(24),
                y + ui::dp(24),
                ui::dp(20),
                MI_PUBLIC,
                0xDADDE2,
            ),
        }
        let title = if t.title.is_empty() {
            "Thẻ mới"
        } else {
            &t.title
        };
        ui::text(
            x + ui::dp(46),
            y + ui::dp(16),
            2,
            0xF2F2F4,
            &ui::truncate(2, title, cw - ui::dp(36)),
        );
        let (cx, cy, cw2, ch2) = tabs_close_rect(i);
        ui::disc(cx + cw2 / 2, cy + ch2 / 2, ui::dp(15), 0x39393D);
        icon(cx + cw2 / 2, cy + ch2 / 2, ui::dp(16), MI_CLOSE, 0xE8E8EA);

        let py = y + ui::dp(48);
        let ph = ch - ui::dp(60);
        ui::rrect(x + ui::dp(8), py, cw - ui::dp(16), ph, ui::dp(14), 0x151517);
        if let Some((rgb, fw, fh)) = &t.frame {
            ui::blit(x + ui::dp(8), py, cw - ui::dp(16), ph, rgb, *fw, *fh);
        } else {
            let mut u = t.url.clone();
            if let Some(pos) = u.find("://") {
                u = u[pos + 3..].to_string();
            }
            icon(
                x + ui::dp(26),
                py + ui::dp(28),
                ui::dp(22),
                MI_PUBLIC,
                0x858A92,
            );
            ui::text(
                x + ui::dp(46),
                py + ui::dp(18),
                1,
                0x9CA1A9,
                &ui::truncate(1, &u, cw - ui::dp(70)),
            );
        }
    }

    let (nx, ny, nd, _) = tabs_new_rect();
    ui::disc(nx + nd / 2, ny + nd / 2, nd / 2, 0x1ED760);
    icon(nx + nd / 2, ny + nd / 2, ui::dp(28), MI_ADD, 0x102015);
    let (dx, dy, dw, dh) = tabs_done_rect();
    ui::rrect(dx, dy, dw, dh, dh / 2, 0x2A2A2E);
    let done = "Xong";
    let dw2 = ui::textw(2, done);
    ui::text(
        dx + (dw - dw2) / 2,
        dy + (dh - ui::text_h(2)) / 2,
        2,
        0xF1F1F3,
        done,
    );
}

fn menu_h() -> i32 {
    ui::dp(520)
}
fn menu_y() -> i32 {
    ui::h() - menu_h()
}
fn menu_quick_cx(i: usize) -> i32 {
    ui::w() / 4 * i as i32 + ui::w() / 8
}
fn menu_quick_rect(i: usize) -> (i32, i32, i32, i32) {
    let cx = menu_quick_cx(i);
    (
        cx - ui::dp(44),
        menu_y() + ui::dp(10),
        ui::dp(88),
        ui::dp(88),
    )
}
fn menu_card_rect(i: usize) -> (i32, i32, i32, i32) {
    let pad = ui::dp(20);
    let gap = ui::dp(10);
    let cw = (ui::w() - 2 * pad - gap) / 2;
    let ch = ui::dp(58);
    let col = i as i32 % 2;
    let row = i as i32 / 2;
    (
        pad + col * (cw + gap),
        menu_y() + ui::dp(108) + row * (ch + gap),
        cw,
        ch,
    )
}
fn menu_toggle_rect() -> (i32, i32, i32, i32) {
    (
        ui::dp(20),
        menu_y() + ui::dp(240),
        ui::w() - ui::dp(40),
        ui::dp(52),
    )
}
fn menu_list_rect(i: usize) -> (i32, i32, i32, i32) {
    (
        ui::dp(20),
        menu_y() + ui::dp(304) + i as i32 * ui::dp(50),
        ui::w() - ui::dp(40),
        ui::dp(46),
    )
}
fn menu_settings_rect() -> (i32, i32, i32, i32) {
    (
        ui::dp(20),
        ui::h() - ui::dp(62),
        ui::w() - ui::dp(40),
        ui::dp(50),
    )
}

pub fn draw_menu(app: &App) {
    let w = ui::w();
    let y = menu_y();
    if app.is_home() {
        for yy in 0..y {
            ui::fill(
                0,
                yy,
                w,
                1,
                ui::mix(0xFF7A3D, 0xD93616, yy * 255 / y.max(1)),
            );
        }
    } else {
        ui::fill(0, 0, w, y, 0x101010);
    }
    ui::rrect(0, y, w, menu_h(), ui::dp(28), 0x1D1D20);
    ui::fill(0, y + ui::dp(28), w, menu_h() - ui::dp(28), 0x1D1D20);
    ui::rrect(
        w / 2 - ui::dp(18),
        y + ui::dp(8),
        ui::dp(36),
        ui::dp(4),
        ui::dp(2),
        0x4A4A50,
    );

    let quick = [
        (MI_HISTORY, "Lịch sử", 0x2E7D4F),
        (MI_DOWNLOAD, "Tải xuống", 0x2D5F9A),
        (MI_BOOKMARKS, "Dấu trang", 0x6C4A9C),
        (MI_DELETE, "Xoá dữ liệu", 0x9A3B3B),
    ];
    for (i, (cp, label, col)) in quick.iter().enumerate() {
        let cx = menu_quick_cx(i);
        let cy = menu_y() + ui::dp(34);
        ui::disc(cx, cy, ui::dp(24), *col);
        icon(cx, cy, ui::dp(22), *cp, 0xFFFFFF);
        let lw = ui::textw(1, label);
        ui::text(cx - lw / 2, menu_y() + ui::dp(68), 1, 0xD8D8DC, label);
    }

    let cards = [
        (MI_ADD, "Thẻ mới"),
        (MI_STAR_BORDER, "Đánh dấu"),
        (MI_HOME, "Trang chủ"),
        (MI_REFRESH, "Tải lại"),
    ];
    for (i, (cp, label)) in cards.iter().enumerate() {
        let (x, cy, cw, ch) = menu_card_rect(i);
        ui::rrect(x, cy, cw, ch, ui::dp(14), 0x2A2A2E);
        icon(x + ui::dp(26), cy + ch / 2, ui::dp(20), *cp, 0xE8E8EA);
        ui::text(
            x + ui::dp(48),
            cy + (ch - ui::text_h(2)) / 2,
            2,
            0xF0F0F2,
            label,
        );
    }

    let (tx, ty, tw, th) = menu_toggle_rect();
    ui::rrect(tx, ty, tw, th, ui::dp(14), 0x2A2A2E);
    icon(
        tx + ui::dp(24),
        ty + th / 2,
        ui::dp(20),
        MI_DESKTOP,
        0xD8D8DC,
    );
    ui::text(
        tx + ui::dp(48),
        ty + (th - ui::text_h(2)) / 2,
        2,
        0xE8E8EA,
        "Xem bàn máy tính",
    );
    let sw = ui::dp(38);
    let sh = ui::dp(22);
    let sx = tx + tw - ui::dp(16) - sw;
    let sy = ty + (th - sh) / 2;
    ui::rrect(
        sx,
        sy,
        sw,
        sh,
        sh / 2,
        if app.store.desktop {
            0x1ED760
        } else {
            0x44444A
        },
    );
    let knob = sh - ui::dp(4);
    let kx = if app.store.desktop {
        sx + sw - knob - ui::dp(2)
    } else {
        sx + ui::dp(2)
    };
    ui::disc(kx + knob / 2, sy + sh / 2, knob / 2, 0xFFFFFF);

    let list = [(MI_CLOSE, "Đóng thẻ"), (MI_INFO, "Giới thiệu")];
    for (i, (cp, label)) in list.iter().enumerate() {
        let (x, ly, _lw, lh) = menu_list_rect(i);
        icon(x + ui::dp(24), ly + lh / 2, ui::dp(20), *cp, 0xC8C8CE);
        ui::text(
            x + ui::dp(48),
            ly + (lh - ui::text_h(2)) / 2,
            2,
            0xE8E8EA,
            label,
        );
    }

    let footer = "Nova Browser  ·  Chromium 158";
    let fw = ui::textw(1, footer);
    ui::text((w - fw) / 2, menu_y() + ui::dp(395), 1, 0x6E6E76, footer);
    let (sx2, sy2, sw2, sh2) = menu_settings_rect();
    ui::fill(sx2, sy2 - ui::dp(10), sw2, 1, 0x36363B);
    icon(
        sx2 + ui::dp(24),
        sy2 + sh2 / 2,
        ui::dp(20),
        MI_SETTINGS,
        0xD8D8DC,
    );
    ui::text(
        sx2 + ui::dp(48),
        sy2 + (sh2 - ui::text_h(2)) / 2,
        2,
        0xE8E8EA,
        "Cài đặt",
    );
    icon(
        sx2 + sw2 - ui::dp(24),
        sy2 + sh2 / 2,
        ui::dp(18),
        MI_CHEVRON,
        0x9A9AA0,
    );
}

// ---------------- long-press context sheet ----------------

pub fn context_items(app: &App) -> Vec<(&'static str, String, Action)> {
    let mut v: Vec<(&'static str, String, Action)> = Vec::new();
    if app.ctx_edit {
        v.push(("copy", "Dán".into(), Action::CtxPaste));
    }
    if !app.ctx_img.is_empty() {
        v.push(("copy", "Sao chép ảnh".into(), Action::CtxCopyImage));
        v.push(("download", "Tải hình ảnh".into(), Action::CtxSaveImage));
    }
    if !app.ctx_link.is_empty() {
        v.push(("plus", "Mở trong thẻ mới".into(), Action::CtxNewTab));
        v.push(("copy", "Sao chép liên kết".into(), Action::CtxCopy));
        v.push(("share", "Chia sẻ liên kết".into(), Action::CtxShare));
    }
    if !app.ctx_text.is_empty() {
        v.push(("copy", "Sao chép".into(), Action::CtxCopy));
        v.push(("search", "Tìm kiếm bằng Google".into(), Action::CtxSearch));
        v.push(("share", "Chia sẻ".into(), Action::CtxShare));
    }
    v.push(("reload", "Làm mới".into(), Action::CtxReload));
    v.push((
        if app.is_bookmarked() {
            "star_on"
        } else {
            "star"
        },
        if app.is_bookmarked() {
            "Bỏ dấu trang"
        } else {
            "Lưu dấu trang"
        }
        .into(),
        Action::CtxBookmark,
    ));
    v
}

/// Draw the two draggable selection handles (teardrop stems + knobs) over
/// the page screenshot after a long press selected text.
pub fn draw_selection_handles(app: &App) {
    if !app.sel_valid {
        return;
    }
    let accent = 0x4C8DFF;
    let white = 0xFFFFFF;
    for (hx, hy) in [app.sel_a, app.sel_b] {
        let stem_h = ui::dp(22);
        let r = ui::dp(9);
        let x = hx - r;
        let y = hy - r;
        ui::fill(hx - ui::dp(1), hy - stem_h, ui::dp(2), stem_h, accent);
        ui::fill(hx - ui::dp(3), hy - stem_h - ui::dp(2), ui::dp(6), ui::dp(4), accent);
        ui::rrect(x - 2, y - 2, 2 * r + 4, 2 * r + 4, r + 2, white);
        ui::rrect(x, y, 2 * r, 2 * r, r, accent);
        ui::rrect(hx - ui::dp(3), hy - ui::dp(3), ui::dp(6), ui::dp(6), ui::dp(3), white);
    }
}

fn ctx_rect(app: &App) -> (i32, i32, i32, i32) {
    let n = context_items(app).len() as i32;
    let row = ui::dp(48);
    let cw = (ui::w() - ui::dp(32)).min(ui::dp(300));
    let ch = n * row + 2 * ui::dp(8);
    let x = (app.ctx_x - cw / 2).clamp(ui::dp(16), ui::w() - cw - ui::dp(16));
    let y = (app.ctx_y - ch / 2).clamp(ui::status_h() + ui::dp(8), ui::h() - ui::dp(28) - ch);
    (x, y, cw, ch)
}

/// Long-press menu styled like the system UI (QEAF/nova theme tokens).
pub fn draw_context(app: &App) {
    let os = ui::os_palette();
    let items = context_items(app);
    let (x, y, cw, ch) = ctx_rect(app);
    ui::rrect(x, y, cw, ch, ui::dp(12), os.panel);
    ui::rrect_out(x, y, cw, ch, ui::dp(12), 1, os.panel2);
    for (i, (icon, label, _)) in items.iter().enumerate() {
        let ry = y + ui::dp(8) + i as i32 * ui::dp(48);
        if i > 0 {
            ui::fill(x + ui::dp(14), ry, cw - ui::dp(28), 1, os.panel2);
        }
        ui::icons::draw(icon, x + ui::dp(14), ry + ui::dp(14), ui::dp(20), os.dim);
        ui::text(
            x + ui::dp(46),
            ry + (ui::dp(48) - ui::text_h(2)) / 2,
            2,
            os.text,
            label,
        );
    }
}

fn sheet_bg() {
    ui::fill(0, 0, ui::w(), ui::h(), 0x0B0B0C);
    ui::rrect(
        0,
        ui::status_h() + ui::dp(4),
        ui::w(),
        ui::h() - ui::status_h() - ui::dp(4),
        ui::dp(28),
        0x1D1D20,
    );
    ui::fill(
        0,
        ui::status_h() + ui::dp(28),
        ui::w(),
        ui::h() - ui::status_h() - ui::dp(28),
        0x1D1D20,
    );
    ui::rrect(
        ui::w() / 2 - ui::dp(18),
        ui::status_h() + ui::dp(10),
        ui::dp(36),
        ui::dp(4),
        ui::dp(2),
        0x4A4A50,
    );
}
fn page_close_rect() -> (i32, i32, i32, i32) {
    (
        ui::w() - ui::dp(68),
        ui::status_h() + ui::dp(18),
        ui::dp(48),
        ui::dp(48),
    )
}
fn sheet_search_rect() -> (i32, i32, i32, i32) {
    (
        ui::dp(20),
        ui::status_h() + ui::dp(92),
        ui::w() - ui::dp(40),
        ui::dp(48),
    )
}
fn sheet_list_y() -> i32 {
    ui::status_h() + ui::dp(156)
}
fn sheet_row(i: usize) -> (i32, i32, i32, i32) {
    (
        ui::dp(20),
        sheet_list_y() + i as i32 * ui::dp(72),
        ui::w() - ui::dp(40),
        ui::dp(72),
    )
}

fn page_header(_p: &ui::Palette, title: &str) {
    sheet_bg();
    ui::text(ui::dp(24), ui::status_h() + ui::dp(22), 4, 0xFFFFFF, title);
    let (cx, cy, cw, ch) = page_close_rect();
    ui::disc(cx + cw / 2, cy + ch / 2, ui::dp(20), 0x2A2A2E);
    icon(cx + cw / 2, cy + ch / 2, ui::dp(20), MI_CLOSE, 0xF2F2F4);
}
fn draw_search(p: &ui::Palette, hint: &str) {
    let (x, y, w, h) = sheet_search_rect();
    ui::rrect(x, y, w, h, h / 2, 0x2A2A2E);
    icon(x + ui::dp(22), y + h / 2, ui::dp(20), MI_SEARCH, 0xA8ACB3);
    ui::text(
        x + ui::dp(46),
        y + (h - ui::text_h(2)) / 2,
        2,
        0xA8ACB3,
        hint,
    );
    let _ = p;
}

pub fn draw_bookmarks(app: &App) {
    let p = pal(app);
    page_header(&p, "Dấu trang");
    draw_search(&p, "Tìm kiếm");
    if app.store.bookmarks.is_empty() {
        ui::text(
            ui::dp(28),
            sheet_list_y() + ui::dp(20),
            2,
            0xA8ACB3,
            "Chưa có dấu trang.",
        );
        return;
    }
    let n = app.store.bookmarks.len().min(7);
    ui::rrect(
        ui::dp(20),
        sheet_list_y(),
        ui::w() - ui::dp(40),
        n as i32 * ui::dp(72),
        ui::dp(16),
        0x26262A,
    );
    for (i, b) in app.store.bookmarks.iter().enumerate().take(n) {
        let (x, y, wd, hh) = sheet_row(i);
        ui::rrect(
            x + ui::dp(12),
            y + ui::dp(14),
            ui::dp(44),
            ui::dp(44),
            ui::dp(10),
            0x2E7D4F,
        );
        icon(
            x + ui::dp(34),
            y + ui::dp(36),
            ui::dp(22),
            MI_FOLDER,
            0xFFFFFF,
        );
        let max = wd - ui::dp(130);
        ui::text(
            x + ui::dp(72),
            y + ui::dp(12),
            2,
            0xF0F0F2,
            &ui::truncate(2, &b.title, max),
        );
        ui::text(
            x + ui::dp(72),
            y + ui::dp(42),
            1,
            0xA8ACB3,
            &ui::truncate(1, &b.url, max),
        );
        icon(
            x + wd - ui::dp(30),
            y + ui::dp(36),
            ui::dp(20),
            MI_CLOSE,
            0xA8ACB3,
        );
        if i + 1 < n {
            ui::fill(x + ui::dp(72), y + hh - 1, wd - ui::dp(92), 1, 0x34343A);
        }
    }
    let (nx, ny) = (ui::dp(36), ui::h() - ui::dp(70));
    ui::rrect_out(
        nx - ui::dp(20),
        ny - ui::dp(20),
        ui::dp(40),
        ui::dp(40),
        ui::dp(10),
        2,
        0xE8E8EA,
    );
    icon(nx, ny, ui::dp(20), MI_ADD, 0xE8E8EA);
    let sel = "Chọn";
    let sw = ui::dp(112);
    ui::rrect(
        ui::w() - ui::dp(24) - sw,
        ui::h() - ui::dp(90),
        sw,
        ui::dp(44),
        ui::dp(22),
        0x2A2A2E,
    );
    let tw = ui::textw(2, sel);
    ui::text(
        ui::w() - ui::dp(24) - sw + (sw - tw) / 2,
        ui::h() - ui::dp(90) + (ui::dp(44) - ui::text_h(2)) / 2,
        2,
        0xF0F0F2,
        sel,
    );
}

pub fn draw_history(app: &App) {
    let p = pal(app);
    page_header(&p, "Lịch sử");
    draw_search(&p, "Tìm kiếm");
    if app.store.history.is_empty() {
        ui::text(
            ui::dp(28),
            sheet_list_y() + ui::dp(20),
            2,
            0xA8ACB3,
            "Lịch sử trống.",
        );
        return;
    }
    ui::text(ui::dp(28), sheet_list_y(), 3, 0xFFFFFF, "Hôm nay");
    let items: Vec<&core::HistoryEntry> = app.store.history.iter().rev().take(6).collect();
    let y0 = sheet_list_y() + ui::dp(34);
    ui::rrect(
        ui::dp(20),
        y0,
        ui::w() - ui::dp(40),
        items.len() as i32 * ui::dp(72),
        ui::dp(16),
        0x26262A,
    );
    for (i, e) in items.iter().enumerate() {
        let y = y0 + i as i32 * ui::dp(72);
        let x = ui::dp(20);
        let wd = ui::w() - ui::dp(40);
        let domain = e.url.split('/').nth(2).unwrap_or(&e.url);
        let letter = domain.chars().next().unwrap_or('?').to_ascii_uppercase();
        ui::rrect(
            x + ui::dp(12),
            y + ui::dp(14),
            ui::dp(44),
            ui::dp(44),
            ui::dp(10),
            0x2A2A2E,
        );
        ui::text(
            x + ui::dp(34) - ui::textw(2, &letter.to_string()) / 2,
            y + ui::dp(26),
            2,
            0xE8E8EA,
            &letter.to_string(),
        );
        let title = if e.title.is_empty() { &e.url } else { &e.title };
        ui::text(
            x + ui::dp(72),
            y + ui::dp(10),
            2,
            0xF0F0F2,
            &ui::truncate(2, title, wd - ui::dp(130)),
        );
        ui::text(
            x + ui::dp(72),
            y + ui::dp(42),
            1,
            0x8E939B,
            &ui::truncate(1, domain, wd - ui::dp(170)),
        );
        let t = ui::truncate(1, &ago(e.ts), ui::dp(72));
        ui::text(
            x + wd - ui::dp(84) - ui::textw(1, &t),
            y + ui::dp(42),
            1,
            0x8E939B,
            &t,
        );
        icon(
            x + wd - ui::dp(30),
            y + ui::dp(36),
            ui::dp(20),
            MI_CLOSE,
            0x8E939B,
        );
        if i + 1 < items.len() {
            ui::fill(x + ui::dp(72), y + ui::dp(71), wd - ui::dp(92), 1, 0x34343A);
        }
    }
    let clear = "Xoá dữ liệu duyệt web...";
    ui::text(ui::dp(28), ui::h() - ui::dp(74), 2, 0xE05A5A, clear);
    let sel = "Chọn";
    let sw = ui::dp(112);
    ui::rrect(
        ui::w() - ui::dp(24) - sw,
        ui::h() - ui::dp(90),
        sw,
        ui::dp(44),
        ui::dp(22),
        0x2A2A2E,
    );
    let tw = ui::textw(2, sel);
    ui::text(
        ui::w() - ui::dp(24) - sw + (sw - tw) / 2,
        ui::h() - ui::dp(90) + (ui::dp(44) - ui::text_h(2)) / 2,
        2,
        0xF0F0F2,
        sel,
    );
}

fn size_label(bytes: u64) -> String {
    let b = bytes as f64;
    if b >= 1024.0 * 1024.0 * 1024.0 {
        format!("{:.2} GB", b / (1024.0 * 1024.0 * 1024.0))
    } else if b >= 1024.0 * 1024.0 {
        format!("{:.1} MB", b / (1024.0 * 1024.0))
    } else if b >= 1024.0 {
        format!("{:.0} KB", b / 1024.0)
    } else {
        format!("{} B", bytes)
    }
}

fn dl_row_rect(pos: usize) -> (i32, i32, i32, i32) {
    (
        ui::dp(20),
        ui::status_h() + ui::dp(100) + pos as i32 * ui::dp(84),
        ui::w() - ui::dp(40),
        ui::dp(84),
    )
}

fn dl_clear_rect() -> (i32, i32, i32, i32) {
    let h = ui::dp(44);
    (ui::dp(24), ui::h() - ui::dp(84), ui::dp(190), h)
}

pub fn draw_downloads(app: &App) {
    page_header(&ui::palette(true), "Tải xuống");
    let y0 = ui::status_h() + ui::dp(100);
    let order = app.downloads.ordered_indices();
    if order.is_empty() {
        icon(
            ui::w() / 2,
            y0 + ui::dp(100),
            ui::dp(80),
            MI_DOWNLOAD,
            0x4A4A52,
        );
        let t1 = "Chưa có tệp tải xuống.";
        let t2 = "Các tệp tải từ trình duyệt sẽ xuất hiện ở đây.";
        ui::text(
            (ui::w() - ui::textw(2, t1)) / 2,
            y0 + ui::dp(190),
            2,
            0xD8D8DC,
            t1,
        );
        ui::text(
            (ui::w() - ui::textw(1, t2)) / 2,
            y0 + ui::dp(226),
            1,
            0x8E939B,
            t2,
        );
    } else {
        let visible = order.len().min(6);
        ui::rrect(
            ui::dp(20),
            y0,
            ui::w() - ui::dp(40),
            visible as i32 * ui::dp(84),
            ui::dp(16),
            0x26262A,
        );
        for pos in 0..visible {
            let idx = order[pos];
            let Some(d) = app.downloads.get(idx) else {
                continue;
            };
            let (x, y, wd, hh) = dl_row_rect(pos);
            let (col, cp) = match d.state {
                DownloadState::InProgress => (0x2D5F9A, MI_DOWNLOAD),
                DownloadState::Completed => (0x2E7D4F, MI_CHECK),
                DownloadState::Canceled | DownloadState::Failed => (0x6A3030, MI_CLOSE),
            };
            ui::rrect(
                x + ui::dp(12),
                y + ui::dp(20),
                ui::dp(44),
                ui::dp(44),
                ui::dp(10),
                col,
            );
            icon(x + ui::dp(34), y + ui::dp(42), ui::dp(22), cp, 0xFFFFFF);
            let max = wd - ui::dp(170);
            let name = if d.filename.is_empty() {
                "Tệp tải xuống"
            } else {
                &d.filename
            };
            ui::text(
                x + ui::dp(68),
                y + ui::dp(10),
                2,
                0xF0F0F2,
                &ui::truncate(2, name, max),
            );
            let sub = match d.state {
                DownloadState::InProgress => {
                    if d.total_bytes > 0 {
                        format!(
                            "{} / {}  ·  {}%",
                            size_label(d.received_bytes),
                            size_label(d.total_bytes),
                            d.percent()
                        )
                    } else {
                        format!("Đang tải...  {}", size_label(d.received_bytes))
                    }
                }
                DownloadState::Completed => size_label(d.received_bytes.max(d.total_bytes)),
                DownloadState::Canceled => "Đã huỷ".to_string(),
                DownloadState::Failed => "Lỗi tải xuống".to_string(),
            };
            ui::text(
                x + ui::dp(68),
                y + ui::dp(44),
                1,
                0xA8ACB3,
                &ui::truncate(1, &sub, max),
            );
            if d.state.is_active() {
                let bx = x + ui::dp(68);
                let bw = wd - ui::dp(132);
                let by = y + ui::dp(72);
                ui::fill(bx, by, bw, ui::dp(3), 0x3A3A40);
                let frac = if d.total_bytes > 0 {
                    d.fraction()
                } else {
                    (app.spinner % 100) as f32 / 100.0
                };
                let fw = (bw as f32 * frac) as i32;
                if fw > 0 {
                    ui::fill(bx, by, fw, ui::dp(3), 0x1ED760);
                }
                let kx = bx + fw;
                ui::disc(kx, by + ui::dp(1), ui::dp(4), 0xFFFFFF);
            }
            let action_cp = if d.state.is_active() {
                MI_CLOSE
            } else {
                MI_DELETE
            };
            ui::disc(x + wd - ui::dp(36), y + hh / 2, ui::dp(18), 0x2F2F34);
            icon(
                x + wd - ui::dp(36),
                y + hh / 2,
                ui::dp(18),
                action_cp,
                0xC8C8CE,
            );
            if pos + 1 < visible {
                ui::fill(x + ui::dp(68), y + hh - 1, wd - ui::dp(88), 1, 0x34343A);
            }
        }
    }

    let path = format!("Lưu vào: {}", app.store.dl_dir);
    ui::text(
        ui::dp(24),
        ui::h() - ui::dp(126),
        1,
        0x7E838B,
        &ui::truncate(1, &path, ui::w() - ui::dp(48)),
    );
    if order.iter().any(|&i| {
        !app.downloads
            .get(i)
            .map(|d| d.state.is_active())
            .unwrap_or(true)
    }) {
        let (bx, by, bw, bh) = dl_clear_rect();
        ui::rrect(bx, by, bw, bh, bh / 2, 0x2A2A2E);
        let label = "Xoá khỏi danh sách";
        let lw = ui::textw(2, label);
        ui::text(
            bx + (bw - lw) / 2,
            by + (bh - ui::text_h(2)) / 2,
            2,
            0xF0F0F2,
            label,
        );
    }
}

fn ago(ts: u64) -> String {
    let now = core::now();
    if ts == 0 || now < ts {
        return String::new();
    }
    let d = now - ts;
    if d < 60 {
        "vừa xong".into()
    } else if d < 3600 {
        format!("{} phút trước", d / 60)
    } else if d < 86400 {
        format!("{} giờ trước", d / 3600)
    } else {
        format!("{} ngày trước", d / 86400)
    }
}

pub fn draw_settings(app: &App) {
    let p = ui::palette(true);
    ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    page_header(&p, "Cài đặt");

    let dl_label = core::DL_DIRS
        .iter()
        .find(|(_, p)| *p == app.store.dl_dir)
        .map(|(n, _)| *n)
        .unwrap_or("Chung");
    let rows: [(&str, String, &str); 9] = [
        (
            "search",
            "Công cụ tìm kiếm".into(),
            core::ENGINES[app.store.engine.min(3)].0,
        ),
        (
            "settings",
            "Giao diện".into(),
            app.store.theme.label().into(),
        ),
        (
            "suggest",
            "Gợi ý tìm kiếm".into(),
            if app.store.suggest { "Bật" } else { "Tắt" }.into(),
        ),
        ("history", "Xoá lịch sử".into(), ""),
        ("close", "Xoá cookie".into(), ""),
        ("reload", "Xoá bộ nhớ đệm".into(), ""),
        ("warn", "Giới thiệu Nova Browser".into(), ""),
        ("star", "Dấu trang".into(), ""),
        ("download", "Vị trí tải xuống".into(), dl_label),
    ];
    let y0 = ui::status_h() + ui::dp(100);
    ui::rrect(
        ui::dp(12),
        y0,
        ui::w() - ui::dp(24),
        rows.len() as i32 * ui::dp(60),
        ui::dp(12),
        p.surface,
    );
    for (i, (icon, label, value)) in rows.iter().enumerate() {
        let y = y0 + i as i32 * ui::dp(60);
        ui::icons::draw(icon, ui::dp(24), y + ui::dp(18), ui::dp(24), p.text2);
        ui::text(ui::dp(64), y + ui::dp(18), 2, p.text, label);
        if !value.is_empty() {
            let tw = ui::textw(2, value);
            ui::text(ui::w() - ui::dp(24) - tw, y + ui::dp(18), 2, p.text2, value);
        } else {
            ui::icons::draw(
                "chevright",
                ui::w() - ui::dp(40),
                y + ui::dp(20),
                ui::dp(20),
                p.text2,
            );
        }
        if i + 1 < rows.len() {
            ui::fill(
                ui::dp(64),
                y + ui::dp(59),
                ui::w() - ui::dp(88),
                1,
                p.border,
            );
        }
    }
    ui::text(
        ui::dp(24),
        y0 + rows.len() as i32 * ui::dp(60) + ui::dp(20),
        1,
        p.text2,
        "Nova Browser 0.1 · engine Chromium 158 · Rust",
    );
}

pub fn draw_about(_app: &App) {
    let p = ui::palette(true);
    ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    page_header(&p, "Giới thiệu");
    let sy = ui::status_h();
    draw_chrome_logo(ui::w() / 2, sy + ui::dp(180), ui::dp(28));
    let lines = [
        "Nova Browser 0.1",
        "Trình duyệt hệ thống của NovaLinux, viết bằng Rust.",
        "",
        "Engine: Chromium 158 (Blink + V8) chạy headless",
        "trong chroot /opt/chromeroot, điều khiển qua",
        "DevTools Protocol trên cổng 9222.",
        "",
        "Giao diện, quản lý thẻ, dấu trang, lịch sử và cài đặt",
        "đều chạy native trên nova-ui.",
        "",
        "TLS: chứng chỉ được engine xác thực; thời gian hệ",
        "thống phải đúng để HTTPS hoạt động.",
        "",
        "Hiện chưa chạy Chromium sandbox (kernel 4.14 và",
        "rootfs dùng chung UID root) — xem docs/BROWSER_AUDIT.md.",
    ];
    for (i, l) in lines.iter().enumerate() {
        ui::text(
            ui::dp(24),
            sy + ui::dp(260) + i as i32 * ui::dp(28),
            2,
            if i == 0 { p.text } else { p.text2 },
            l,
        );
    }
}

pub fn draw_edit(app: &App) {
    let p = pal(app);
    let w = ui::w();
    let sy = ui::status_h();
    ui::kb_layout(app.kb_page, ui::dp(24), true);
    let kb_top = ui::kb_top();
    ui::fill(0, sy, w, kb_top - sy, p.bg);
    let input = (ui::dp(12), sy + ui::dp(8), w - ui::dp(24), ui::dp(48));
    ui::rrect(input.0, input.1, input.2, input.3, ui::dp(24), p.surface2);
    ui::icons::draw(
        "search",
        input.0 + ui::dp(12),
        input.1 + ui::dp(12),
        ui::dp(24),
        p.text2,
    );
    let max = input.2 - ui::dp(90);
    let shown = ui::truncate(2, &app.url_text, max);
    let ty = input.1 + (input.3 - ui::text_h(2)) / 2;
    ui::text(input.0 + ui::dp(46), ty, 2, p.text, &shown);
    let tw = ui::textw(2, &shown);
    ui::fill(
        input.0 + ui::dp(46) + tw + ui::dp(2),
        ty,
        2,
        ui::text_h(2),
        p.accent,
    );
    ui::icons::draw(
        "close",
        input.0 + input.2 - ui::dp(36),
        input.1 + ui::dp(14),
        ui::dp(22),
        p.text2,
    );

    // suggestions
    let mut y = input.1 + input.3 + ui::dp(6);
    let sugg = core::suggestions(&app.store, &app.url_text);
    for (i, (title, url, bm)) in sugg.iter().enumerate() {
        if y + ui::dp(56) > kb_top {
            break;
        }
        ui::icons::draw(
            if *bm { "star" } else { "clock" },
            ui::dp(20),
            y + ui::dp(16),
            ui::dp(22),
            p.text2,
        );
        ui::text(
            ui::dp(56),
            y + ui::dp(8),
            2,
            p.text,
            &ui::truncate(2, title, w - ui::dp(80)),
        );
        ui::text(
            ui::dp(56),
            y + ui::dp(34),
            1,
            p.text2,
            &ui::truncate(1, url, w - ui::dp(80)),
        );
        ui::fill(ui::dp(56), y + ui::dp(55), w - ui::dp(72), 1, p.border);
        let _ = i;
        y += ui::dp(56);
    }
    if sugg.is_empty() && !app.url_text.is_empty() {
        let q = format!(
            "Tìm \"{}\" bằng {}",
            app.url_text,
            core::ENGINES[app.store.engine].0
        );
        ui::icons::draw("search", ui::dp(20), y + ui::dp(14), ui::dp(22), p.accent);
        ui::text(
            ui::dp(56),
            y + ui::dp(16),
            2,
            p.text,
            &ui::truncate(2, &q, w - ui::dp(80)),
        );
    }
}

// ---------------- toast ----------------

pub fn draw_toast(app: &App) {
    if app.toast.is_empty() {
        return;
    }
    let p = pal(app);
    let s = 2;
    let tw = ui::textw(s, &app.toast);
    let pad = ui::dp(18);
    let bw = tw + 2 * pad;
    let bh = ui::dp(40);
    let x = (ui::w() - bw) / 2;
    let y = if app.kb == KbTarget::None {
        ui::h() - app::toolbar_h() - bh - ui::dp(20)
    } else {
        ui::kb_layout(app.kb_page, ui::dp(24), true);
        ui::kb_top() - ui::dp(56)
    };
    ui::rrect(x, y, bw, bh, bh / 2, ui::mix(p.text, p.bg, 60));
    ui::text(
        x + pad,
        y + (bh - ui::text_h(s)) / 2,
        s,
        p.bg,
        &ui::truncate(s, &app.toast, bw - 2 * pad),
    );
}

pub fn draw_splash(app: &App) {
    let p = pal(app);
    ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    draw_chrome_logo(ui::w() / 2, ui::h() / 2 - ui::dp(80), ui::dp(34));
    draw_spinner(app, ui::w() / 2, ui::h() / 2 + ui::dp(10));
    let msg = if app::youtube_mode() {
        "Đang mở YouTube..."
    } else {
        "Đang khởi động Chromium..."
    };
    let mw = ui::textw(2, msg);
    ui::text(
        (ui::w() - mw) / 2,
        ui::h() / 2 + ui::dp(54),
        2,
        p.text2,
        msg,
    );
    if !app.engine_err.is_empty() {
        let e = ui::truncate(2, &app.engine_err, ui::w() - ui::dp(60));
        let ew = ui::textw(2, &e);
        ui::text(
            (ui::w() - ew) / 2,
            ui::h() / 2 + ui::dp(94),
            2,
            p.danger,
            &e,
        );
    }
    ui::status(p.text, p.text2);
}

// ---------------- QEAF package install screens ----------------

fn inst_btn_rects() -> ((i32, i32, i32, i32), (i32, i32, i32, i32)) {
    let x = ui::dp(20);
    let w = ui::w() - 2 * ui::dp(20);
    let y = ui::dp(110);
    let h = ui::h() - y - ui::dp(30);
    let bw = (w - ui::dp(44)) / 2;
    let bh = ui::dp(46);
    let by = y + h - bh - ui::dp(16);
    (
        (x + ui::dp(16), by, bw, bh),
        (x + ui::dp(28) + bw, by, bw, bh),
    )
}

fn draw_wrapped_center(
    x: i32,
    mut y: i32,
    w: i32,
    s: i32,
    col: u32,
    text: &str,
    max_lines: i32,
) -> i32 {
    let lh = ui::text_h(s) + ui::dp(6);
    let mut lines = 0;
    for para in text.split('\n') {
        let mut cur = String::new();
        for ch in para.chars() {
            let mut trial = cur.clone();
            trial.push(ch);
            if ui::textw(s, &trial) > w && !cur.is_empty() {
                let tw = ui::textw(s, &cur);
                ui::text(x + (w - tw) / 2, y, s, col, &cur);
                y += lh;
                lines += 1;
                if lines >= max_lines {
                    return y;
                }
                cur.clear();
                if ch != ' ' {
                    cur.push(ch);
                }
            } else {
                cur.push(ch);
            }
        }
        if !cur.is_empty() {
            let tw = ui::textw(s, &cur);
            ui::text(x + (w - tw) / 2, y, s, col, &cur);
            y += lh;
            lines += 1;
            if lines >= max_lines {
                return y;
            }
        }
    }
    y
}

pub fn draw_install_progress(app: &App) {
    let p = pal(app);
    ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    draw_spinner(app, ui::w() / 2, ui::h() / 2 - ui::dp(80));
    let title = "Đang cài đặt";
    let tw = ui::textw(2, title);
    ui::text(
        (ui::w() - tw) / 2,
        ui::h() / 2 - ui::dp(20),
        2,
        p.text,
        title,
    );
    let name = if app.installing.is_empty() {
        "ứng dụng"
    } else {
        &app.installing
    };
    draw_wrapped_center(
        ui::dp(28),
        ui::h() / 2 + ui::dp(16),
        ui::w() - ui::dp(56),
        1,
        p.text2,
        name,
        3,
    );
    let note = "Đang xác minh chữ ký số, kiến trúc và cài đặt…";
    let nw = ui::textw(1, note);
    ui::text(
        (ui::w() - nw) / 2,
        ui::h() - ui::dp(110),
        1,
        p.text2,
        note,
    );
    ui::status(p.text, p.text2);
}

pub fn draw_install_error(app: &App) {
    let p = pal(app);
    ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    ui::status(p.text, p.text2);
    let title = "Không thể cài đặt";
    let tw = ui::textw(2, title);
    ui::text(
        (ui::w() - tw) / 2,
        ui::status_h() + ui::dp(34),
        2,
        p.text,
        title,
    );
    let (code, msg) = app
        .install_err
        .as_ref()
        .map(|(c, m)| (c.as_str(), m.as_str()))
        .unwrap_or(("INSTALL_FAILED", "Cài đặt thất bại"));
    let cx = ui::w() / 2;
    let cy = ui::status_h() + ui::dp(170);
    ui::disc(cx, cy, ui::dp(42), 0x522020);
    let mark = "!";
    let mw = ui::textw(3, mark);
    ui::text(cx - mw / 2, cy - ui::text_h(3) / 2, 3, p.danger, mark);
    let name = if app.install_name.is_empty() {
        "Ứng dụng"
    } else {
        &app.install_name
    };
    let maxw = ui::w() - ui::dp(48);
    let namew = ui::textw(1, name).min(maxw);
    ui::text(
        (ui::w() - namew) / 2,
        cy + ui::dp(66),
        1,
        p.text,
        &ui::truncate(1, name, maxw),
    );
    let code_label = format!("Mã lỗi: {}", code);
    let cw = ui::textw(1, &code_label);
    ui::text(
        (ui::w() - cw) / 2,
        cy + ui::dp(104),
        1,
        p.danger,
        &code_label,
    );
    let y = draw_wrapped_center(
        ui::dp(28),
        cy + ui::dp(146),
        ui::w() - ui::dp(56),
        1,
        p.text,
        msg,
        7,
    );
    draw_wrapped_center(
        ui::dp(28),
        y + ui::dp(18),
        ui::w() - ui::dp(56),
        1,
        p.text2,
        "Ứng dụng đã cài trước đó (nếu có) không bị thay đổi.",
        3,
    );
    let (b1, b2) = inst_btn_rects();
    let retry_fg = if p.dark { 0x202124 } else { 0xFFFFFF };
    for (r, label, bg, fg) in [
        (b1, "Đóng", p.surface2, p.text),
        (b2, "Thử lại", p.danger, retry_fg),
    ] {
        ui::rrect(r.0, r.1, r.2, r.3, r.3 / 2, bg);
        let lw = ui::textw(1, label);
        ui::text(
            r.0 + (r.2 - lw) / 2,
            r.1 + (r.3 - ui::text_h(1)) / 2,
            1,
            fg,
            label,
        );
    }
}

// ---------------- hit testing ----------------

fn inside(r: (i32, i32, i32, i32), x: i32, y: i32) -> bool {
    x >= r.0 && x < r.0 + r.2 && y >= r.1 && y < r.1 + r.3
}

pub fn hit(app: &App, x: i32, y: i32) -> Action {
    if app.install_err.is_some() {
        let (b1, b2) = inst_btn_rects();
        if inside(b1, x, y) {
            return Action::InstallClose;
        }
        if inside(b2, x, y) {
            return Action::InstallRetry;
        }
        return Action::None;
    }
    if !app.installing.is_empty() {
        return Action::None;
    }
    if app.startup {
        if !app.engine_err.is_empty() {
            let bx = (ui::w() - ui::dp(180)) / 2;
            let by = ui::h() / 2 + ui::dp(150);
            if x >= bx && x < bx + ui::dp(180) && y >= by && y < by + ui::dp(52) {
                return Action::RestartEngine;
            }
        }
        return Action::None;
    }

    if app.overlay == Overlay::Context {
        let (rx, ry, cw, ch) = ctx_rect(app);
        if x < rx || x >= rx + cw || y < ry || y >= ry + ch {
            return Action::CloseOverlay;
        }
        let idx = (y - ry - ui::dp(8)) / ui::dp(48);
        return context_items(app)
            .get(idx as usize)
            .map(|it| it.2)
            .unwrap_or(Action::None);
    }

    if app.kb == KbTarget::Omnibox {
        ui::kb_layout(app.kb_page, ui::dp(24), true);
        let kb_top = ui::kb_top();
        if y >= kb_top {
            if app.kb_clip_open {
                return Action::KbClip(ui::kb_clip_tap(
                    app.kb_clip_offset as i32, x, y));
            }
            let tool = ui::kb_tool_hit(x, y);
            if tool >= 0 {
                return Action::KbTool(tool);
            }
            let a = ui::kb_hit(app.kb_page, x, y);
            if a != ui::KbKey::None {
                return Action::Kb(a);
            }
            return Action::None;
        }
        let sy = ui::status_h();
        if y < sy {
            return Action::None;
        }
        let input = (ui::dp(12), sy + ui::dp(8), ui::w() - ui::dp(24), ui::dp(48));
        if inside(
            (input.0 + input.2 - ui::dp(44), input.1, ui::dp(44), input.3),
            x,
            y,
        ) {
            return Action::EditClear;
        }
        let mys = input.1 + input.3 + ui::dp(6);
        let sugg = core::suggestions(&app.store, &app.url_text);
        for i in 0..sugg.len() {
            let ry = mys + i as i32 * ui::dp(56);
            if ry + ui::dp(56) > kb_top {
                break;
            }
            if x >= ui::dp(12) && x < ui::w() - ui::dp(12) && y >= ry && y < ry + ui::dp(56) {
                return Action::Suggestion(i);
            }
        }
        let qy = mys;
        if sugg.is_empty() && !app.url_text.is_empty() && y >= qy && y < qy + ui::dp(56) {
            return Action::EditGo;
        }
        return Action::None;
    }

    if app.kb == KbTarget::Page {
        ui::kb_layout(app.kb_page, ui::dp(24), true);
        let kb_top = ui::kb_top();
        if y >= kb_top {
            if app.kb_clip_open {
                return Action::KbClip(ui::kb_clip_tap(
                    app.kb_clip_offset as i32, x, y));
            }
            let tool = ui::kb_tool_hit(x, y);
            if tool >= 0 {
                return Action::KbTool(tool);
            }
            let a = ui::kb_hit(app.kb_page, x, y);
            if a != ui::KbKey::None {
                return Action::Kb(a);
            }
            return Action::None;
        }
    }

    if app::youtube_mode() && !app::video_mode() {
        let bar_top = ui::h() - app::toolbar_h();
        if y >= bar_top {
            let third = (ui::w() / 3).max(1);
            return if x < third {
                Action::YtBack
            } else if x < 2 * third {
                Action::YtHome
            } else {
                Action::YtReload
            };
        }
        // Page taps are handled by main.rs once hit() returns None.
        return Action::None;
    }

    // Fullscreen: no toolbar to hit — every tap belongs to the page
    // (player controls), including the strip the toolbar used to occupy.
    if app.is_fullscreen() && app.overlay == Overlay::None {
        return Action::None;
    }

    match app.overlay {
        Overlay::Tabs => {
            if inside(tabs_search_rect(), x, y) {
                return Action::EditOmnibox;
            }
            if inside(tabs_more_rect(), x, y) {
                return Action::Menu;
            }
            if inside(tabs_new_rect(), x, y) {
                return Action::NewTab;
            }
            if inside(tabs_done_rect(), x, y) {
                return Action::CloseOverlay;
            }
            for i in 0..app.tabs.len().min(6) {
                if inside(tabs_close_rect(i), x, y) {
                    return Action::TabClose(i);
                }
                if inside(tabs_grid(i), x, y) {
                    return Action::TabActivate(i);
                }
            }
            return Action::CloseOverlay;
        }
        Overlay::Menu => {
            if y < menu_y() {
                return Action::CloseOverlay;
            }
            let quick = [
                Action::MenuHistory,
                Action::MenuDownloads,
                Action::MenuBookmarks,
                Action::HistClear,
            ];
            for (i, act) in quick.iter().enumerate() {
                if inside(menu_quick_rect(i), x, y) {
                    return *act;
                }
            }
            let cards = [
                Action::NewTab,
                Action::MenuBookmark,
                Action::MenuHome,
                Action::MenuReload,
            ];
            for (i, act) in cards.iter().enumerate() {
                if inside(menu_card_rect(i), x, y) {
                    return *act;
                }
            }
            if inside(menu_toggle_rect(), x, y) {
                return Action::MenuDesktop;
            }
            if inside(menu_list_rect(0), x, y) {
                return Action::MenuCloseTab;
            }
            if inside(menu_list_rect(1), x, y) {
                return Action::About;
            }
            if inside(menu_settings_rect(), x, y) {
                return Action::MenuSettings;
            }
            return Action::None;
        }
        Overlay::Context => {
            let (rx, ry, cw, ch) = ctx_rect(app);
            if x < rx || x >= rx + cw || y < ry || y >= ry + ch {
                return Action::CloseOverlay;
            }
            let idx = (y - ry - ui::dp(8)) / ui::dp(48);
            return context_items(app)
                .get(idx as usize)
                .map(|it| it.2)
                .unwrap_or(Action::None);
        }
        Overlay::Bookmarks => {
            if inside(page_close_rect(), x, y) {
                return Action::CloseOverlay;
            }
            let n = app.store.bookmarks.len().min(7);
            for i in 0..n {
                let (_, ry, _, rh) = sheet_row(i);
                if y >= ry && y < ry + rh {
                    if x >= ui::w() - ui::dp(64) {
                        return Action::BmDel(i);
                    }
                    return Action::BmOpen(i);
                }
            }
            return Action::None;
        }
        Overlay::History => {
            if inside(page_close_rect(), x, y) {
                return Action::CloseOverlay;
            }
            if y >= ui::h() - ui::dp(100) && x < ui::w() / 2 {
                return Action::HistClear;
            }
            let n = app.store.history.len();
            let y0 = sheet_list_y() + ui::dp(34);
            for i in 0..n.min(6) {
                let ry = y0 + i as i32 * ui::dp(72);
                if y >= ry && y < ry + ui::dp(72) {
                    if x >= ui::w() - ui::dp(64) {
                        return Action::HistDel(n - 1 - i);
                    }
                    return Action::HistOpen(n - 1 - i);
                }
            }
            return Action::None;
        }
        Overlay::Downloads => {
            if inside(page_close_rect(), x, y) {
                return Action::CloseOverlay;
            }
            if inside(dl_clear_rect(), x, y) {
                return Action::DlClear;
            }
            let order = app.downloads.ordered_indices();
            for pos in 0..order.len().min(6) {
                let (rx, ry, rw, rh) = dl_row_rect(pos);
                if y >= ry && y < ry + rh {
                    let idx = order[pos];
                    let active = app
                        .downloads
                        .get(idx)
                        .map(|d| d.state.is_active())
                        .unwrap_or(false);
                    if x >= rx + rw - ui::dp(64) {
                        return if active {
                            Action::DlCancel(idx)
                        } else {
                            Action::DlDel(idx)
                        };
                    }
                    if !active {
                        return Action::DlOpen(idx);
                    }
                    return Action::None;
                }
            }
            return Action::None;
        }
        Overlay::Settings => {
            if inside(page_close_rect(), x, y) {
                return Action::CloseOverlay;
            }
            let y0 = ui::status_h() + ui::dp(100);
            if y >= y0 {
                let idx = (y - y0) / ui::dp(60);
                return match idx {
                    0 => Action::SetEngine,
                    1 => Action::SetTheme,
                    2 => Action::SetSuggest,
                    3 => Action::HistClear,
                    4 => Action::CookiesClear,
                    5 => Action::CacheClear,
                    6 => Action::About,
                    7 => Action::MenuBookmarks,
                    8 => Action::SetDlDir,
                    _ => Action::None,
                };
            }
            return Action::None;
        }
        Overlay::About => {
            if inside(page_close_rect(), x, y) {
                return Action::CloseOverlay;
            }
            return Action::None;
        }
        Overlay::None => {}
    }

    if app.is_home() {
        let ty = ntp_top_y();
        if y >= ty && y < ty + ui::dp(36) {
            if x >= ui::w() - ntp_pad() - ui::dp(80) && x < ui::w() - ntp_pad() - ui::dp(44) {
                return Action::MenuSettings;
            }
            if x >= ui::w() - ntp_pad() - ui::dp(122) && x < ui::w() - ntp_pad() - ui::dp(86) {
                return Action::Tabs;
            }
        }
        if inside(ntp_search(), x, y) {
            return Action::EditOmnibox;
        }
        let count = app.store.shortcuts.len().min(7);
        for i in 0..count {
            if inside(ntp_shortcut(i), x, y) {
                return Action::Shortcut(i);
            }
        }
        if count < 8 && inside(ntp_shortcut(count.min(7)), x, y) {
            return Action::EditOmnibox;
        }
        if inside(ntp_recent(), x, y) {
            if app.store.history.is_empty() {
                return Action::EditOmnibox;
            }
            return Action::RecentOpen(0);
        }
        if y >= ntp_toolbar_top() {
            let slot = (x / (ui::w() / 5).max(1)).clamp(0, 4);
            return match slot {
                0 => Action::Back,
                1 => Action::Forward,
                2 => Action::EditOmnibox,
                3 => Action::Tabs,
                _ => Action::Menu,
            };
        }
        return Action::None;
    }

    if y >= toolbar_top() {
        if inside(chrome_search_rect(), x, y) {
            return Action::EditOmnibox;
        }
        let slot = (x / (ui::w() / 5).max(1)).clamp(0, 4);
        return match slot {
            0 => Action::Back,
            1 => Action::Forward,
            2 => Action::EditOmnibox,
            3 => Action::Tabs,
            _ => Action::Menu,
        };
    }

    Action::None
}

/// y in the content area means the tap goes to the page.
pub fn in_content(x: i32, y: i32) -> bool {
    let _ = x;
    y >= app::content_y() && y < toolbar_top()
}
