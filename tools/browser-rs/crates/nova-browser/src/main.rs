mod app;
mod media_session;
mod views;

use std::fs;
use std::io::Read;
use std::os::raw::c_int;
use std::os::unix::io::FromRawFd;
use std::sync::mpsc::{channel, Sender};
use std::thread;
use std::time::Instant;

use browser_core as core;
use browser_download::DownloadState;
use browser_engine::TabConn;
use browser_ui as ui;

use app::{App, KbTarget, Overlay};
use views::Action;

extern "C" {
    fn raise(sig: c_int) -> c_int;
    fn sync();
}

const SIGSTOP: c_int = 19;
const DBG: &str = "/opt/state/debug";

type BootOut = Result<(Vec<TabConn>, usize), String>;

enum Cmd {
    Exit,
    Home,
    Recents,
    Control,
    PrevApp,
    NextApp,
}

fn wait_handoff() {
    if let Ok(v) = std::env::var("NOVA_HANDOFF_FD") {
        if let Ok(fd) = v.parse::<i32>() {
            unsafe {
                let mut f = fs::File::from_raw_fd(fd);
                let mut b = [0u8; 1];
                let _ = f.read(&mut b);
            }
        }
    }
}

fn start_boot(st: &mut App, tx: Sender<BootOut>) {
    let urls = if st.youtube {
        vec![st.start_url.clone()]
    } else {
        st.store.session.urls.clone()
    };
    let active = if st.youtube {
        0
    } else {
        st.store.session.active
    };
    let desktop = st.store.desktop;
    let ev = st.events_tx.clone();
    st.browser_conn = None;
    st.engine_err.clear();
    st.startup = true;
    st.dirty = true;
    thread::spawn(move || {
        let r = browser_engine::boot(ev, &urls, active, desktop).map(|t| (t, active));
        let _ = tx.send(r);
    });
}

fn shell_suspend(dest: &str, st: &mut App) {
    let _ = fs::write("/opt/state/after_app", dest);
    unsafe {
        sync();
    }
    st.sync_session();
    st.sync_media();
    ui::save_backdrop();
    ui::release();
    unsafe {
        raise(SIGSTOP);
    }
    // Resumed by the shell (it released DRM before SIGCONT). Re-acquiring
    // the display can still lose a race with the shell's close animation,
    // so retry for a few seconds instead of exiting: a single failed init
    // here is what used to throw the browser out of Recents/Control Center.
    let mut ok = false;
    for _ in 0..60 {
        if ui::init() {
            ok = true;
            break;
        }
        thread::sleep(std::time::Duration::from_millis(50));
    }
    if !ok {
        std::process::exit(1);
    }
    // Drop touches queued during the suspend and forget any half-finished
    // pinch, then restart the screencast (Chromium pauses it while no
    // frames are acked, so the page would stay frozen after resume).
    ui::drain();
    st.reset_touch();
    if st.engine_ok {
        st.start_screencast(st.active);
    }
    st.dirty = true;
}

