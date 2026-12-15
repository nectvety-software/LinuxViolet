use std::fs;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{Receiver, Sender};
use std::sync::Arc;
use std::time::{Duration, Instant};

use browser_core::{self as core, Store, ThemeMode};
use browser_engine::{Conn, EngEvent, TabConn};

static YOUTUBE_MODE: AtomicBool = AtomicBool::new(false);

pub fn set_youtube_mode(on: bool) { YOUTUBE_MODE.store(on, Ordering::Relaxed); }
pub fn youtube_mode() -> bool { YOUTUBE_MODE.load(Ordering::Relaxed) }

static VIDEO_MODE: AtomicBool = AtomicBool::new(false);

pub fn set_video_mode(on: bool) { VIDEO_MODE.store(on, Ordering::Relaxed); }
pub fn video_mode() -> bool { VIDEO_MODE.load(Ordering::Relaxed) }

pub struct Tab {
    pub conn: Arc<Conn>,
    pub target: String,
    pub url: String,
    pub title: String,
    pub loading: bool,
    pub frame: Option<(Vec<u8>, i32, i32)>,
    pub failed: Option<String>,
    /// Site favicon as RGBA, fetched by the engine after a page load.
    pub icon: Option<(Vec<u8>, i32, i32)>,
    /// Visual-viewport zoom set by pinch, 1.0 = fit.
    pub zoom: f32,
    /// A web page element is in fullscreen (e.g. YouTube player): the
    /// browser chrome hides and touches map over the whole panel.
    pub fullscreen: bool,
}

#[derive(Clone, Copy, PartialEq)]
pub enum Overlay {
    None,
    Tabs,
    Menu,
    Bookmarks,
    History,
    Settings,
    About,
    Context,
    Downloads,
}

#[derive(Clone, Copy, PartialEq)]
pub enum KbTarget {
    None,
    Omnibox,
    Page,
}

pub struct App {
    pub store: Store,
    pub tabs: Vec<Tab>,
    pub active: usize,
    pub startup: bool,
    pub engine_ok: bool,
    pub engine_err: String,
    pub overlay: Overlay,
    pub kb: KbTarget,
    pub kb_page: u8,
    pub kb_shift: bool,
    pub kb_vi: bool,
    pub url_text: String,
    pub youtube: bool,
    pub start_url: String,
    pub yt_hist_reset: bool,
    pub toast: String,
    pub toast_until: Option<Instant>,
    pub dirty: bool,
    pub session_saved: Instant,
    pub list_sel: usize,
    pub spinner: u32,
    pub draw_ms: u32,
    pub dec_ms: u32,
    pub pres_ms: u32,
    pub ctx_link: String,
    pub ctx_text: String,
    pub ctx_x: i32,
    pub ctx_y: i32,
    pub last_gesture: i32,
    pinch_base: i32,
    video_zoom: f32,
    video_start_zoom: f32,
    pinch_start_zoom: f32,
    icon_tx: Sender<(u64, Vec<u8>, i32, i32)>,
    icon_rx: Receiver<(u64, Vec<u8>, i32, i32)>,
    dl_known: Vec<String>,
    dl_check: Instant,
    fs_check: Instant,
    fs_due: bool,
    pub events_tx: Sender<EngEvent>,
    pub events_rx: Receiver<EngEvent>,
}

pub fn w() -> i32 { browser_ui::w() }
pub fn h() -> i32 { browser_ui::h() }

/// Completed files in a download folder, newest first.
pub fn list_downloads(dir: &str) -> Vec<(String, u64)> {
    let mut v: Vec<(String, u64, std::time::SystemTime)> = Vec::new();
    if let Ok(rd) = fs::read_dir(dir) {
        for e in rd.flatten() {
            let name = e.file_name().to_string_lossy().into_owned();
            if name.ends_with(".crdownload") {
                continue;
            }
            let md = match e.metadata() {
                Ok(m) if m.is_file() => m,
                _ => continue,
            };
            v.push((name, md.len(), md.modified().unwrap_or(std::time::UNIX_EPOCH)));
        }
    }
    v.sort_by(|a, b| b.2.cmp(&a.2));
    v.into_iter().map(|(n, l, _)| (n, l)).collect()
}

pub fn toolbar_h() -> i32 { browser_ui::dp(56) }
pub fn content_y() -> i32 {
    browser_ui::status_h() + if youtube_mode() { 0 } else { toolbar_h() }
}
pub fn content_h() -> i32 {
    // Local-video app mode owns the whole content area (no app bar strip);
    // YouTube mode keeps reserving the bottom bar strip.
    (h() - browser_ui::status_h()
        - if video_mode() { 0 } else { toolbar_h() })
        .max(1)
}

