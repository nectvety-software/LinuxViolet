//! Drawing and hit-testing for every Nova Browser screen.

use browser_core as core;
use browser_ui as ui;

use crate::app::{self, App, KbTarget, Overlay};

#[derive(Clone, Copy, PartialEq)]
pub enum Action {
    None,
    Stop,
    Reload,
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
    CtxNewTab,
    CtxCopy,
    CtxShare,
    CtxSearch,
    CtxReload,
    CtxBookmark,
    MenuDownloads,
    DlDel(usize),
    DlOpen(usize),
    SetDlDir,
    EditClear,
    EditGo,
    Suggestion(usize),
    YtBack,
    YtHome,
    YtReload,
}

fn pal(app: &App) -> ui::Palette { app.pal() }

fn row_h() -> i32 { ui::dp(64) }

// ---------------- chrome ----------------

fn toolbar_top() -> i32 { app::content_y() - app::toolbar_h() }

fn ob_rect() -> (i32, i32, i32, i32) {
    let x = ui::dp(12);
    let y = toolbar_top() + ui::dp(8);
    let h = ui::dp(40);
    let w = ui::w() - x - ui::dp(12) - ui::dp(40) - ui::dp(8) - ui::dp(40);
    (x, y, w, h)
}
fn ob_right_rect() -> (i32, i32, i32, i32) {
    let (x, y, w, h) = ob_rect();
    (x + w - h, y, h, h)
}
fn tabcount_rect() -> (i32, i32, i32, i32) {
    let (ox, oy, ow, _) = ob_rect();
    (ox + ow + ui::dp(8), oy, ui::dp(40), ui::dp(40))
}
fn menu_rect() -> (i32, i32, i32, i32) {
    let (tx, ty, _, _) = tabcount_rect();
    (tx + ui::dp(40) + ui::dp(8), ty, ui::dp(40), ui::dp(40))
}