fn render(st: &App) {
    if st.startup {
        views::draw_splash(st);
        return;
    }
    if st.install_err.is_some() {
        views::draw_install_error(st);
        return;
    }
    if !st.installing.is_empty() {
        views::draw_install_progress(st);
        return;
    }
    // Fullscreen video: the page owns the panel. Chrome Android also
    // hides the system bars, so neither the toolbar nor the OS status
    // glyphs are painted (the volume HUD still overlays via nv_present).
    let fs = st.is_fullscreen() && st.overlay == Overlay::None && st.kb == KbTarget::None;
    if app::youtube_mode() {
        if !fs {
            views::draw_page(st);
            views::draw_youtube_bar(st);
        }
        if st.kb != KbTarget::None {
            ui::kb_layout(st.kb_page, ui::dp(24), true);
            if st.kb_clip_open {
                ui::kb_clip_draw(st.kb_clip_offset as i32);
            } else {
                ui::kb_draw(st.kb_page, st.kb_shift, st.kb_vi);
            }
        }
        if !st.toast.is_empty() {
            views::draw_toast(st);
        }
        if fs {
            return;
        }
        let p = st.pal();
        ui::status(p.text, p.text2);
        return;
    }
    if !fs {
        let p = st.pal();
        ui::fill(0, 0, ui::w(), ui::h(), p.bg);
    }
    if st.is_home() && !fs {
        views::draw_ntp(st);
    } else {
        views::draw_page(st);
    }
    if !fs && !st.is_home() && (st.overlay == Overlay::None || st.overlay == Overlay::Menu) {
        views::draw_chrome(st);
    }
    if st.overlay == Overlay::Context {
        views::draw_selection_handles(st);
    }
    match st.overlay {
        Overlay::Tabs => views::draw_tabs(st),
        Overlay::Menu => views::draw_menu(st),
        Overlay::Bookmarks => views::draw_bookmarks(st),
        Overlay::History => views::draw_history(st),
        Overlay::Settings => views::draw_settings(st),
        Overlay::About => views::draw_about(st),
        Overlay::Context => views::draw_context(st),
        Overlay::Downloads => views::draw_downloads(st),
        Overlay::None => {}
    }
    if st.kb == KbTarget::Omnibox {
        views::draw_edit(st);
    }
    if st.kb != KbTarget::None {
        ui::kb_layout(st.kb_page, ui::dp(24), true);
        if st.kb_clip_open {
            ui::kb_clip_draw(st.kb_clip_offset as i32);
        } else {
            ui::kb_draw(st.kb_page, st.kb_shift, st.kb_vi);
        }
    }
    if !st.toast.is_empty() {
        views::draw_toast(st);
    }
    if fs {
        return;
    }
    // The OS volume HUD is painted by nv_present itself (shared with every
    // app); drawing it here too would only paint the same pixels twice.
    if st.is_home() {
        ui::status(0xFFFFFF, 0xFFE8DC);
    } else if st.overlay != Overlay::None {
        ui::status(0xFFFFFF, 0xB8B8BC);
    } else {
        let p = st.pal();
        ui::status(p.text, p.text2);
    }
}

