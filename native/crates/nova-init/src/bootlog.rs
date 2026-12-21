//! Terminal-style boot log shown before services start, matching the old
//! `nova-boot` screen: a green prompt header, `[ OK ]`/`[WARN]`/`[INFO]`
//! markers, a footer with the mobile/Wi-Fi/firmware states and a blinking
//! block cursor, revealed line by line.
//!
//! The log contains the real steps this init performed (mounts, userdata,
//! USB, subsystems, HAL census, firmware, services), drawn only into the
//! changed region so the panel does not flicker. Afterwards DRM master is
//! released so the VQGraphies shell can take over.

use std::time::Duration;

use nova_logging::Logger;
use nova_ui::canvas::{rgb, Canvas};
use nova_ui::fb::Fb;

pub const W: usize = 720;
pub const H: usize = 1560;

const BG: u16 = rgb(8, 10, 14);
const PANEL: u16 = rgb(20, 26, 36);
const INK: u16 = rgb(232, 238, 246);
const DIM: u16 = rgb(120, 134, 154);
const GREEN: u16 = rgb(96, 210, 140);
const YELLOW: u16 = rgb(240, 190, 80);
const RED: u16 = rgb(255, 100, 90);
const CYAN: u16 = rgb(110, 200, 220);
const ACCENT: u16 = rgb(120, 150, 255);
const LINE: u16 = rgb(40, 48, 60);

pub struct BootLog {
    fb: Option<Fb>,
    canvas: Canvas,
    lines: Vec<(String, u16)>,
}

fn state_label(path: &str) -> &'static str {
    match std::fs::read_to_string(path).unwrap_or_default().trim() {
        "ok" => "OK",
        "warn" => "ERR",
        _ => "WAIT",
    }
}

impl BootLog {
    pub fn open(logger: &Logger) -> Self {
        let fb = match Fb::open() {
            Ok(f) => {
                let (w, h) = f.size();
                logger.info(&format!("boot log display {w}x{h}"));
                Some(f)
            }
            Err(e) => {
                logger.warn(&format!("boot log display: {e}"));
                None
            }
        };
        BootLog {
            fb,
            canvas: Canvas::new(W, H, BG),
            lines: Vec::new(),
        }
    }

    pub fn present(&mut self) {
        if let Some(fb) = self.fb.as_mut() {
            fb.present(&self.canvas);
        }
    }

    pub fn present_rect(&mut self, x: i32, y: i32, w: i32, h: i32) {
        if let Some(fb) = self.fb.as_mut() {
            fb.present_rect(&self.canvas, x, y, w, h);
        }
    }

    /// Optional brand frame (`boot_logo_ms > 0`).
    pub fn logo(&mut self) {
        let c = &mut self.canvas;
        c.clear(BG);
        let cx = W as i32 / 2;
        c.rounded_rect(cx - 96, 520, 192, 192, 44, PANEL);
        c.text_centered(cx, 566, 11, ACCENT, "N");
        c.text_centered(cx, 780, 6, INK, "NovaLinux");
        c.text_centered(cx, 862, 2, DIM, "Nova Native Userspace");
    }

    fn marker(&mut self, tag: &str, color: u16, text: &str) {
        self.lines.push((format!("{tag} {text}"), color));
    }

    pub fn ok(&mut self, text: &str) {
        self.marker("[ OK ]", GREEN, text);
    }

    pub fn warn(&mut self, text: &str) {
        self.marker("[WARN]", YELLOW, text);
    }

    pub fn fail(&mut self, text: &str) {
        self.marker("[FAIL]", RED, text);
    }

    pub fn info(&mut self, text: &str) {
        self.marker("[INFO]", DIM, text);
    }

    pub fn deferred(&mut self, text: &str) {
        self.marker("[DEF ]", CYAN, text);
    }