impl App {
    pub fn new() -> App {
        let (tx, rx) = browser_engine::events();
        let (icon_tx, icon_rx) = std::sync::mpsc::channel();
        let store = Store::load();
        let app_mode = std::env::var("NOVA_APP_MODE").unwrap_or_default();
        let youtube = app_mode == "youtube";
        let video = app_mode == "video";
        set_youtube_mode(youtube || video);
        set_video_mode(video);
        let start_url = std::env::var("NOVA_URL")
            .ok()
            .filter(|v| !v.trim().is_empty())
            .unwrap_or_else(|| "https://m.youtube.com/".to_string());
        let _ = fs::create_dir_all(&store.dl_dir);
        let dl_known: Vec<String> = list_downloads(&store.dl_dir)
            .into_iter()
            .map(|(n, _)| n)
            .collect();
        let mut app = App {
            store,
            tabs: Vec::new(),
            active: 0,
            startup: true,
            engine_ok: false,
            engine_err: String::new(),
            overlay: Overlay::None,
            kb: KbTarget::None,
            kb_page: 0,
            kb_shift: false,
            kb_vi: browser_ui::read_int("/opt/state/kb_vi", 0) != 0,
            url_text: String::new(),
            youtube,
            start_url,
            yt_hist_reset: false,
            toast: String::new(),
            toast_until: None,
            dirty: true,
            session_saved: Instant::now(),
            list_sel: 0,
            spinner: 0,
            draw_ms: 0,
            dec_ms: 0,
            pres_ms: 0,
            ctx_link: String::new(),
            ctx_text: String::new(),
            ctx_x: 0,
            ctx_y: 0,
            last_gesture: 0,
            pinch_base: 0,
            video_zoom: 1.0,
            video_start_zoom: 1.0,
            pinch_start_zoom: 1.0,
            icon_tx,
            icon_rx,
            dl_known,
            dl_check: Instant::now(),
            fs_check: Instant::now(),
            fs_due: false,
            events_tx: tx,
            events_rx: rx,
        };
        if youtube {
            app.store.desktop = false;
        } else {
            app.store.save_settings();
        }
        app
    }

    pub fn dark(&self) -> bool {
        match self.store.theme {
            ThemeMode::System => browser_ui::system_dark(),
            ThemeMode::Light => false,
            ThemeMode::Dark => true,
        }
    }

    pub fn pal(&self) -> browser_ui::Palette {
        browser_ui::palette(self.dark())
    }

    pub fn toast(&mut self, msg: &str) {
        self.toast = msg.to_string();
        self.toast_until = Some(Instant::now() + Duration::from_millis(2600));
        self.dirty = true;
    }

    pub fn active_tab(&self) -> Option<&Tab> { self.tabs.get(self.active) }
    pub fn active_mut(&mut self) -> Option<&mut Tab> { self.tabs.get_mut(self.active) }

    pub fn is_home(&self) -> bool {
        match self.active_tab() {
            Some(t) => t.url.starts_with("about:") || t.url.is_empty(),
            None => true,
        }
    }

    /// True when a page element is fullscreen on the active tab: browser
    /// chrome hides, the page draws over the whole panel and Back exits
    /// fullscreen before it navigates.
    pub fn is_fullscreen(&self) -> bool {
        self.active_tab().map(|t| t.fullscreen).unwrap_or(false)
    }

    /// Panel rect (x, y, w, h) the CSS viewport is aspect-fitted into while
    /// fullscreen, centred with black bars on the long axis.
    pub fn fs_view_rect(&self) -> (i32, i32, i32, i32) {
        let vw = browser_engine::viewport_width(self.store.desktop) as f32;
        let vh = browser_engine::viewport_height(self.store.desktop) as f32;
        let (pw, ph) = (w() as f32, h() as f32);
        let s = (pw / vw).min(ph / vh);
        let dw = (vw * s) as i32;
        let dh = (vh * s) as i32;
        (((pw as i32 - dw) / 2).max(0), ((ph as i32 - dh) / 2).max(0), dw.max(1), dh.max(1))
    }

    /// Ask the page to leave fullscreen (Back gesture / debug back). The
    /// poll below flips the flag once the page confirms, so a rejected
    /// exit cannot leave the UI stuck.
    pub fn exit_fullscreen(&self) {
        if let Some(t) = self.active_tab() {
            t.conn.notify(
                "Runtime.evaluate",
                serde_json::json!({
                    "expression": "document.exitFullscreen&&document.exitFullscreen().catch(()=>0)"
                }),
            );
        }
    }

    /// Track `document.fullscreenElement` on the active tab. Entering
    /// fullscreen makes headless Chromium switch the screencast surface to
    /// its 800x600 window (mostly black, wrong scale); restarting the
    /// screencast reapplies the emulated device metrics and the frames
    /// return to viewport size (verified on device).
    pub fn poll_fullscreen(&mut self) {
        if self.startup || self.is_home() || self.tabs.is_empty() {
            return;
        }
        if !self.fs_due && self.fs_check.elapsed().as_millis() < 600 {
            return;
        }
        self.fs_due = false;
        self.fs_check = Instant::now();
        let on = match self.active_tab() {
            Some(t) => t
                .conn
                .call_t(
                    "Runtime.evaluate",
                    serde_json::json!({
                        "expression": "document.fullscreenElement?1:0",
                        "returnByValue": true
                    }),
                    300,
                )
                .ok()
                .and_then(|v| v.pointer("/result/value").and_then(|x| x.as_i64()))
                .map(|n| n != 0),
            None => None,
        };
        let Some(on) = on else { return };
        let changed = match self.active_mut() {
            Some(t) if t.fullscreen != on => {
                t.fullscreen = on;
                true
            }
            _ => false,
        };
        if changed {
            // Both transitions switch Chromium's screencast surface away
            // from the emulated viewport (800x600 on entry, the raw
            // window size on exit); restarting the screencast reapplies
            // the device metrics and restores viewport-sized frames.
            self.start_screencast(self.active);
            self.dirty = true;
        }
    }

    pub fn install_tabs(&mut self, conns: Vec<TabConn>, active: usize) {
        self.tabs = conns
            .into_iter()
            .map(|tc| Tab {
                conn: tc.conn,
                target: tc.id,
                url: "about:blank".into(),
                title: String::new(),
                loading: false,
                frame: None,
                failed: None,
                icon: None,
                zoom: 1.0,
                fullscreen: false,
            })
            .collect();
        self.active = active.min(self.tabs.len().saturating_sub(1));
        self.startup = false;
        self.engine_ok = true;
        // Recover real URLs from the restore list (Page.frameNavigated can be
        // missed while a tab was created before its socket was open). An app
        // mode always starts on its own URL and never touches the browser
        // session file.
        if self.youtube {
            // Drop the initial about:blank entry so Back never leaves YouTube
            // for a blank page; the reset runs once the first page commits.
            self.yt_hist_reset = false;
            if let Some(t) = self.tabs.get_mut(0) {
                t.url = self.start_url.clone();
                t.loading = true;
            }
        } else {
            for (i, u) in self.store.session.urls.iter().enumerate() {
                if let Some(t) = self.tabs.get_mut(i) {
                    if !u.is_empty() {
                        t.url = u.clone();
                        t.loading = !u.starts_with("about:");
                    }
                }
            }
        }
        self.activate(self.active);
        self.dirty = true;
    }