fn ntp_search() -> (i32, i32, i32, i32) {
    let pad = ui::dp(16);
    (pad, app::content_y() + ui::dp(76), ui::w() - 2 * pad, ui::dp(48))
}
fn ntp_shortcut(i: usize) -> (i32, i32, i32, i32) {
    let pad = ui::dp(16);
    let gap = ui::dp(8);
    let cols = 4;
    let cw = (ui::w() - 2 * pad - (cols - 1) * gap) / cols;
    let gy = app::content_y() + ui::dp(144);
    let col = i as i32 % cols;
    let row = i as i32 / cols;
    (pad + col * (cw + gap), gy + row * ui::dp(92), cw, ui::dp(88))
}
fn ntp_recent(i: usize) -> (i32, i32, i32, i32) {
    let pad = ui::dp(16);
    let y0 = app::content_y() + ui::dp(374);
    (pad, y0 + i as i32 * ui::dp(72), ui::w() - 2 * pad, ui::dp(64))
}
fn ntp_recent_rows() -> usize {
    let y0 = app::content_y() + ui::dp(374);
    let avail = ui::h() - ui::dp(8) - y0;
    (avail / ui::dp(72)).clamp(0, 5) as usize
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
    let p = pal(app);
    let w = ui::w();
    let sy = toolbar_top();
    ui::fill(0, sy, w, app::toolbar_h(), p.surface);
    // Omnibox: a rounded Chrome search/address pill.
    let (ox, oy, ow, oh) = ob_rect();
    ui::rrect(ox, oy, ow, oh, oh / 2, p.surface2);
    let t = app.active_tab();
    let url = t.map(|t| t.url.clone()).unwrap_or_default();
    let secure = url.starts_with("https://");
    let icon = if app.is_home() || url.starts_with("about:") {
        "search"
    } else if secure {
        "lock"
    } else {
        "globe"
    };
    ui::icons::draw(icon, ox + ui::dp(12), oy + (oh - ui::dp(20)) / 2, ui::dp(20), p.text2);
    let shown = if app.is_home() {
        "Tìm kiếm hoặc nhập URL".to_string()
    } else {
        let mut s = url.clone();
        if let Some(pos) = s.find("://") { s = s[pos + 3..].to_string(); }
        s
    };
    let col = if app.is_home() { p.text2 } else { p.text };
    let max = ow - ui::dp(12) - ui::dp(24) - oh;
    ui::text(ox + ui::dp(42), oy + (oh - ui::text_h(2)) / 2, 2, col,
             &ui::truncate(2, &shown, max));

    let (rx, ry, rw, rh) = ob_right_rect();
    let loading = t.map(|t| t.loading).unwrap_or(false);
    ui::icons::draw(if loading { "stop" } else { "reload" },
                    rx + (rw - ui::dp(22)) / 2, ry + (rh - ui::dp(22)) / 2,
                    ui::dp(22), p.text2);

    // Tab counter: a filled rounded square with the number inside.
    let (tx, ty, tw, th) = tabcount_rect();
    ui::rrect(tx, ty, tw, th, ui::dp(12), p.surface2);
    let n = app.tabs.len().max(1).to_string();
    let nw = ui::textw(2, &n);
    let ncol = if app.tabs.len() > 1 { p.accent } else { p.text };
    ui::text(tx + (tw - nw) / 2, ty + (th - ui::text_h(2)) / 2, 2, ncol, &n);

    let (mx, my, mw, mh) = menu_rect();
    ui::icons::draw("more", mx + (mw - ui::dp(24)) / 2, my + (mh - ui::dp(24)) / 2,
                    ui::dp(24), p.text);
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
    let p = pal(app);
    let w = ui::w();
    let cy = app::content_y();
    ui::fill(0, cy, w, app::content_h(), p.bg);

    // Chrome-style pinwheel mark.
    draw_chrome_logo(w / 2, cy + ui::dp(36), ui::dp(24));

    // Search pill.
    let (sx, sy2, sw2, sh) = ntp_search();
    ui::rrect(sx, sy2, sw2, sh, sh / 2, p.surface2);
    ui::icons::draw("search", sx + ui::dp(14), sy2 + (sh - ui::dp(22)) / 2,
                    ui::dp(22), p.text2);
    ui::text(sx + ui::dp(46), sy2 + (sh - ui::text_h(2)) / 2, 2, p.text2,
             "Tìm kiếm hoặc nhập URL");

    // Shortcuts: squircle tiles, Chrome Android's most-visited grid.
    for (i, sc) in app.store.shortcuts.iter().enumerate().take(8) {
        let (x, y, cw, _) = ntp_shortcut(i);
        let d = ui::dp(48);
        let cxx = x + cw / 2;
        ui::rrect(cxx - d / 2, y + ui::dp(28) - d / 2, d, d, ui::dp(14),
                  ui::mix(sc.color, if p.dark { 0x000000 } else { 0xffffff }, 35));
        let letter: String = sc.title.chars().next().unwrap_or('?').to_string();
        let lw2 = ui::textw(3, &letter);
        ui::text(cxx - lw2 / 2, y + ui::dp(28) - ui::dp(24), 3, 0xffffff, &letter);
        let label = ui::truncate(2, &sc.title, cw - ui::dp(2));
        let tw = ui::textw(2, &label);
        ui::text(x + (cw - tw) / 2, y + ui::dp(62), 2, p.text, &label);
    }

    // Recent pages.
    let rows = ntp_recent_rows();
    let hist: Vec<&core::HistoryEntry> = app.store.history.iter().rev().take(rows).collect();
    let hx = ui::dp(20);
    let hy = app::content_y() + ui::dp(374) - ui::dp(30);
    if !hist.is_empty() {
        ui::text(hx, hy, 2, p.text2, "Trang gần đây");
    }
    for (i, e) in hist.iter().enumerate() {
        let (x, y, wd, hh) = ntp_recent(i);
        ui::rrect(x, y, wd, hh, ui::dp(12), p.surface2);
        ui::icons::draw("globe", x + ui::dp(14), y + (hh - ui::dp(24)) / 2,
                        ui::dp(24), p.accent);
        let max = wd - ui::dp(56);
        ui::text(x + ui::dp(48), y + ui::dp(8), 2, p.text,
                 &ui::truncate(2, if e.title.is_empty() { &e.url } else { &e.title }, max));
        ui::text(x + ui::dp(48), y + ui::dp(34), 1, p.text2,
                 &ui::truncate(1, &e.url, max));
    }
    if hist.is_empty() {
        ui::text(hx, hy + ui::dp(30), 1, p.text2,
                 "Trang bạn truy cập sẽ xuất hiện ở đây.");
    }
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
            ui::text((ui::w() - mw) / 2, cy + ch / 2 + ui::dp(30), 2, p.text2, msg);
        } else {
            let msg = t.failed.clone().unwrap_or_else(|| "Chưa có nội dung".into());
            let mw = ui::textw(2, &msg);
            ui::text((ui::w() - mw) / 2, cy + ch / 2, 2, p.text2, &msg);
        }

        if t.loading {
            let bar_w = (ui::w() as f32 * 0.25) as i32;
            let phase = (app.spinner as i32 % 100) as f32 / 100.0;
            let bx = ((ui::w() + bar_w) as f32 * phase) as i32 - bar_w;
            ui::fill(bx.max(0), cy, bar_w.min(ui::w() - bx.max(0)), ui::dp(3), p.accent);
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
    let pad = ui::dp(12);
    let gap = ui::dp(10);
    let cw = (ui::w() - 2 * pad - gap) / 2;
    let ch = ui::dp(190);
    let y0 = ui::status_h() + ui::dp(64);
    let col = i as i32 % 2;
    let row = i as i32 / 2;
    (pad + col * (cw + gap), y0 + row * (ch + gap), cw, ch)
}
fn tabs_close_rect(i: usize) -> (i32, i32, i32, i32) {
    let (x, y, cw, _) = tabs_grid(i);
    (x + cw - ui::dp(34), y + ui::dp(5), ui::dp(30), ui::dp(30))
}