fn apply(st: &mut App, a: Action, btx: &Sender<BootOut>) -> Option<Cmd> {
    match a {
        Action::None => {}
        Action::Stop => st.stop(),
        Action::Reload => st.reload(),
        Action::Back => st.back(),
        Action::Forward => st.forward(),
        Action::YtBack => st.back(),
        Action::YtHome => {
            let home = st.start_url.clone();
            st.navigate_url(&home);
        }
        Action::YtReload => st.reload(),
        Action::RestartEngine => start_boot(st, btx.clone()),
        Action::EditOmnibox => {
            st.overlay = Overlay::None;
            st.kb = KbTarget::Omnibox;
            st.kb_page = 0;
            st.kb_shift = false;
            let cur = st.active_tab().map(|t| t.url.clone()).unwrap_or_default();
            st.url_text = if cur.starts_with("about:") {
                String::new()
            } else {
                cur
            };
            st.dirty = true;
        }
        Action::EditClear => {
            st.url_text.clear();
            st.dirty = true;
        }
        Action::EditGo => {
            let t = st.url_text.clone();
            st.kb = KbTarget::None;
            st.url_text.clear();
            st.navigate_text(&t);
        }
        Action::Suggestion(i) => {
            let sugg = core::suggestions(&st.store, &st.url_text);
            if let Some((_, url, _)) = sugg.get(i) {
                let u = url.clone();
                st.kb = KbTarget::None;
                st.url_text.clear();
                st.navigate_url(&u);
            }
        }
        Action::Tabs => {
            st.kb = KbTarget::None;
            st.overlay = Overlay::Tabs;
            st.dirty = true;
        }
        Action::Menu => {
            st.kb = KbTarget::None;
            st.overlay = Overlay::Menu;
            st.dirty = true;
        }
        Action::Shortcut(i) => {
            if let Some(sc) = st.store.shortcuts.get(i) {
                let u = sc.url.clone();
                st.navigate_url(&u);
            }
        }
        Action::RecentOpen(i) => {
            let url = st.store.history.iter().rev().nth(i).map(|e| e.url.clone());
            if let Some(u) = url {
                st.navigate_url(&u);
            }
        }
        Action::TabActivate(i) => {
            st.overlay = Overlay::None;
            st.activate(i);
        }
        Action::TabClose(i) => st.close_tab(i),
        Action::NewTab => {
            st.overlay = Overlay::None;
            st.new_tab();
        }
        Action::CloseOverlay => {
            st.overlay = Overlay::None;
            st.dirty = true;
        }
        Action::MenuHome => {
            st.overlay = Overlay::None;
            st.kb = KbTarget::None;
            st.navigate_url("about:blank");
        }
        Action::MenuReload => {
            st.overlay = Overlay::None;
            st.reload();
        }
        Action::MenuBookmark => {
            st.overlay = Overlay::None;
            st.toggle_bookmark();
        }
        Action::MenuBookmarks => {
            st.overlay = Overlay::Bookmarks;
            st.dirty = true;
        }
        Action::MenuHistory => {
            st.overlay = Overlay::History;
            st.dirty = true;
        }
        Action::MenuSettings => {
            st.overlay = Overlay::Settings;
            st.dirty = true;
        }
        Action::MenuDesktop => {
            st.overlay = Overlay::None;
            st.toggle_desktop();
        }
        Action::MenuCloseTab => {
            st.overlay = Overlay::None;
            let i = st.active;
            st.close_tab(i);
        }
        Action::BmOpen(i) => {
            let url = st.store.bookmarks.get(i).map(|b| b.url.clone());
            if let Some(u) = url {
                st.overlay = Overlay::None;
                st.navigate_url(&u);
            }
        }
        Action::BmDel(i) => {
            if i < st.store.bookmarks.len() {
                st.store.bookmarks.remove(i);
                st.store.save_bookmarks();
                st.toast("Đã xoá dấu trang");
                st.dirty = true;
            }
        }
        Action::HistOpen(i) => {
            let url = st.store.history.get(i).map(|e| e.url.clone());
            if let Some(u) = url {
                st.overlay = Overlay::None;
                st.navigate_url(&u);
            }
        }
        Action::HistDel(i) => {
            if i < st.store.history.len() {
                st.store.history.remove(i);
                st.store.save_history();
                st.dirty = true;
            }
        }
        Action::HistClear => st.clear_history(),
        Action::CacheClear => st.clear_cache(),
        Action::CookiesClear => st.clear_cookies(),
        Action::SetEngine => st.cycle_engine(),
        Action::SetTheme => st.cycle_theme(),
        Action::SetSuggest => {
            st.store.suggest = !st.store.suggest;
            st.store.save_settings();
            st.toast(if st.store.suggest {
                "Đã bật gợi ý"
            } else {
                "Đã tắt gợi ý"
            });
        }
        Action::About => {
            st.overlay = Overlay::About;
            st.dirty = true;
        }
        Action::Kb(a) => match a {
            ui::KbKey::Char(c) => {
                let c = if st.kb_shift && c.is_ascii_lowercase() {
                    st.kb_shift = false;
                    st.dirty = true;
                    c.to_ascii_uppercase()
                } else {
                    c
                };
                st.kb_char(c)
            }
            ui::KbKey::Shift => {
                st.kb_shift = !st.kb_shift;
                st.dirty = true;
            }
            ui::KbKey::Back => st.kb_backspace(),
            ui::KbKey::Page => {
                st.kb_page = if st.kb_page == 0 { 1 } else { 0 };
                st.dirty = true;
            }
            ui::KbKey::Lang => st.kb_toggle_vi(),
            ui::KbKey::Space => st.kb_char(' '),
            ui::KbKey::Enter => st.kb_enter(),
            ui::KbKey::Emoji => st.toast("Chưa có font emoji"),
            ui::KbKey::Globe => st.toast("Chỉ hỗ trợ tiếng Anh và tiếng Việt"),
            ui::KbKey::None => {}
        },
        Action::KbTool(i) => {
            if i == 5 {
                st.kb_clip_toggle();
            }
        }
        Action::KbClip(code) => st.kb_clip_action(code),
        Action::CtxPaste => st.ctx_paste(),
        Action::CtxNewTab => st.ctx_new_tab(),
        Action::CtxSaveImage => st.ctx_save_image(),
        Action::CtxCopyImage => st.ctx_copy_image(),
        Action::CtxCopy => {
            st.ctx_copy();
            st.overlay = Overlay::None;
        }
        Action::CtxShare => {
            st.ctx_share();
            st.overlay = Overlay::None;
        }
        Action::CtxSearch => st.ctx_search(),
        Action::CtxReload => {
            st.overlay = Overlay::None;
            st.reload();
        }
        Action::CtxBookmark => {
            st.overlay = Overlay::None;
            st.toggle_bookmark();
        }
        Action::MenuDownloads => {
            st.overlay = Overlay::Downloads;
            st.dirty = true;
        }
        Action::DlDel(i) => {
            let removable = st
                .downloads
                .get(i)
                .map(|d| !d.state.is_active())
                .unwrap_or(false);
            if removable {
                st.dl_delete_index(i);
            }
        }
        Action::DlOpen(i) => {
            let done = st
                .downloads
                .get(i)
                .map(|d| d.state == DownloadState::Completed)
                .unwrap_or(false);
            if !done {
                return None;
            }
            let name = st.downloads.get(i).unwrap().filename.clone();
            if let Some(path) = st.dl_path_of(i) {
                if name.ends_with(".qeapp") || name.ends_with(".vqea") {
                    // Verify/extract off the UI thread; EngEvent::InstallResult
                    // drives the progress or the full error screen.
                    st.start_install(&path, &name);
                } else {
                    st.toast(&path);
                }
                st.dirty = true;
            }
        }
        Action::DlCancel(i) => st.dl_cancel(i),
        Action::DlClear => st.dl_clear_finished(),
        Action::SetDlDir => st.dl_dir_cycle(),
        Action::InstallClose => st.dismiss_install_error(),
        Action::InstallRetry => st.retry_install(),
    }
    None
}