    pub fn start_screencast(&self, idx: usize) {
        if let Some(t) = self.tabs.get(idx) {
            // Stop any session left over from before a suspend first, or
            // Chromium rejects the new one and the page stays frozen.
            t.conn.notify("Page.stopScreencast", serde_json::json!({}));
            let _ = t.conn.call_t("Page.bringToFront", serde_json::json!({}), 800);
            browser_engine::set_mode(&t.conn, self.store.desktop);
            t.conn.notify(
                "Emulation.setPageScaleFactor",
                serde_json::json!({ "pageScaleFactor": t.zoom }),
            );
            // Downloads land in the configured folder on userdata, bound
            // into the chroot.
            let dl = self.store.dl_dir.clone();
            let _ = t.conn.call_t(
                "Page.setDownloadBehavior",
                serde_json::json!({ "behavior": "allow", "downloadPath": dl }),
                1500,
            );
            let _ = t.conn.call_t(
                "Browser.setDownloadBehavior",
                serde_json::json!({ "behavior": "allow", "downloadPath": dl,
                                    "eventsEnabled": true }),
                1500,
            );
            // Stream at panel resolution so text stays crisp; the UI blits
            // frames into the content area 1:1.
            let _ = t.conn.call_t(
                "Page.startScreencast",
                serde_json::json!({
                    "format": "jpeg", "quality": 58,
                    "maxWidth": 1080, "maxHeight": 2100,
                    "everyNthFrame": 1
                }),
                2000,
            );
        }
    }

    pub fn toggle_desktop(&mut self) {
        self.store.desktop = !self.store.desktop;
        self.store.save_settings();
        for t in &self.tabs {
            browser_engine::set_mode(&t.conn, self.store.desktop);
        }
        if !self.is_home() {
            if let Some(t) = self.active_tab() {
                let _ = t.conn.call("Page.reload", serde_json::json!({ "ignoreCache": false }));
            }
        }
        self.start_screencast(self.active);
        if self.store.desktop {
            self.toast("Chế độ máy tính");
        } else {
            self.toast("Chế độ di động");
        }
        self.dirty = true;
    }

    pub fn activate(&mut self, idx: usize) {
        if idx >= self.tabs.len() {
            return;
        }
        if let Some(t) = self.tabs.get(self.active) {
            let _ = t.conn.call_t("Page.stopScreencast", serde_json::json!({}), 800);
        }
        self.active = idx;
        self.start_screencast(idx);
        self.sync_session();
        self.dirty = true;
    }

    pub fn new_tab(&mut self) {
        match browser_engine::new_target() {
            Ok(id) => match Conn::connect(200 + self.tabs.len() as u64, &id, self.events_tx.clone()) {
                Ok(tc) => {
                    let conn = tc.conn.clone();
                    let tab = Tab {
                        conn: tc.conn,
                        target: id,
                        url: "about:blank".into(),
                        title: String::new(),
                        loading: false,
                        frame: None,
                        failed: None,
                        icon: None,
                        zoom: 1.0,
                        fullscreen: false,
                    };
                    let at = self.active + 1;
                    self.tabs.insert(at, tab);
                    let _ = conn.call("Page.enable", serde_json::json!({}));
                    self.activate(at);
                    self.toast("Thẻ mới");
                }
                Err(e) => self.toast(&format!("Không mở được thẻ: {}", e)),
            },
            Err(e) => self.toast(&format!("Không mở được thẻ: {}", e)),
        }
        self.dirty = true;
    }

    pub fn close_tab(&mut self, idx: usize) {
        if idx >= self.tabs.len() {
            return;
        }
        let target = self.tabs[idx].target.clone();
        if idx == self.active {
            let _ = self.tabs[idx].conn.call_t("Page.stopScreencast", serde_json::json!({}), 600);
        }
        self.tabs.remove(idx);
        browser_engine::close_target(&target);
        if self.tabs.is_empty() {
            self.new_tab();
        } else {
            if self.active >= self.tabs.len() { self.active = self.tabs.len() - 1; }
            if idx < self.active || self.tabs.is_empty() { self.active = self.active.saturating_sub(1); }
            self.activate(self.active);
        }
        self.sync_session();
        self.dirty = true;
    }

    pub fn sync_session(&mut self) {
        if self.youtube {
            return;
        }
        self.store.session.urls = self.tabs.iter().map(|t| t.url.clone()).collect();
        if self.store.session.urls.is_empty() { self.store.session.urls.push("about:blank".into()) }
        self.store.session.active = self.active.min(self.store.session.urls.len() - 1);
        self.store.save_session();
    }

    pub fn navigate_text(&mut self, text: &str) {
        if text.trim().is_empty() {
            return;
        }
        let target = core::to_target(text, self.store.engine);
        self.navigate_url(&target);
    }