pub fn draw_tabs(app: &App) {
    let p = pal(app);
    ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    let sy = ui::status_h();
    ui::text(ui::dp(16), sy + ui::dp(14), 3, p.text, "Thẻ");
    let n = app.tabs.len().to_string();
    ui::text(ui::dp(16) + ui::textw(3, "Thẻ") + ui::dp(8), sy + ui::dp(22), 2, p.text2, &n);
    ui::icons::draw("close", ui::w() - ui::dp(52), sy + ui::dp(8), ui::dp(40), p.text);
    ui::icons::draw("plus", ui::w() - ui::dp(104), sy + ui::dp(8), ui::dp(40), p.accent);

    for (i, t) in app.tabs.iter().enumerate() {
        if i >= 6 { break }
        let (x, y, cw, ch) = tabs_grid(i);
        ui::rrect(x, y, cw, ch, ui::dp(12), p.surface);
        if i == app.active {
            ui::rrect_out(x, y, cw, ch, ui::dp(12), 2, p.accent);
        }
        match &t.icon {
            Some((rgba, iw, ih)) => ui::blit_rgba(
                x + ui::dp(8), y + ui::dp(8), ui::dp(18), ui::dp(18), rgba, *iw, *ih),
            None => ui::icons::draw("globe", x + ui::dp(8), y + ui::dp(8), ui::dp(18), p.accent),
        }
        let title = if t.title.is_empty() { "Thẻ mới" } else { &t.title };
        ui::text(x + ui::dp(30), y + ui::dp(9), 2, p.text,
                 &ui::truncate(2, title, cw - ui::dp(56)));
        let (cx, cy, cw2, ch2) = tabs_close_rect(i);
        ui::icons::draw("close", cx + (cw2 - ui::dp(20)) / 2,
                        cy + (ch2 - ui::dp(20)) / 2, ui::dp(20), p.text2);

        let py = y + ui::dp(38);
        let ph = ch - ui::dp(44);
        if let Some((rgb, fw, fh)) = &t.frame {
            ui::blit(x + ui::dp(6), py, cw - ui::dp(12), ph, rgb, *fw, *fh);
        } else {
            ui::rrect(x + ui::dp(6), py, cw - ui::dp(12), ph, ui::dp(8), p.surface2);
            let mut u = t.url.clone();
            if let Some(pos) = u.find("://") { u = u[pos + 3..].to_string(); }
            ui::text(x + ui::dp(14), py + ui::dp(12), 1, p.text2,
                     &ui::truncate(1, &u, cw - ui::dp(28)));
        }
    }
}