fn tap(st: &mut App, x: i32, y: i32, btx: &Sender<BootOut>) -> Option<Cmd> {
    let a = views::hit(st, x, y);
    if a != Action::None {
        return apply(st, a, btx);
    }
    if st.install_err.is_some() || !st.installing.is_empty() {
        return None;
    }
    // Fullscreen has no toolbar strip: taps anywhere on the panel go to
    // the page. Otherwise only taps inside the content rect do.
    if st.overlay == Overlay::None
        && st.kb != KbTarget::Omnibox
        && !st.is_home()
        && (st.is_fullscreen() || views::in_content(x, y))
    {
        st.page_tap(x, y);
    }
    None
}

fn gesture(st: &mut App, kind: i32) -> Option<Cmd> {
    st.last_gesture = kind;
    if st.install_err.is_some() {
        if kind == ui::G_BACK {
            st.dismiss_install_error();
        }
        return None;
    }
    if !st.installing.is_empty() {
        return None;
    }
    // Page-scroll gestures must not scroll the page behind a fullscreen
    // video; system gestures (Home/Recents/Control) still suspend normally.
    if st.is_fullscreen()
        && matches!(
            kind,
            ui::G_SCROLL_UP | ui::G_SCROLL_DOWN | ui::G_PAGE_NEXT | ui::G_PAGE_PREV
        )
    {
        return None;
    }
    match kind {
        ui::G_BACK => {
            // Back leaves fullscreen first; it must not navigate away or
            // suspend the browser while a video is fullscreen.
            if st.is_fullscreen() {
                st.exit_fullscreen();
                st.dirty = true;
                return None;
            }
            if st.kb != KbTarget::None {
                st.kb = KbTarget::None;
                st.dirty = true;
                return None;
            }
            if st.overlay != Overlay::None {
                st.overlay = Overlay::None;
                st.dirty = true;
                return None;
            }
            // Local-video app mode is a single-purpose player: Back exits
            // the app (Files regains the display) instead of navigating
            // the page history.
            if app::video_mode() {
                return Some(Cmd::Exit);
            }
            if !st.is_home() {
                st.back();
                return None;
            }
            // Back at the new-tab page goes Home (suspend), it must not
            // quit the browser when the shell owns the job.
            return Some(Cmd::Home);
        }
        ui::G_HOME => return Some(Cmd::Home),
        ui::G_RECENTS => return Some(Cmd::Recents),
        ui::G_NOTIF => return Some(Cmd::Control),
        ui::G_APP_SWITCH => return Some(Cmd::Recents),
        ui::G_APP_PREV => return Some(Cmd::PrevApp),
        ui::G_APP_NEXT => return Some(Cmd::NextApp),
        ui::G_SCROLL_UP => {
            if !st.is_home() {
                st.page_scroll_by(-ui::dp(90) * 3);
            }
        }
        ui::G_SCROLL_DOWN => {
            if !st.is_home() {
                // Swiping down at the top of the page refreshes it, like the
                // Android pull-to-refresh.
                if st.at_top() {
                    st.reload();
                } else {
                    st.page_scroll_by(ui::dp(90) * 3);
                }
            }
        }
        ui::G_PAGE_NEXT => {
            if !st.is_home() {
                st.page_scroll_by(-app::content_h() * 3 / 4);
            }
        }
        ui::G_PAGE_PREV => {
            if !st.is_home() {
                st.page_scroll_by(app::content_h() * 3 / 4);
            }
        }
        _ => {}
    }
    None
}