    pub fn navigate_url(&mut self, url: &str) {
        if self.tabs.is_empty() {
            return;
        }
        if url.starts_with("about:") {
            if let Some(t) = self.active_mut() {
                let _ = t.conn.call("Page.stopLoading", serde_json::json!({}));
                t.url = url.to_string();
                t.title.clear();
                t.frame = None;
                t.loading = false;
            }
            self.dirty = true;
            return;
        }
        if let Some(t) = self.active_mut() {
            t.loading = true;
            t.failed = None;
            t.url = url.to_string();
            let _ = t.conn.call("Page.navigate", serde_json::json!({ "url": url }));
        }
        self.sync_session();
        self.dirty = true;
    }

    pub fn back(&mut self) {
        if self.is_home() {
            return;
        }
        // In fullscreen Back first leaves the element fullscreen (like
        // Chrome Android); only the next Back navigates.
        if self.is_fullscreen() {
            self.exit_fullscreen();
            self.dirty = true;
            return;
        }
        if let Some(t) = self.active_tab() {
            let _ = t.conn.call_t(
                "Runtime.evaluate",
                serde_json::json!({ "expression": "history.back()" }),
                1500,
            );
        }
        self.dirty = true;
    }

    pub fn reload(&mut self) {
        if self.is_home() {
            return;
        }
        if let Some(t) = self.active_mut() {
            t.loading = true;
            t.failed = None;
            let _ = t.conn.call("Page.reload", serde_json::json!({ "ignoreCache": false }));
        }
        self.dirty = true;
    }

    pub fn stop(&mut self) {
        if let Some(t) = self.active_mut() {
            t.loading = false;
            let _ = t.conn.call("Page.stopLoading", serde_json::json!({}));
        }
        self.dirty = true;
    }

    /// Map a panel point (panel x/y) into the page viewport CSS space.
    /// Normal mode: the page occupies the content rect below the toolbar.
    /// Fullscreen: the page is aspect-fitted over the whole panel, so
    /// points in the black bars clamp to the nearest viewport edge (the
    /// player controls live inside the video rect anyway).
    fn page_pt(&self, x: i32, y: i32) -> (i32, i32) {
        let vw = browser_engine::viewport_width(self.store.desktop);
        let vh = browser_engine::viewport_height(self.store.desktop);
        if self.is_fullscreen() {
            let (ox, oy, dw, dh) = self.fs_view_rect();
            let px = ((x - ox) as i64 * vw / dw.max(1) as i64).clamp(0, vw - 1) as i32;
            let py = ((y - oy) as i64 * vh / dh.max(1) as i64).clamp(0, vh - 1) as i32;
            return (px, py);
        }
        let sw = w().max(1) as i64;
        let sh = content_h().max(1) as i64;
        (
            (x as i64 * vw / sw) as i32,
            ((y - content_y()) as i64 * vh / sh).clamp(0, vh - 1) as i32,
        )
    }

    pub fn touch(&self, kind: &str, x: i32, y: i32) {
        if let Some(t) = self.active_tab() {
            let (px, py) = self.page_pt(x, y);
            if self.store.desktop {
                // Desktop pages only respond to mouse/hover events.
                let (ty, buttons) = match kind {
                    "touchStart" => ("mousePressed", 1),
                    "touchMove" => ("mouseMoved", 1),
                    _ => ("mouseReleased", 0),
                };
                // Fire-and-forget: waiting for the ack on every drag event
                // stalls the UI thread and makes scrolling visibly lag.
                t.conn.notify(
                    "Input.dispatchMouseEvent",
                    serde_json::json!({
                        "type": ty, "x": px, "y": py, "button": "left",
                        "buttons": buttons,
                        "clickCount": if kind == "touchMove" { 0 } else { 1 }
                    }),
                );
                return;
            }
            let pts = if kind == "touchEnd" {
                serde_json::json!([])
            } else {
                serde_json::json!([{
                    "x": px, "y": py, "id": 1,
                    "radiusX": 3, "radiusY": 3, "force": 1.0
                }])
            };
            t.conn.notify(
                "Input.dispatchTouchEvent",
                serde_json::json!({ "type": kind, "touchPoints": pts }),
            );
        }
    }

    pub fn wheel(&self, x: i32, y: i32, dy: i32, dx: i32) {
        if let Some(t) = self.active_tab() {
            let (px, py) = self.page_pt(x, y);
            t.conn.notify(
                "Input.dispatchMouseEvent",
                serde_json::json!({
                    "type": "mouseWheel", "x": px, "y": py,
                    "deltaX": dx, "deltaY": dy
                }),
            );
        }
    }

    pub fn page_tap(&mut self, x: i32, y: i32) {
        self.touch("touchStart", x, y);
        self.touch("touchEnd", x, y);
        // Fullscreen video controls must never pop the OS keyboard.
        if self.is_fullscreen() {
            return;
        }
        std::thread::sleep(Duration::from_millis(60));
        // If a text field took focus, bring up the keyboard for it. Focus can
        // land a little after the touch (overlays, animations), so retry.
        let mut edit = false;
        for attempt in 0..5 {
            if attempt > 0 {
                std::thread::sleep(Duration::from_millis(50));
            }
            let Some(t) = self.active_tab() else { break };
            let r = t.conn.call_t(
                "Runtime.evaluate",
                serde_json::json!({
                    "expression": "(()=>{const e=document.activeElement;\
                        if(!e)return '';\
                        if(e.isContentEditable)return 'EDIT';\
                        return e.tagName==='INPUT'||e.tagName==='TEXTAREA'?'EDIT':''})()",
                    "returnByValue": true
                }),
                1200,
            );
            if let Ok(v) = r {
                if v.pointer("/result/value").and_then(|x| x.as_str()) == Some("EDIT") {
                    edit = true;
                    break;
                }
            }
        }
        if edit {
            self.kb = KbTarget::Page;
            self.kb_shift = false;
            self.dirty = true;
        }
    }