pub fn draw_menu(app: &App) {
    let p = pal(app);
    let w = ui::w();
    let sh = menu_h();
    let y = ui::h() - sh;
    ui::fill(0, 0, w, y, ui::mix(p.bg, 0x000000, 55));
    ui::rrect(0, y, w, sh, ui::dp(16), p.surface);
    ui::fill(0, y + ui::dp(16), w, sh - ui::dp(16), p.surface);
    ui::rrect(w / 2 - ui::dp(16), y + ui::dp(8), ui::dp(32), ui::dp(4),
              ui::dp(2), p.surface3);

    let items: Vec<(&str, String)> = vec![
        ("home", "Trang chủ".into()),
        (if app.is_bookmarked() { "star_on" } else { "star" }, if app.is_bookmarked() { "Bỏ đánh dấu trang" } else { "Đánh dấu trang" }.into()),
        ("bookmark", "Dấu trang".into()),
        ("history", "Lịch sử".into()),
        ("download", "Tải xuống".into()),
        ("settings", "Cài đặt".into()),
        ("desktop", if app.store.desktop { "Chế độ máy tính: Bật".into() } else { "Chế độ máy tính: Tắt".into() }),
        ("reload", "Tải lại trang".into()),
        ("close", "Đóng thẻ".into()),
    ];
    let y0 = y + ui::dp(24);
    for (i, (icon, label)) in items.iter().enumerate() {
        let ry = y0 + i as i32 * ui::dp(56);
        if i == 8 {
            ui::fill(ui::dp(16), ry, w - ui::dp(32), 1, p.border);
        }
        ui::icons::draw(icon, ui::dp(24), ry + ui::dp(16), ui::dp(24), p.text2);
        ui::text(ui::dp(64), ry + ui::dp(18), 2, p.text, label);
    }
}

fn menu_h() -> i32 { ui::dp(548) }

// ---------------- long-press context sheet ----------------

pub fn context_items(app: &App) -> Vec<(&'static str, String, Action)> {
    let mut v: Vec<(&'static str, String, Action)> = Vec::new();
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
        if app.is_bookmarked() { "star_on" } else { "star" },
        if app.is_bookmarked() { "Bỏ dấu trang" } else { "Lưu dấu trang" }.into(),
        Action::CtxBookmark,
    ));
    v
}

fn ctx_rect(app: &App) -> (i32, i32, i32, i32) {
    let n = context_items(app).len() as i32;
    let row = ui::dp(48);
    let cw = (ui::w() - ui::dp(32)).min(ui::dp(300));
    let ch = n * row + 2 * ui::dp(8);
    let x = (app.ctx_x - cw / 2).clamp(ui::dp(16), ui::w() - cw - ui::dp(16));
    let y = (app.ctx_y - ch / 2)
        .clamp(ui::status_h() + ui::dp(8), ui::h() - ui::dp(28) - ch);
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
        ui::text(x + ui::dp(46), ry + (ui::dp(48) - ui::text_h(2)) / 2, 2, os.text, label);
    }
}

fn page_header(p: &ui::Palette, title: &str) {
    let sy = ui::status_h();
    ui::fill(0, 0, ui::w(), sy + ui::dp(56), p.surface);
    ui::icons::draw("back", ui::dp(8), sy + ui::dp(8), ui::dp(40), p.text);
    ui::text(ui::dp(56), sy + ui::dp(14), 3, p.text, title);
}

pub fn draw_bookmarks(app: &App) {
    let p = pal(app);
    ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    page_header(&p, "Dấu trang");
    let y0 = ui::status_h() + ui::dp(64);
    if app.store.bookmarks.is_empty() {
        ui::text(ui::dp(20), y0 + ui::dp(20), 2, p.text2, "Chưa có dấu trang.");
        return;
    }
    for (i, b) in app.store.bookmarks.iter().enumerate().take(11) {
        let y = y0 + i as i32 * row_h();
        ui::icons::draw("star_on", ui::dp(20), y + ui::dp(16), ui::dp(24), p.accent);
        let max = ui::w() - ui::dp(120);
        ui::text(ui::dp(56), y + ui::dp(10), 2, p.text, &ui::truncate(2, &b.title, max));
        ui::text(ui::dp(56), y + ui::dp(36), 1, p.text2, &ui::truncate(1, &b.url, max));
        ui::icons::draw("close", ui::w() - ui::dp(52), y + ui::dp(14), ui::dp(36), p.text2);
        ui::fill(ui::dp(56), y + row_h() - 1, ui::w() - ui::dp(72), 1, p.border);
    }
}

