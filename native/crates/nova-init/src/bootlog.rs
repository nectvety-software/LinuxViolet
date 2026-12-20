//! Boot logo + terminal-style log screens shown before services start.
//!
//! The old system showed `nova-boot`: a terminal with the driver/firmware
//! bring-up log before the launcher. The native init reproduces that shape:
//! a logo frame, then a log frame with the real steps this init performed
//! (mounts, userdata, USB, subsystems, services), then it releases DRM
//! master so the VQGraphies shell can take over the panel.

use std::time::Duration;

use nova_logging::Logger;
use nova_ui::canvas::{rgb, Canvas};
use nova_ui::fb::Fb;

pub const W: usize = 720;
pub const H: usize = 1560;

const BG: u16 = rgb(10, 13, 18);
const PANEL: u16 = rgb(20, 26, 36);
const INK: u16 = rgb(232, 238, 246);
const DIM: u16 = rgb(132, 146, 166);
const OK: u16 = rgb(96, 210, 140);
const WARN: u16 = rgb(240, 190, 80);
const ACCENT: u16 = rgb(120, 150, 255);

pub struct BootLog {
    fb: Option<Fb>,
    canvas: Canvas,
    lines: Vec<(String, u16)>,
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

    pub fn logo(&mut self) {
        let c = &mut self.canvas;
        c.clear(BG);
        let cx = W as i32 / 2;
        c.rounded_rect(cx - 96, 520, 192, 192, 44, PANEL);
        c.text_centered(cx, 566, 11, ACCENT, "N");
        c.text_centered(cx, 780, 6, INK, "NovaLinux");
        c.text_centered(cx, 862, 2, DIM, "Nova Native Userspace");
        c.text_centered(cx, 1436, 2, DIM, "aarch64 - kernel 4.14");
    }

    fn push(&mut self, tag: &str, color: u16, text: &str) {
        self.lines.push((format!("[{tag:>4}] {text}"), color));
    }

    pub fn ok(&mut self, text: &str) {
        self.push(" OK ", OK, text);
    }

    pub fn warn(&mut self, text: &str) {
        self.push("WARN", WARN, text);
    }

    pub fn info(&mut self, text: &str) {
        self.push(" .. ", DIM, text);
    }

    /// Draws the log screen line by line, presenting after each line so the
    /// panel shows the boot log progressing like the old terminal.
    pub fn log_screen_animated(&mut self, line_ms: u64) {
        self.canvas.clear(BG);
        self.canvas.text(24, 24, 3, ACCENT, "nova-init");
        self.canvas.text(
            W as i32 - 24 - Canvas::text_width(2, "0.1.0"),
            30,
            2,
            DIM,
            "0.1.0",
        );
        self.canvas
            .text(24, 64, 2, DIM, "Nova Native Userspace - boot log");
        self.canvas.fill_rect(24, 96, W as i32 - 48, 2, PANEL);
        self.present();
        let mut y = 118;
        for (line, color) in self.lines.clone() {
            self.canvas.text(24, y, 2, color, &line);
            self.present_rect(24, y, W as i32 - 48, 24);
            if line_ms > 0 {
                std::thread::sleep(Duration::from_millis(line_ms));
            }
            y += 24;
            if y > H as i32 - 120 {
                break;
            }
        }
        self.canvas.text(24, y, 2, OK, "_");
        self.canvas.fill_rect(24, H as i32 - 76, W as i32 - 48, 2, PANEL);
        self.canvas.text(24, H as i32 - 56, 2, DIM, "Starting services...");
        self.present_rect(24, y, W as i32 - 48, H as i32 - y - 40);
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
        out.push((state == "ONLINE", format!("{name} {}", if state.is_empty() { "?" } else { &state })));
    }
    out
}