    pub fn page_scroll_by(&self, dy: i32) {
        if let Some(t) = self.active_tab() {
            let _ = t.conn.call_t(
                "Runtime.evaluate",
                serde_json::json!({ "expression": format!("window.scrollBy(0,{})", -dy) }),
                1200,
            );
        }
    }

    /// True when the active page is scrolled to the top (for pull-to-refresh).
    pub fn at_top(&self) -> bool {
        if let Some(t) = self.active_tab() {
            let r = t.conn.call_t(
                "Runtime.evaluate",
                serde_json::json!({ "expression": "window.scrollY<=0", "returnByValue": true }),
                800,
            );
            return r
                .ok()
                .and_then(|v| v.pointer("/result/value").and_then(|x| x.as_bool()))
                .unwrap_or(false);
        }
        false
    }

    // ---------------- context menu, clipboard, zoom ----------------

    /// Long press on the page: select the word / link under the finger and
    /// open the Chrome-style context sheet.
    pub fn open_context(&mut self, sx: i32, sy: i32) {
        if self.overlay != Overlay::None
            || self.kb != KbTarget::None
            || self.is_home()
            || self.is_fullscreen()
            || video_mode()
        {
            return;
        }
        let cy = content_y();
        if sy < cy {
            return;
        }
        let (x_css, y_css) = self.page_pt(sx, sy);
        let link;
        let text;
        if let Some(t) = self.active_tab() {
            let js = format!(
                "(()=>{{const vv=window.visualViewport;const sc=vv?vv.scale:1;\
                 const ox=vv?vv.offsetLeft:0,oy=vv?vv.offsetTop:0;\
                 const x={}/sc+ox,y={}/sc+oy;\
                 const e=document.elementFromPoint(x,y);\
                 let link='';if(e&&e.closest){{const a=e.closest('a');if(a)link=a.href||'';}}\
                 let text=String(window.getSelection()||'');\
                 if(!text){{const r=document.caretRangeFromPoint?document.caretRangeFromPoint(x,y):null;\
                 if(r&&r.startContainer&&r.startContainer.nodeType===3){{\
                 const n=r.startContainer,s=n.data;let i=r.startOffset,a=i,b=i;\
                 while(a>0&&!/\\s/.test(s[a-1]))a--;\
                 while(b<s.length&&!/\\s/.test(s[b]))b++;\
                 if(b>a){{const rg=document.createRange();rg.setStart(n,a);rg.setEnd(n,b);\
                 const sel=window.getSelection();sel.removeAllRanges();sel.addRange(rg);\
                 text=s.slice(a,b);}}}}}}\
                 return JSON.stringify({{link:link,text:text}});}})()",
                x_css, y_css
            );
            let r = t.conn.call_t(
                "Runtime.evaluate",
                serde_json::json!({ "expression": js, "returnByValue": true }),
                1500,
            );
            let parsed = r
                .ok()
                .and_then(|v| v.pointer("/result/value").and_then(|x| x.as_str()).map(|s| s.to_string()))
                .and_then(|s| serde_json::from_str::<serde_json::Value>(&s).ok());
            link = parsed
                .as_ref()
                .and_then(|v| v.get("link"))
                .and_then(|x| x.as_str())
                .unwrap_or("")
                .to_string();
            text = parsed
                .as_ref()
                .and_then(|v| v.get("text"))
                .and_then(|x| x.as_str())
                .unwrap_or("")
                .to_string();
        } else {
            return;
        }
        self.ctx_link = link.chars().take(300).collect();
        self.ctx_text = text.chars().take(300).collect();
        self.ctx_x = sx;
        self.ctx_y = sy;
        self.overlay = Overlay::Context;
        self.dirty = true;
    }

    /// Put text on the (file-backed) system clipboard and, best effort, the
    /// engine clipboard so pages can paste it too.
    pub fn clipboard_set(&mut self, text: &str) {
        if text.is_empty() {
            return;
        }
        let _ = fs::write("/opt/state/clipboard", text);
        if let Some(t) = self.active_tab() {
            let lit = serde_json::to_string(text).unwrap_or_else(|_| "\"\"".into());
            let js = format!(
                "navigator.clipboard&&navigator.clipboard.writeText({}).catch(()=>0)",
                lit
            );
            let _ = t.conn.call_t(
                "Runtime.evaluate",
                serde_json::json!({ "expression": js }),
                800,
            );
        }
    }

    fn ctx_payload(&self) -> String {
        if !self.ctx_text.is_empty() {
            self.ctx_text.clone()
        } else if !self.ctx_link.is_empty() {
            self.ctx_link.clone()
        } else {
            self.active_tab().map(|t| t.url.clone()).unwrap_or_default()
        }
    }

    pub fn ctx_copy(&mut self) {
        let t = self.ctx_payload();
        self.clipboard_set(&t);
        self.toast("Đã sao chép");
    }

    pub fn ctx_share(&mut self) {
        let t = self.ctx_payload();
        self.clipboard_set(&t);
        self.toast("Đã sao chép để chia sẻ");
    }

    pub fn ctx_new_tab(&mut self) {
        let link = self.ctx_link.clone();
        if link.is_empty() {
            return;
        }
        self.overlay = Overlay::None;
        self.new_tab();
        self.navigate_url(&link);
    }

    pub fn ctx_search(&mut self) {
        let q = self.ctx_text.clone();
        if q.is_empty() {
            return;
        }
        self.overlay = Overlay::None;
        self.navigate_url(&format!(
            "https://www.google.com/search?q={}",
            core::url_encode(&q)
        ));
    }