pub fn draw_history(app: &App) {    let p = pal(app);
    ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    page_header(&p, "Lịch sử");
    let sy = ui::status_h();
    if !app.store.history.is_empty() {
        ui::text(ui::w() - ui::dp(152), sy + ui::dp(20), 2, p.accent, "Xoá tất cả");
    }
    let y0 = sy + ui::dp(64);
    if app.store.history.is_empty() {
        ui::text(ui::dp(20), y0 + ui::dp(20), 2, p.text2, "Lịch sử trống.");
        return;
    }
    let items: Vec<&core::HistoryEntry> = app.store.history.iter().rev().take(11).collect();
    for (i, e) in items.iter().enumerate() {
        let y = y0 + i as i32 * row_h();
        ui::icons::draw("clock", ui::dp(20), y + ui::dp(16), ui::dp(24), p.text2);
        let max = ui::w() - ui::dp(120);
        let title = if e.title.is_empty() { &e.url } else { &e.title };
        ui::text(ui::dp(56), y + ui::dp(10), 2, p.text, &ui::truncate(2, title, max));
        let ago = ago(e.ts);
        ui::text(ui::dp(56), y + ui::dp(36), 1, p.text2,
                 &ui::truncate(1, &format!("{}  ·  {}", e.url, ago), max));
        ui::icons::draw("close", ui::w() - ui::dp(52), y + ui::dp(14), ui::dp(36), p.text2);
        ui::fill(ui::dp(56), y + row_h() - 1, ui::w() - ui::dp(72), 1, p.border);
    }
}

pub fn draw_downloads(app: &App) {
    let p = pal(app);
    ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    page_header(&p, "Tải xuống");
    let y0 = ui::status_h() + ui::dp(64);
    let files = app::list_downloads(&app.store.dl_dir);
    if files.is_empty() {
        ui::text(ui::dp(20), y0 + ui::dp(20), 2, p.text2, "Chưa có tệp tải xuống.");
        return;
    }
    for (i, (name, size)) in files.iter().enumerate().take(11) {
        let y = y0 + i as i32 * row_h();
        ui::icons::draw("download", ui::dp(20), y + ui::dp(16), ui::dp(24), p.accent);
        let max = ui::w() - ui::dp(120);
        ui::text(ui::dp(56), y + ui::dp(10), 2, p.text, &ui::truncate(2, name, max));
        let kb = size / 1024;
        let sub = if kb >= 1024 { format!("{} MB", kb / 1024) } else { format!("{} KB", kb) };
        ui::text(ui::dp(56), y + ui::dp(36), 1, p.text2, &sub);
        ui::icons::draw("close", ui::w() - ui::dp(52), y + ui::dp(14), ui::dp(36), p.text2);
        ui::fill(ui::dp(56), y + row_h() - 1, ui::w() - ui::dp(72), 1, p.border);
    }
}

fn ago(ts: u64) -> String {    let now = core::now();
    if ts == 0 || now < ts { return String::new() }
    let d = now - ts;
    if d < 60 { "vừa xong".into() }
    else if d < 3600 { format!("{} phút trước", d / 60) }
    else if d < 86400 { format!("{} giờ trước", d / 3600) }
    else { format!("{} ngày trước", d / 86400) }
}