    fn header(&mut self) {
        let prompt = "nova@violet:~$ ";
        let cmd = "nova-init --boot";
        self.canvas.clear(BG);
        self.canvas.text(24, 24, 3, GREEN, prompt);
        let x = 24 + Canvas::text_width(3, prompt);
        self.canvas.text(x, 24, 3, INK, cmd);
        let x2 = x + Canvas::text_width(3, cmd);
        let tag = "  - NovaLinux terminal - SM6150";
        if x2 + Canvas::text_width(2, tag) < W as i32 - 24 {
            self.canvas.text(x2, 32, 2, DIM, tag);
        }
        self.canvas.fill_rect(24, 96, W as i32 - 48, 2, LINE);
    }

    fn footer(&mut self, y: i32) {
        self.canvas
            .fill_rect(24, H as i32 - 76, W as i32 - 48, 2, LINE);
        let status = format!(
            "mobile:{} wifi:{} fw:{}",
            state_label("/run/boot-st.mobile"),
            state_label("/run/boot-st.wifi"),
            state_label("/run/boot-st.fw")
        );
        self.canvas.text(24, H as i32 - 56, 2, DIM, &status);
        let right = "aarch64 - 4.14";
        let rx = W as i32 - 24 - Canvas::text_width(2, right);
        if rx > 24 + Canvas::text_width(2, &status) + 16 {
            self.canvas.text(rx, H as i32 - 56, 2, DIM, right);
        }
        let _ = y;
    }

    /// Types the log out character by character (terminal feel), presenting
    /// only the cell just drawn. `char_ms` is the typing pace per character
    /// and `line_ms` the pause between lines.
    pub fn log_screen_animated(&mut self, char_ms: u64, line_ms: u64) {
        self.header();
        self.present();
        let mut y = 118;
        for (line, color) in self.lines.clone() {
            let marker_len = 6.min(line.chars().count());
            let mut x = 24;
            for (i, ch) in line.chars().enumerate() {
                let c = if i < marker_len {
                    color
                } else if color == DIM {
                    DIM
                } else {
                    INK
                };
                self.canvas.glyph(x, y, 2, c, ch);
                self.present_rect(x, y, 16, 24);
                if char_ms > 0 {
                    std::thread::sleep(Duration::from_millis(char_ms));
                }
                x += 16;
                if x > W as i32 - 40 {
                    break;
                }
            }
            if line_ms > 0 {
                std::thread::sleep(Duration::from_millis(line_ms));
            }
            y += 24;
            if y > H as i32 - 120 {
                break;
            }
        }
        // Block cursor under the last line.
        self.canvas.fill_rect(24, y + 2, 10, 16, GREEN);
        self.present_rect(24, y, W as i32 - 48, 24);
        self.footer(y);
        self.present_rect(24, H as i32 - 80, W as i32 - 48, 80);
    }

    /// Releases DRM master and drops the display so the shell can own it.
    pub fn handoff(&mut self) {
        if let Some(fb) = self.fb.as_ref() {
            fb.drop_master();
        }
        self.fb = None;
    }

    pub fn hold(ms: u64) {
        if ms > 0 {
            std::thread::sleep(Duration::from_millis(ms));
        }
    }
}

/// Qualcomm subsystem states (adsp, modem, cdsp, ...) from sysfs, read-only.
pub fn subsystem_lines() -> Vec<(bool, String)> {
    let mut out = Vec::new();
    for i in 0..8 {
        let base = format!("/sys/bus/msm_subsys/devices/subsys{i}");
        let name = std::fs::read_to_string(format!("{base}/name"))
            .unwrap_or_default()
            .trim()
            .to_string();
        if name.is_empty() {
            continue;
        }
        let state = std::fs::read_to_string(format!("{base}/state"))
            .unwrap_or_default()
            .trim()
            .to_string();
        out.push((
            state == "ONLINE",
            format!("{name} {}", if state.is_empty() { "?" } else { &state }),
        ));
    }
    out
}