    /// Two-finger pinch. The spread ratio is relative to the gesture start,
    /// so the start zoom is latched whenever a new gesture begins.
    pub fn pinch(&mut self) {
        // Local-video app mode: zoom is a CSS transform on the <video>
        // element itself, driven by the page (window.__nvSetZoom). The
        // compositor re-scales the decoded frame texture, so zoom stays
        // smooth instead of pixelating like a page bitmap upscale would.
        if video_mode() {
            let d2 = browser_ui::pinch_dist2();
            let base = browser_ui::pinch_base_dist2();
            if d2 <= 0 || base <= 0 {
                return;
            }
            if base != self.pinch_base {
                self.pinch_base = base;
                self.video_start_zoom = self.video_zoom;
            }
            let f = (d2 as f32 / base as f32).sqrt();
            let z = (self.video_start_zoom * f).clamp(1.0, 4.0);
            if (z - self.video_zoom).abs() >= 0.02 {
                self.video_zoom = z;
                if let Some(t) = self.active_tab() {
                    t.conn.notify(
                        "Runtime.evaluate",
                        serde_json::json!({
                            "expression": format!(
                                "window.__nvSetZoom&&window.__nvSetZoom({:.3})", z)
                        }),
                    );
                }
            }
            return;
        }
        // Pinch must not zoom the page behind a fullscreen video.
        if self.is_fullscreen() {
            return;
        }
        let d2 = browser_ui::pinch_dist2();
        let base = browser_ui::pinch_base_dist2();
        if d2 <= 0 || base <= 0 {
            return;
        }
        if base != self.pinch_base {
            self.pinch_base = base;
            self.pinch_start_zoom = self.active_tab().map(|t| t.zoom).unwrap_or(1.0);
        }
        let f = (d2 as f32 / base as f32).sqrt();
        self.zoom_set((self.pinch_start_zoom * f).clamp(0.25, 5.0));
    }

    pub fn zoom_set(&mut self, z: f32) {
        if self.is_fullscreen() {
            return;
        }
        let z = z.clamp(0.25, 5.0);
        if let Some(t) = self.tabs.get_mut(self.active) {
            let changed = (z - t.zoom).abs() >= 0.01;
            t.zoom = z;
            if changed {
                t.conn.notify(
                    "Emulation.setPageScaleFactor",
                    serde_json::json!({ "pageScaleFactor": z }),
                );
            }
        }
    }

    pub fn zoom_reset(&mut self) {
        self.zoom_set(1.0);
    }

    /// Forget any in-progress touch/pinch after a suspend/resume cycle, so
    /// a gesture interrupted by Recents/Control Center cannot resume as a
    /// phantom drag or zoom on return. The page zoom itself is kept.
    pub fn reset_touch(&mut self) {
        self.pinch_base = 0;
        self.pinch_start_zoom = 1.0;
    }

    /// Notice finished downloads (Chromium writes them into the folder).
    pub fn poll_downloads(&mut self) {
        if self.dl_check.elapsed().as_millis() < 1000 {
            return;
        }
        self.dl_check = Instant::now();
        let names: Vec<String> = list_downloads(&self.store.dl_dir)
            .into_iter()
            .map(|(n, _)| n)
            .collect();
        for n in &names {
            if !self.dl_known.contains(n) {
                self.toast(&format!("Đã tải xuống: {}", n));
                self.dirty = true;
            }
        }
        self.dl_known = names;
    }

    pub fn dl_delete(&mut self, name: &str) {
        let _ = fs::remove_file(format!("{}/{}", self.store.dl_dir, name));
        self.dl_known.retain(|n| n != name);
        self.dirty = true;
    }

    /// Cycle the download folder through DL_DIRS, persist and re-apply it.
    pub fn dl_dir_cycle(&mut self) {
        let cur = core::DL_DIRS.iter().position(|(_, p)| *p == self.store.dl_dir).unwrap_or(0);
        let next = (cur + 1) % core::DL_DIRS.len();
        self.store.dl_dir = core::DL_DIRS[next].1.to_string();
        self.store.save_settings();
        let _ = fs::create_dir_all(&self.store.dl_dir);
        if let Some(t) = self.active_tab() {
            let dl = self.store.dl_dir.clone();
            let _ = t.conn.call_t(
                "Page.setDownloadBehavior",
                serde_json::json!({ "behavior": "allow", "downloadPath": dl }),
                1500,
            );
        }
        self.toast(&format!("Tải xuống vào: {}", core::DL_DIRS[next].0));
        self.dirty = true;
    }

    pub fn kb_char(&mut self, ch: char) {
        match self.kb {
            KbTarget::Omnibox => {
                self.url_text.push(ch);
                self.dirty = true;
            }
            KbTarget::Page => {
                if let Some(t) = self.active_tab() {
                    let _ = t.conn.call_t("Input.insertText",
                        serde_json::json!({ "text": ch.to_string() }), 1500);
                }
            }
            KbTarget::None => {}
        }
    }

    pub fn kb_toggle_vi(&mut self) {
        self.kb_vi = !self.kb_vi;
        let _ = fs::write("/opt/state/kb_vi", if self.kb_vi { "1\n" } else { "0\n" });
        self.toast(if self.kb_vi { "Telex: bật tiếng Việt" } else { "Telex: tắt tiếng Việt" });
        self.dirty = true;
    }