pub fn draw_settings(app: &App) {
    let p = pal(app);
    ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    page_header(&p, "Cài đặt");

    let dl_label = core::DL_DIRS
        .iter()
        .find(|(_, p)| *p == app.store.dl_dir)
        .map(|(n, _)| *n)
        .unwrap_or("Chung");
    let rows: [(&str, String, &str); 9] = [
        ("search", "Công cụ tìm kiếm".into(), core::ENGINES[app.store.engine.min(3)].0),
        ("settings", "Giao diện".into(), app.store.theme.label().into()),
        ("suggest", "Gợi ý tìm kiếm".into(), if app.store.suggest { "Bật" } else { "Tắt" }.into()),
        ("history", "Xoá lịch sử".into(), ""),
        ("close", "Xoá cookie".into(), ""),
        ("reload", "Xoá bộ nhớ đệm".into(), ""),
        ("warn", "Giới thiệu Nova Browser".into(), ""),
        ("star", "Dấu trang".into(), ""),
        ("download", "Vị trí tải xuống".into(), dl_label),
    ];
    let y0 = ui::status_h() + ui::dp(64);
    ui::rrect(ui::dp(12), y0, ui::w() - ui::dp(24),
              rows.len() as i32 * ui::dp(60), ui::dp(12), p.surface);
    for (i, (icon, label, value)) in rows.iter().enumerate() {
        let y = y0 + i as i32 * ui::dp(60);
        ui::icons::draw(icon, ui::dp(24), y + ui::dp(18), ui::dp(24), p.text2);
        ui::text(ui::dp(64), y + ui::dp(18), 2, p.text, label);
        if !value.is_empty() {
            let tw = ui::textw(2, value);
            ui::text(ui::w() - ui::dp(24) - tw, y + ui::dp(18), 2, p.text2, value);
        } else {
            ui::icons::draw("chevright", ui::w() - ui::dp(40), y + ui::dp(20),
                            ui::dp(20), p.text2);
        }
        if i + 1 < rows.len() {
            ui::fill(ui::dp(64), y + ui::dp(59), ui::w() - ui::dp(88), 1, p.border);
        }
    }
    ui::text(ui::dp(24), y0 + rows.len() as i32 * ui::dp(60) + ui::dp(20), 1, p.text2,
             "Nova Browser 0.1 · engine Chromium 158 · Rust");
}

pub fn draw_about(app: &App) {
    let p = pal(app);
    ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    page_header(&p, "Giới thiệu");
    let sy = ui::status_h();
    draw_chrome_logo(ui::w() / 2, sy + ui::dp(96), ui::dp(28));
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
        ui::text(ui::dp(24), sy + ui::dp(150) + i as i32 * ui::dp(28), 2,
                 if i == 0 { p.text } else { p.text2 }, l);
    }
}

pub fn draw_edit(app: &App) {
    let p = pal(app);
    let w = ui::w();
    let sy = ui::status_h();
    ui::kb_layout(app.kb_page, ui::dp(24), false);
    let kb_top = ui::kb_top();
    ui::fill(0, sy, w, kb_top - sy, p.bg);
    let input = (ui::dp(12), sy + ui::dp(8), w - ui::dp(24), ui::dp(48));
    ui::rrect(input.0, input.1, input.2, input.3, ui::dp(24), p.surface2);
    ui::icons::draw("search", input.0 + ui::dp(12), input.1 + ui::dp(12),
                    ui::dp(24), p.text2);
    let max = input.2 - ui::dp(90);
    let shown = ui::truncate(2, &app.url_text, max);
    let ty = input.1 + (input.3 - ui::text_h(2)) / 2;
    ui::text(input.0 + ui::dp(46), ty, 2, p.text, &shown);
    let tw = ui::textw(2, &shown);
    ui::fill(input.0 + ui::dp(46) + tw + ui::dp(2), ty,
             2, ui::text_h(2), p.accent);
    ui::icons::draw("close", input.0 + input.2 - ui::dp(36),
                    input.1 + ui::dp(14), ui::dp(22), p.text2);

    // suggestions
    let mut y = input.1 + input.3 + ui::dp(6);
    let sugg = core::suggestions(&app.store, &app.url_text);
    for (i, (title, url, bm)) in sugg.iter().enumerate() {
        if y + ui::dp(56) > kb_top { break }
        ui::icons::draw(if *bm { "star" } else { "clock" }, ui::dp(20),
                        y + ui::dp(16), ui::dp(22), p.text2);
        ui::text(ui::dp(56), y + ui::dp(8), 2, p.text,
                 &ui::truncate(2, title, w - ui::dp(80)));
        ui::text(ui::dp(56), y + ui::dp(34), 1, p.text2,
                 &ui::truncate(1, url, w - ui::dp(80)));
        ui::fill(ui::dp(56), y + ui::dp(55), w - ui::dp(72), 1, p.border);
        let _ = i;
        y += ui::dp(56);
    }
    if sugg.is_empty() && !app.url_text.is_empty() {
        let q = format!("Tìm \"{}\" bằng {}", app.url_text, core::ENGINES[app.store.engine].0);
        ui::icons::draw("search", ui::dp(20), y + ui::dp(14), ui::dp(22), p.accent);
        ui::text(ui::dp(56), y + ui::dp(16), 2, p.text,
                 &ui::truncate(2, &q, w - ui::dp(80)));
    }
}