fn write_state(st: &App) {
    let screen = if st.startup {
        "startup".to_string()
    } else if st.overlay != Overlay::None {
        format!("overlay{}", st.overlay as u8)
    } else if st.is_home() {
        "home".to_string()
    } else {
        "page".to_string()
    };
    let url = st.active_tab().map(|t| t.url.clone()).unwrap_or_default();
    let title = st.active_tab().map(|t| t.title.clone()).unwrap_or_default();
    let loading = st.active_tab().map(|t| t.loading).unwrap_or(false);
    let frame = match st.active_tab().and_then(|t| t.frame.as_ref()) {
        Some((_, fw, fh)) => format!("{}x{}", fw, fh),
        None => "-".to_string(),
    };
    let icon = match st.active_tab().and_then(|t| t.icon.as_ref()) {
        Some((_, iw, ih)) => format!("{}x{}", iw, ih),
        None => "-".to_string(),
    };
    let body = format!(
        "screen={} tabs={} active={} loading={} engine={} kb={} overlay={} fs={} viewport={}x{} frame={} icon={} draw={}ms pres={}ms dec={}ms lastg={} url={} title={} text={} err={}\n",
        screen,
        st.tabs.len(),
        st.active,
        loading as u8,
        if st.engine_ok { "ok" } else { "down" },
        st.kb as u8,
        st.overlay as u8,
        st.is_fullscreen() as u8,
        browser_ui::w(),
        browser_ui::h(),
        frame,
        icon,
        st.draw_ms,
        st.pres_ms,
        st.dec_ms,
        st.last_gesture,
        url,
        title,
        st.url_text,
        st.engine_err
    );
    let _ = fs::write(format!("{}/state.txt", DBG), body);
}