    pub fn kb_backspace(&mut self) {
        match self.kb {
            KbTarget::Omnibox => {
                self.url_text.pop();
                self.dirty = true;
            }
            KbTarget::Page => {
                if let Some(t) = self.active_tab() {
                    let p = serde_json::json!({
                        "key": "Backspace", "code": "Backspace",
                        "windowsVirtualKeyCode": 8, "nativeVirtualKeyCode": 8
                    });
                    let _ = t.conn.call_t("Input.dispatchKeyEvent",
                        serde_json::json!({ "type": "rawKeyDown", "key": "Backspace",
                            "code": "Backspace", "windowsVirtualKeyCode": 8,
                            "nativeVirtualKeyCode": 8 }), 1200);
                    let _ = p;
                    let _ = t.conn.call_t("Input.dispatchKeyEvent",
                        serde_json::json!({ "type": "keyUp", "key": "Backspace",
                            "code": "Backspace", "windowsVirtualKeyCode": 8,
                            "nativeVirtualKeyCode": 8 }), 1200);
                }
            }
            KbTarget::None => {}
        }
    }

    pub fn kb_enter(&mut self) {
        match self.kb {
            KbTarget::Omnibox => {
                let text = self.url_text.clone();
                self.kb = KbTarget::None;
                self.url_text.clear();
                self.navigate_text(&text);
            }
            KbTarget::Page => {
                if let Some(t) = self.active_tab() {
                    let _ = t.conn.call_t("Input.dispatchKeyEvent",
                        serde_json::json!({ "type": "keyDown", "key": "Enter",
                            "code": "Enter", "windowsVirtualKeyCode": 13,
                            "nativeVirtualKeyCode": 13, "text": "\r" }), 1500);
                    let _ = t.conn.call_t("Input.dispatchKeyEvent",
                        serde_json::json!({ "type": "keyUp", "key": "Enter",
                            "code": "Enter", "windowsVirtualKeyCode": 13,
                            "nativeVirtualKeyCode": 13 }), 1500);
                }
                self.kb = KbTarget::None;
            }
            KbTarget::None => {}
        }
        self.dirty = true;
    }

    fn apply_frame(&mut self, tab: u64, jpeg: &[u8]) {
        let t0 = Instant::now();
        let decoded = browser_ui::decode_jpeg(jpeg);
        let ms = t0.elapsed().as_millis().min(999) as u32;
        self.dec_ms = if self.dec_ms == 0 { ms } else { (self.dec_ms * 3 + ms) / 4 };
        if let Some((rgb, fw, fh)) = decoded {
            if let Some(i) = self.tabs.iter().position(|t| t.conn.tab == tab) {
                // Mobile frames are exactly the emulated viewport; any
                // other size means Chromium switched surface (fullscreen
                // entry), so check fullscreen state right away instead of
                // waiting for the poll interval.
                if !self.store.desktop
                    && i == self.active
                    && (fw, fh)
                        != (
                            browser_engine::viewport_width(false) as i32,
                            browser_engine::viewport_height(false) as i32,
                        )
                {
                    self.fs_due = true;
                }
                self.tabs[i].frame = Some((rgb, fw, fh));
                self.dirty = true;
            }
        }
    }

    /// Drain queued engine events, decoding only the newest frame per tab.
    /// Decoding every stale frame is what makes scrolling stutter.
    pub fn drain_events(&mut self) {
        let mut frames: Vec<(u64, Vec<u8>)> = Vec::new();
        while let Ok(ev) = self.events_rx.try_recv() {
            match ev {
                EngEvent::Frame { tab, jpeg } => match frames.iter_mut().find(|(t, _)| *t == tab) {
                    Some(f) => f.1 = jpeg,
                    None => frames.push((tab, jpeg)),
                },
                other => self.handle_event(other),
            }
        }
        for (tab, jpeg) in frames {
            self.apply_frame(tab, &jpeg);
        }
        while let Ok((tab, rgba, iw, ih)) = self.icon_rx.try_recv() {
            if let Some(i) = self.tabs.iter().position(|t| t.conn.tab == tab) {
                self.tabs[i].icon = Some((rgba, iw, ih));
                if i == self.active {
                    self.dirty = true;
                }
            }
        }
    }