// ---------------- toast ----------------

pub fn draw_toast(app: &App) {
    if app.toast.is_empty() { return }
    let p = pal(app);
    let s = 2;
    let tw = ui::textw(s, &app.toast);
    let pad = ui::dp(18);
    let bw = tw + 2 * pad;
    let bh = ui::dp(40);
    let x = (ui::w() - bw) / 2;
    let y = if app.kb == KbTarget::None {
        ui::h() - ui::dp(70)
    } else {
        ui::kb_layout(app.kb_page, ui::dp(24), false);
        ui::kb_top() - ui::dp(56)
    };
    ui::rrect(x, y, bw, bh, bh / 2, ui::mix(p.text, p.bg, 60));
    ui::text(x + pad, y + (bh - ui::text_h(s)) / 2, s, p.bg, &ui::truncate(s, &app.toast, bw - 2 * pad));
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
    ui::text((ui::w() - mw) / 2, ui::h() / 2 + ui::dp(54), 2, p.text2, msg);
    if !app.engine_err.is_empty() {
        let e = ui::truncate(2, &app.engine_err, ui::w() - ui::dp(60));
        let ew = ui::textw(2, &e);
        ui::text((ui::w() - ew) / 2, ui::h() / 2 + ui::dp(94), 2, p.danger, &e);
    }
    ui::status(p.text, p.text2);
}

// ---------------- hit testing ----------------

fn inside(r: (i32, i32, i32, i32), x: i32, y: i32) -> bool {
    x >= r.0 && x < r.0 + r.2 && y >= r.1 && y < r.1 + r.3
}