fn debug_poll(st: &mut App, btx: &Sender<BootOut>, running: &mut bool) {
    let path = format!("{}/cmd", DBG);
    let body = match fs::read_to_string(&path) {
        Ok(s) => s,
        Err(_) => return,
    };
    let _ = fs::remove_file(&path);
    let line = body.lines().next().unwrap_or("").trim().to_string();
    st.dirty = true;
    let mut parts = line.splitn(2, ' ');
    let cmd = parts.next().unwrap_or("");
    let arg = parts.next().unwrap_or("").trim();
    match cmd {
        "tap" => {
            let v: Vec<i32> = arg
                .split_whitespace()
                .filter_map(|s| s.parse().ok())
                .collect();
            if v.len() == 2 {
                let _ = tap(st, v[0], v[1], btx);
            }
        }
        "url" => {
            st.kb = KbTarget::None;
            st.navigate_url(arg);
        }
        "swipe" => {
            let kind = match arg {
                "up" => ui::G_SCROLL_UP,
                "down" => ui::G_SCROLL_DOWN,
                "left" => ui::G_PAGE_NEXT,
                "right" => ui::G_PAGE_PREV,
                "back" => ui::G_BACK,
                "home" => ui::G_HOME,
                "recents" => ui::G_RECENTS,
                "notif" => ui::G_NOTIF,
                _ => 0,
            };
            if kind != 0 {
                if let Some(c) = gesture(st, kind) {
                    *running = run_cmd(c, st);
                }
            }
        }
        "key" => {
            if arg == "116" || arg == "power" {
                *running = false;
            } else if arg == "114" || arg == "115" {
                let code: i32 = arg.parse().unwrap_or(115);
                ui::volume_key(code, true);
            }
        }
        "keyup" => {
            if let Ok(code) = arg.parse::<i32>() {
                ui::volume_key(code, false);
            }
        }
        "volexpand" => {
            ui::volume_expand();
            st.dirty = true;
        }
        "reload" => st.reload(),
        "retry" | "boot" => start_boot(st, btx.clone()),
        "state" => write_state(st),
        "quit" => *running = false,
        "overlay" => {
            st.kb = KbTarget::None;
            st.overlay = match arg {
                "tabs" => Overlay::Tabs,
                "menu" => Overlay::Menu,
                "settings" => Overlay::Settings,
                "bookmarks" => Overlay::Bookmarks,
                "history" => Overlay::History,
                "about" => Overlay::About,
                _ => Overlay::None,
            };
        }
        "type" => {
            if st.kb == KbTarget::Omnibox {
                st.url_text.push_str(arg);
            }
        }
        "enter" => {
            if st.kb == KbTarget::Omnibox {
                let t = st.url_text.clone();
                st.kb = KbTarget::None;
                st.url_text.clear();
                st.navigate_text(&t);
            }
        }
        "back" => {
            if st.overlay != Overlay::None {
                st.overlay = Overlay::None;
            } else if st.kb != KbTarget::None {
                st.kb = KbTarget::None;
            } else if let Some(c) = gesture(st, ui::G_BACK) {
                *running = run_cmd(c, st);
            }
        }
        "context" => {
            let v: Vec<i32> = arg
                .split_whitespace()
                .filter_map(|s| s.parse().ok())
                .collect();
            if v.len() == 2 {
                st.open_context(v[0], v[1]);
            }
        }
        "zoom" => {
            if let Ok(z) = arg.parse::<f32>() {
                st.zoom_set(z);
            }
        }
        "eval" => {
            if let Some(t) = st.active_tab() {
                let out = match t.conn.call_t(
                    "Runtime.evaluate",
                    serde_json::json!({
                        "expression": arg, "returnByValue": true, "awaitPromise": true
                    }),
                    4000,
                ) {
                    Ok(v) => v
                        .pointer("/result/value")
                        .map(|x| x.to_string())
                        .or_else(|| v.get("exceptionDetails").map(|x| x.to_string()))
                        .unwrap_or_default(),
                    Err(e) => e,
                };
                let _ = fs::write(format!("{}/eval.txt", DBG), out);
            }
        }
        "home" => {
            if let Some(c) = gesture(st, ui::G_HOME) {
                *running = run_cmd(c, st);
            }
        }
        _ => {}
    }
}

fn debug_frame(st: &App) {
    let want = format!("{}/want_frame", DBG);
    if !std::path::Path::new(&want).exists() {
        return;
    }
    write_state(st);
    ui::dump_ppm(&format!("{}/frame.ppm", DBG));
    let _ = fs::remove_file(&want);
}