    /// Decode the site icon in a worker: the page draws it on a canvas and
    /// returns raw RGBA. Same-origin icons only (cross-origin taints canvas).
    fn fetch_icon(&self, tab: u64, conn: Arc<Conn>) {
        let tx = self.icon_tx.clone();
        std::thread::spawn(move || {
            let js = r#"(async()=>{try{
 const l=document.querySelector('link[rel~="icon"]');
 const u=l&&l.href?l.href:location.origin+'/favicon.ico';
 const im=new Image(); im.src=u; await im.decode();
 const cw=im.naturalWidth||32, chh=im.naturalHeight||32;
 const c=document.createElement('canvas'); c.width=cw; c.height=chh;
 const g=c.getContext('2d'); g.drawImage(im,0,0);
 const d=g.getImageData(0,0,cw,chh).data;
 let s=''; for(let i=0;i<d.length;i++) s+=d[i].toString(16).padStart(2,'0');
 return cw+'x'+chh+':'+s;
}catch(e){return ''}})()"#;
            let r = conn.call_t(
                "Runtime.evaluate",
                serde_json::json!({ "expression": js, "awaitPromise": true, "returnByValue": true }),
                4000,
            );
            let s = match r
                .ok()
                .and_then(|v| v.pointer("/result/value").and_then(|x| x.as_str()).map(|s| s.to_string()))
            {
                Some(s) => s,
                None => return,
            };
            let (dims, hex) = match s.split_once(':') {
                Some(v) => v,
                None => return,
            };
            let mut it = dims.split('x');
            let iw = it.next().and_then(|v| v.parse::<i32>().ok()).unwrap_or(0);
            let ih = it.next().and_then(|v| v.parse::<i32>().ok()).unwrap_or(0);
            let n = (iw * ih * 4) as usize;
            if iw <= 0 || ih <= 0 || hex.len() < n * 2 {
                return;
            }
            let hb = hex.as_bytes();
            let mut rgba = Vec::with_capacity(n);
            for i in 0..n {
                let hi = (hb[i * 2] as char).to_digit(16).unwrap_or(0) as u8;
                let lo = (hb[i * 2 + 1] as char).to_digit(16).unwrap_or(0) as u8;
                rgba.push((hi << 4) | lo);
            }
            let _ = tx.send((tab, rgba, iw, ih));
        });
    }

    pub fn handle_event(&mut self, ev: EngEvent) {
        match ev {
            EngEvent::Frame { tab, jpeg } => self.apply_frame(tab, &jpeg),
            EngEvent::Nav { tab, url } => {
                if let Some(i) = self.tabs.iter().position(|t| t.conn.tab == tab) {
                    let url = url.replace('\u{0}', "");
                    let reset_yt_history = self.youtube
                        && !self.yt_hist_reset
                        && !url.starts_with("about:");
                    if url.starts_with("about:") {
                        self.tabs[i].title.clear();
                    }
                    self.tabs[i].url = url;
                    if reset_yt_history {
                        self.yt_hist_reset = true;
                        let conn = self.tabs[i].conn.clone();
                        let _ = conn.call_t(
                            "Page.resetNavigationHistory",
                            serde_json::json!({}),
                            1500,
                        );
                    }
                    // A new page starts unzoomed, like Chrome's visual viewport.
                    self.tabs[i].zoom = 1.0;
                    // Navigation always leaves fullscreen behind.
                    self.tabs[i].fullscreen = false;
                    if i == self.active { self.dirty = true }
                }
            }
            EngEvent::Loading { tab, on } => {
                if let Some(i) = self.tabs.iter().position(|t| t.conn.tab == tab) {
                    self.tabs[i].loading = on;
                    if i == self.active { self.dirty = true }
                }
            }
            EngEvent::Load { tab } => {
                if let Some(i) = self.tabs.iter().position(|t| t.conn.tab == tab) {
                    self.tabs[i].loading = false;
                    let url = self.tabs[i].url.clone();
                    let conn = self.tabs[i].conn.clone();
                    if !url.starts_with("about:") {
                        let r = conn.call_t(
                            "Runtime.evaluate",
                            serde_json::json!({ "expression": "document.title", "returnByValue": true }),
                            1800,
                        );
                        let title = r
                            .ok()
                            .and_then(|v| v.pointer("/result/value").and_then(|x| x.as_str()).map(|s| s.to_string()))
                            .unwrap_or_default();
                        self.tabs[i].title = title.clone();
                        self.store.history_add(&url, &title);
                        self.store.save_history();
                        self.fetch_icon(tab, conn.clone());
                    }
                    self.sync_session();
                    if i == self.active { self.dirty = true }
                }
            }
            EngEvent::Closed { tab } => {
                // Deliberate closes remove the tab first, so a matching tab here
                // means the browser connection died on its own.
                if let Some(i) = self.tabs.iter().position(|t| t.conn.tab == tab) {
                    self.tabs[i].failed = Some("Kết nối engine đã đóng".into());
                    self.engine_ok = false;
                    self.engine_err = "Chromium đã dừng".into();
                }
                self.dirty = true;
            }
            EngEvent::Dialog { tab, text } => {
                if let Some(t) = self.tabs.iter().find(|t| t.conn.tab == tab) {
                    let _ = t.conn.call_t(
                        "Page.handleJavaScriptDialog",
                        serde_json::json!({ "accept": true }),
                        1500,
                    );
                }
                self.toast(&format!("Hộp thoại: {}", text));
            }
            EngEvent::Info { msg, .. } => {
                self.toast(&msg);
            }
        }
    }

    pub fn toggle_bookmark(&mut self) {
        let Some(t) = self.active_tab() else { return };
        let url = t.url.clone();
        if url.starts_with("about:") {
            self.toast("Trang này không thể đánh dấu");
            return;
        }
        let title = if t.title.is_empty() { url.clone() } else { t.title.clone() };
        if let Some(pos) = self.store.bookmark_find(&url) {
            self.store.bookmarks.remove(pos);
            self.toast("Đã bỏ đánh dấu");
        } else {
            self.store.bookmarks.push(core::Bookmark { title, url });
            self.toast("Đã đánh dấu trang");
        }
        self.store.save_bookmarks();
        self.dirty = true;
    }

    pub fn is_bookmarked(&self) -> bool {
        self.active_tab()
            .map(|t| self.store.bookmark_find(&t.url).is_some())
            .unwrap_or(false)
    }

    pub fn clear_history(&mut self) {
        self.store.history.clear();
        self.store.save_history();
        self.toast("Đã xoá lịch sử");
        self.dirty = true;
    }

    pub fn cycle_engine(&mut self) {
        self.store.engine = (self.store.engine + 1) % core::ENGINES.len();
        self.store.save_settings();
        self.toast(&format!("Tìm kiếm: {}", core::ENGINES[self.store.engine].0));
        self.dirty = true;
    }

    pub fn cycle_theme(&mut self) {
        self.store.theme = match self.store.theme {
            ThemeMode::System => ThemeMode::Light,
            ThemeMode::Light => ThemeMode::Dark,
            ThemeMode::Dark => ThemeMode::System,
        };
        self.store.save_settings();
        self.dirty = true;
    }

    pub fn clear_cache(&mut self) {
        if let Some(t) = self.active_tab() {
            let _ = t.conn.call_t("Network.clearBrowserCache", serde_json::json!({}), 3000);
        }
        self.toast("Đã xoá bộ nhớ đệm");
    }

    pub fn clear_cookies(&mut self) {
        if let Some(t) = self.active_tab() {
            let _ = t.conn.call_t("Network.clearBrowserCookies", serde_json::json!({}), 3000);
        }
        self.toast("Đã xoá cookie");
    }
}