pub fn hit(app: &App, x: i32, y: i32) -> Action {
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

    if app.kb == KbTarget::Omnibox {
        ui::kb_layout(app.kb_page, ui::dp(24), false);
        let kb_top = ui::kb_top();
        if y >= kb_top {
            let a = ui::kb_hit(app.kb_page, x, y);
            if a != ui::KbKey::None {
                return Action::Kb(a);
            }
            return Action::None;
        }
        let sy = ui::status_h();
        if y < sy { return Action::None }
        let input = (ui::dp(12), sy + ui::dp(8), ui::w() - ui::dp(24), ui::dp(48));
        if inside((input.0 + input.2 - ui::dp(44), input.1, ui::dp(44), input.3), x, y) {
            return Action::EditClear;
        }
        let mys = input.1 + input.3 + ui::dp(6);
        let sugg = core::suggestions(&app.store, &app.url_text);
        for i in 0..sugg.len() {
            let ry = mys + i as i32 * ui::dp(56);
            if ry + ui::dp(56) > kb_top { break }
            if x >= ui::dp(12) && x < ui::w() - ui::dp(12) && y >= ry && y < ry + ui::dp(56) {
                return Action::Suggestion(i);
            }
        }
        let qy = mys;
        if sugg.is_empty() && !app.url_text.is_empty()
            && y >= qy && y < qy + ui::dp(56) {
            return Action::EditGo;
        }
        return Action::None;
    }

    if app.kb == KbTarget::Page {
        ui::kb_layout(app.kb_page, ui::dp(24), false);
        let kb_top = ui::kb_top();
        if y >= kb_top {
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
            let sy = ui::status_h();
            if inside((ui::w() - ui::dp(56), sy, ui::dp(48), ui::dp(56)), x, y) {
                return Action::CloseOverlay;
            }
            if inside((ui::w() - ui::dp(108), sy, ui::dp(48), ui::dp(56)), x, y) {
                return Action::NewTab;
            }
            for i in 0..app.tabs.len().min(6) {
                if inside(tabs_close_rect(i), x, y) { return Action::TabClose(i); }
                if inside(tabs_grid(i), x, y) { return Action::TabActivate(i); }
            }
            return Action::CloseOverlay;
        }
        Overlay::Menu => {
            let sh = menu_h();
            let y0 = ui::h() - sh;
            if y < y0 { return Action::CloseOverlay }
            if y < y0 + ui::dp(24) { return Action::None }
            let idx = (y - y0 - ui::dp(24)) / ui::dp(56);
            return match idx {
                0 => Action::MenuHome,
                1 => Action::MenuBookmark,
                2 => Action::MenuBookmarks,
                3 => Action::MenuHistory,
                4 => Action::MenuDownloads,
                5 => Action::MenuSettings,
                6 => Action::MenuDesktop,
                7 => Action::MenuReload,
                8 => Action::MenuCloseTab,
                _ => Action::None,
            };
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
            let sy = ui::status_h();
            if inside((ui::dp(8), sy + ui::dp(4), ui::dp(48), ui::dp(48)), x, y) {
                return Action::CloseOverlay;
            }
            let y0 = sy + ui::dp(64);
            for i in 0..app.store.bookmarks.len().min(11) {
                let ry = y0 + i as i32 * row_h();
                if y >= ry && y < ry + row_h() {
                    if x >= ui::w() - ui::dp(64) { return Action::BmDel(i) }
                    return Action::BmOpen(i);
                }
            }
            return Action::None;
        }
        Overlay::History => {
            let sy = ui::status_h();
            if inside((ui::dp(8), sy + ui::dp(4), ui::dp(48), ui::dp(48)), x, y) {
                return Action::CloseOverlay;
            }
            if inside((ui::w() - ui::dp(168), sy + ui::dp(4), ui::dp(160), ui::dp(48)), x, y) {
                return Action::HistClear;
            }
            let n = app.store.history.len();
            let y0 = sy + ui::dp(64);
            for i in 0..n.min(11) {
                let ry = y0 + i as i32 * row_h();
                if y >= ry && y < ry + row_h() {
                    if x >= ui::w() - ui::dp(64) { return Action::HistDel(n - 1 - i) }
                    return Action::HistOpen(n - 1 - i);
                }
            }
            return Action::None;
        }
        Overlay::Downloads => {
            let sy = ui::status_h();
            if inside((ui::dp(8), sy + ui::dp(4), ui::dp(48), ui::dp(48)), x, y) {
                return Action::CloseOverlay;
            }
            let y0 = sy + ui::dp(64);
            let n = app::list_downloads(&app.store.dl_dir).len();
            for i in 0..n.min(11) {
                let ry = y0 + i as i32 * row_h();
                if y >= ry && y < ry + row_h() {
                    if x >= ui::w() - ui::dp(64) {
                        return Action::DlDel(i);
                    }
                    return Action::DlOpen(i);
                }
            }
            return Action::None;
        }
        Overlay::Settings => {
            let sy = ui::status_h();
            if inside((ui::dp(8), sy + ui::dp(4), ui::dp(48), ui::dp(48)), x, y) {
                return Action::CloseOverlay;
            }
            let y0 = sy + ui::dp(64);
            let idx = (y - y0) / ui::dp(60);
            if y >= y0 {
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
            let sy = ui::status_h();
            if inside((ui::dp(8), sy + ui::dp(4), ui::dp(48), ui::dp(48)), x, y) {
                return Action::CloseOverlay;
            }
            return Action::None;
        }
        Overlay::None => {}
    }

    let sy = toolbar_top();
    if y < sy {
        return Action::None;
    }
    if y < app::content_y() {
        if inside(ob_right_rect(), x, y) {
            return if app.active_tab().map(|t| t.loading).unwrap_or(false) {
                Action::Stop
            } else {
                Action::Reload
            }
        }
        if inside(ob_rect(), x, y) { return Action::EditOmnibox }
        if inside(tabcount_rect(), x, y) { return Action::Tabs }
        if inside(menu_rect(), x, y) { return Action::Menu }
        return Action::None;
    }

    if app.is_home() {
        if inside(ntp_search(), x, y) { return Action::EditOmnibox }
        for i in 0..app.store.shortcuts.len().min(8) {
            if inside(ntp_shortcut(i), x, y) { return Action::Shortcut(i) }
        }
        let hist: Vec<&core::HistoryEntry> =
            app.store.history.iter().rev().take(ntp_recent_rows()).collect();
        for i in 0..hist.len() {
            if inside(ntp_recent(i), x, y) { return Action::RecentOpen(i) }
        }
        return Action::None;
    }

    Action::None
}

/// y in the content area means the tap goes to the page.
pub fn in_content(x: i32, y: i32) -> bool {
    let _ = x;
    y >= app::content_y()
}