fn main() {
    wait_handoff();
    if !ui::init() {
        eprintln!("nova-browser: cannot initialise nova-ui");
        std::process::exit(1);
    }
    ui::splash("Trình duyệt", "Đang khởi động...", 10);
    let lvl = ui::read_int("/opt/state/brightness", 0);
    if lvl >= 256 {
        ui::backlight(lvl);
    }

    let mut st = App::new();
    let (btx, brx) = channel::<BootOut>();
    start_boot(&mut st, btx.clone());

    let mut running = true;
    let mut touch_down = false;
    let mut wheel_last = 0i32;
    let mut spinner_tick = Instant::now();

    render(&st);
    ui::present();
    st.dirty = false;

    while running {
        let capture = !st.startup
            && (st.overlay == Overlay::None || st.overlay == Overlay::Context)
            && st.kb == KbTarget::None
            && !st.is_home();
        if capture {
            let b = ui::back_strip();
            let top = ui::status_strip();
            let bot = ui::gesture_strip();
            let y0;
            let y1;
            if st.is_fullscreen() {
                // Fullscreen page content owns the middle of the screen; the
                // system strips stay outside capture so top-swipe opens the
                // Control Center and bottom-swipe goes Home/Recents.
                y0 = top;
                y1 = (ui::h() - bot).max(y0);
            } else {
                y0 = app::content_y().max(top);
                y1 = (app::content_y() + app::content_h())
                    .min(ui::h() - bot).max(y0);
            }
            let cw = (ui::w() - 2 * b).max(0);
            ui::capture(b, y0, cw, (y1 - y0).max(0));
        } else {
            ui::capture(0, 0, 0, 0);
        }

        let (mut x, mut y) = (0, 0);
        let ev = ui::poll(&mut x, &mut y);
        match ev {
            ui::EV_TAP => {
                touch_down = false;
                if let Some(c) = tap(&mut st, x, y, &btx) {
                    running = run_cmd(c, &mut st);
                }
            }
            ui::EV_DRAG => {
                if st.overlay == Overlay::Context && st.kb == KbTarget::None {
                    let (ox, oy) = ui::drag_origin();
                    if st.sel_drag == 0 {
                        st.ctx_sel_start(ox, oy);
                    }
                    if st.sel_drag != 0 {
                        st.ctx_sel_move(x, y);
                    }
                } else if st.overlay == Overlay::None
                    && st.kb == KbTarget::None
                    && !st.startup
                    && !st.is_home()
                {
                    if st.store.desktop {
                        if !touch_down {
                            touch_down = true;
                            let (_, oy) = ui::drag_origin();
                            wheel_last = oy;
                        }
                        let dy = y - wheel_last;
                        if dy.abs() >= 4 {
                            st.wheel(x, y, -dy, 0);
                            wheel_last = y;
                        }
                    } else {
                        if !touch_down {
                            let (ox, oy) = ui::drag_origin();
                            st.touch("touchStart", ox, oy);
                            touch_down = true;
                        }
                        st.touch("touchMove", x, y);
                    }
                }
            }
            ui::EV_DROP => {
                if st.sel_drag != 0 {
                    st.ctx_sel_end();
                }
                if touch_down {
                    st.touch("touchEnd", 0, 0);
                    touch_down = false;
                }
            }
            ui::EV_LONG => {
                touch_down = false;
                st.open_context(x, y);
            }
            ui::EV_PINCH => {
                touch_down = false;
                if st.overlay == Overlay::None && st.kb == KbTarget::None && !st.startup {
                    st.pinch();
                }
            }
            ui::EV_GESTURE => {
                if touch_down {
                    // End the page touch, or Chromium keeps the finger down.
                    st.touch("touchEnd", 0, 0);
                }
                touch_down = false;
                if let Some(c) = gesture(&mut st, ui::gesture()) {
                    running = run_cmd(c, &mut st);
                }
            }
            ui::EV_KEY => {
                if x == 116 {
                    // Power button: suspend to Home when the shell owns
                    // the job; only standalone runs actually quit.
                    if std::env::var("NOVA_SHELL_JOB").is_ok() {
                        shell_suspend("home", &mut st);
                        st.dirty = true;
                    } else {
                        running = false;
                    }
                }
                // Volume keys are handled inside nv_poll (shared OS HUD).
            }
            ui::EV_KEYUP => {}
            _ => {}
        }

        if let Ok(r) = brx.try_recv() {
            match r {
                Ok((tabs, active)) => st.install_tabs(tabs, active),
                Err(e) => {
                    st.startup = true;
                    st.engine_ok = false;
                    st.engine_err = e;
                    st.dirty = true;
                }
            }
        }
        st.drain_events();
        st.poll_downloads();
        st.poll_fullscreen();
        st.poll_media();
        if ui::volume_tick() {
            st.dirty = true;
        }

        // Spinners only need ~10 fps. Previously every busy loop forced a full
        // 1080x2340 software redraw + page flip (rendered -> wait(0) -> dirty
        // again), saturating the CPU/DRM pipe while Chromium was downloading
        // and starving the network/renderer processes. Tick at 100 ms instead
        // and let the event loop block between frames.
        let animating = st.startup
            || st.tabs.iter().any(|t| t.loading)
            || st.downloads.has_active()
            || !st.installing.is_empty();
        if animating && spinner_tick.elapsed().as_millis() >= 100 {
            st.spinner = st.spinner.wrapping_add(1);
            spinner_tick = Instant::now();
            st.dirty = true;
        }
        if let Some(until) = st.toast_until {
            if Instant::now() >= until {
                st.toast.clear();
                st.toast_until = None;
                st.dirty = true;
            }
        }

        debug_poll(&mut st, &btx, &mut running);

        let mut rendered = false;
        if st.dirty {
            let t0 = Instant::now();
            render(&st);
            let t1 = Instant::now();
            ui::present();
            let t2 = Instant::now();
            let ema = |old: u32, v: u128| -> u32 {
                let v = v.min(999) as u32;
                if old == 0 {
                    v
                } else {
                    (old * 3 + v) / 4
                }
            };
            st.draw_ms = ema(st.draw_ms, t2.duration_since(t0).as_millis());
            st.pres_ms = ema(st.pres_ms, t2.duration_since(t1).as_millis());
            st.dirty = false;
            rendered = true;
        }
        debug_frame(&st);

        // A live page screencast needs a short poll timeout, otherwise frames
        // sit queued until the next input event and scrolling looks choppy.
        // After rendering there is likely another frame queued, so poll again
        // immediately instead of sleeping.
        let busy = st.startup
            || st.tabs.iter().any(|t| t.loading)
            || st.downloads.has_active()
            || !st.installing.is_empty()
            || st.toast_until.is_some();
        let streaming = !st.is_home() && st.overlay == Overlay::None && st.kb == KbTarget::None;
        ui::wait(if ui::volume_holding() {
            20
        } else if rendered {
            0
        } else if streaming {
            16
        } else if busy {
            80
        } else {
            250
        });
    }

    st.close_media();
    st.sync_session();
    ui::release();
}

fn run_cmd(c: Cmd, st: &mut App) -> bool {
    match c {
        Cmd::Exit => false,
        Cmd::Home => {
            if std::env::var("NOVA_SHELL_JOB").is_ok() {
                shell_suspend("home", st);
                st.dirty = true;
                true
            } else {
                false
            }
        }
        Cmd::Recents => {
            if std::env::var("NOVA_SHELL_JOB").is_ok() {
                shell_suspend("recents", st);
                st.dirty = true;
                true
            } else {
                let _ = fs::write("/opt/state/after_app", "recents\n");
                false
            }
        }
        Cmd::Control => {
            if std::env::var("NOVA_SHELL_JOB").is_ok() {
                shell_suspend("control", st);
                st.dirty = true;
                true
            } else {
                false
            }
        }
        Cmd::PrevApp | Cmd::NextApp => {
            let dest = if matches!(c, Cmd::NextApp) { "next" } else { "prev" };
            if std::env::var("NOVA_SHELL_JOB").is_ok() {
                shell_suspend(dest, st);
                st.dirty = true;
                true
            } else {
                let _ = fs::write("/opt/state/after_app", format!("{dest}\n"));
                false
            }
        }
    }
}
