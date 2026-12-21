//! Native UI state and drawing (home, services, log).

use std::io::{Read, Write};
use std::os::unix::net::UnixStream;
use std::time::Duration;

use nova_ipc::Message;

use crate::canvas::{rgb, Canvas};

pub const CW: usize = 720;
pub const CH: usize = 1560;

pub const BG: u16 = rgb(14, 18, 24);
pub const SURFACE: u16 = rgb(28, 34, 48);
pub const SURFACE_HI: u16 = rgb(44, 54, 74);
pub const INK: u16 = rgb(236, 240, 246);
pub const INK2: u16 = rgb(150, 162, 180);
pub const ACCENT: u16 = rgb(120, 150, 255);
pub const GOOD: u16 = rgb(88, 204, 132);
pub const DANGER: u16 = rgb(255, 110, 100);

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Screen {
    Home,
    Services,
    Log,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Action {
    OpenServices,
    OpenLog,
    Reboot,
    PowerOff,
    Back,
    None,
}

#[derive(Debug, Clone, Copy)]
pub struct Card {
    pub x: i32,
    pub y: i32,
    pub w: i32,
    pub h: i32,
    pub action: Action,
}

pub struct App {
    pub screen: Screen,
    pub services: Vec<String>,
    pub log: Vec<String>,
    pub status: String,
    pub pressed: Option<usize>,
}

impl Default for App {
    fn default() -> Self {
        App {
            screen: Screen::Home,
            services: Vec::new(),
            log: Vec::new(),
            status: String::new(),
            pressed: None,
        }
    }
}

fn tile_grid() -> [(i32, i32); 4] {
    let m = 24;
    let gap = 16;
    let w = (CW as i32 - 2 * m - gap) / 2;
    let h = 190;
    let y0 = 260;
    [
        (m, y0),
        (m + w + gap, y0),
        (m, y0 + h + gap),
        (m + w + gap, y0 + h + gap),
    ]
}

pub fn wrap(text: &str, max: usize) -> Vec<String> {
    let mut out = Vec::new();
    let mut line = String::new();
    for word in text.split_whitespace() {
        if !line.is_empty() && line.chars().count() + 1 + word.chars().count() > max {
            out.push(std::mem::take(&mut line));
        }
        if !line.is_empty() {
            line.push(' ');
        }
        line.push_str(word);
    }
    if !line.is_empty() {
        out.push(line);
    }
    if out.is_empty() {
        out.push(String::new());
    }
    out
}

/// Queries nova-serviced over its socket (`list`).
pub fn query_services(socket: &str) -> Result<Vec<String>, String> {
    let mut s = UnixStream::connect(socket).map_err(|e| format!("connect: {e}"))?;
    let _ = s.set_read_timeout(Some(Duration::from_millis(400)));
    let mut out = Vec::new();
    Message::Command("list".into()).encode(&mut out);
    s.write_all(&out).map_err(|e| e.to_string())?;
    let mut buf = [0u8; 8192];
    let n = s.read(&mut buf).map_err(|e| e.to_string())?;
    match Message::decode(&buf[..n]) {
        Some((Message::Reply(text), _)) => Ok(text.lines().map(str::to_string).collect()),
        _ => Err("invalid reply".into()),
    }
}

pub fn read_log(path: &str, max: usize) -> Vec<String> {
    let text = std::fs::read_to_string(path).unwrap_or_default();
    let lines: Vec<&str> = text.lines().collect();
    lines[lines.len().saturating_sub(max)..]
        .iter()
        .map(|s| s.to_string())
        .collect()
}

impl App {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn refresh_services(&mut self) {
        match query_services("/run/nova/service.sock") {
            Ok(lines) => {
                self.services = lines;
                self.status = "nova-serviced: OK".into();
            }
            Err(e) => {
                self.services = vec![format!("nova-serviced: {e}")];
                self.status = "nova-serviced: khong ket noi".into();
            }
        }
    }

    pub fn refresh_log(&mut self) {
        self.log = read_log("/run/nova-init.log", 40);
        if self.log.is_empty() {
            self.log = vec!["(chua co /run/nova-init.log)".into()];
        }
    }

    pub fn cards(&self) -> Vec<Card> {
        let mut out = Vec::new();
        match self.screen {
            Screen::Home => {
                let actions = [
                    Action::OpenServices,
                    Action::OpenLog,
                    Action::Reboot,
                    Action::PowerOff,
                ];
                for (i, (x, y)) in tile_grid().iter().enumerate() {
                    let m = 24;
                    let gap = 16;
                    let w = (CW as i32 - 2 * m - gap) / 2;
                    out.push(Card {
                        x: *x,
                        y: *y,
                        w,
                        h: 190,
                        action: actions[i],
                    });
                }
            }
            Screen::Services | Screen::Log => {
                out.push(Card {
                    x: 24,
                    y: CH as i32 - 140,
                    w: CW as i32 - 48,
                    h: 100,
                    action: Action::Back,
                });
            }
        }
        out
    }

    /// Returns the action under the point, if any.
    pub fn tap(&mut self, x: i32, y: i32) -> Action {
        for (i, c) in self.cards().iter().enumerate() {
            if x >= c.x && x < c.x + c.w && y >= c.y && y < c.y + c.h {
                self.pressed = Some(i);
                return c.action;
            }
        }
        Action::None
    }

    pub fn apply(&mut self, action: Action) {
        match action {
            Action::OpenServices => {
                self.screen = Screen::Services;
                self.refresh_services();
            }
            Action::OpenLog => {
                self.screen = Screen::Log;
                self.refresh_log();
            }
            Action::Back => self.screen = Screen::Home,
            _ => {}
        }
    }

    fn header(&self, c: &mut Canvas, title: &str) {
        c.text(24, 40, 5, INK, title);
        c.text(24, 100, 2, INK2, "Nova Native userspace - ABI v10");
        c.fill_rect(24, 140, CW as i32 - 48, 2, SURFACE_HI);
    }

    fn draw_home(&self, c: &mut Canvas) {
        self.header(c, "NovaLinux");
        let labels = ["Services", "Log", "Reboot", "Power off"];
        let glyphs = ["S", "L", "R", "P"];
        let colors = [ACCENT, GOOD, rgb(255, 190, 90), DANGER];
        for (i, card) in self.cards().iter().enumerate() {
            let pressed = self.pressed == Some(i);
            c.rounded_rect(
                card.x,
                card.y,
                card.w,
                card.h,
                24,
                if pressed { SURFACE_HI } else { SURFACE },
            );
            c.rounded_rect(card.x + 20, card.y + 20, 72, 72, 20, colors[i]);
            c.text_centered(card.x + 56, card.y + 34, 6, BG, glyphs[i]);
            c.text(card.x + 20, card.y + 118, 3, INK, labels[i]);
        }
        c.text(
            24,
            CH as i32 - 80,
            2,
            INK2,
            "Cham de mo - nova-ui tren /dev/fb0",
        );
    }

    fn draw_list(&self, c: &mut Canvas, title: &str, lines: &[String]) {
        self.header(c, title);
        let mut y = 190;
        for line in lines {
            for part in wrap(line, 84) {
                if y > CH as i32 - 200 {
                    break;
                }
                c.text(24, y, 1, INK, &part);
                y += 14;
            }
            y += 4;
        }
        if let Some(card) = self.cards().first() {
            c.rounded_rect(card.x, card.y, card.w, card.h, 22, SURFACE);
            c.text_centered(CW as i32 / 2, card.y + 38, 3, INK, "Back");
        }
    }

    pub fn draw(&self, c: &mut Canvas) {
        c.clear(BG);
        match self.screen {
            Screen::Home => self.draw_home(c),
            Screen::Services => self.draw_list(c, "Services", &self.services),
            Screen::Log => self.draw_list(c, "Log", &self.log),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn wraps_by_words() {
        assert_eq!(wrap("a b c d", 3), vec!["a b", "c d"]);
        assert_eq!(wrap("", 10), vec![""]);
        assert_eq!(wrap("longword", 3), vec!["longword"]);
    }

    #[test]
    fn home_tiles_hit_test() {
        let mut app = App::new();
        assert_eq!(app.tap(100, 300), Action::OpenServices);
        assert_eq!(app.tap(600, 300), Action::OpenLog);
        assert_eq!(app.tap(100, 500), Action::Reboot);
        assert_eq!(app.tap(600, 500), Action::PowerOff);
        assert_eq!(app.tap(10, 10), Action::None);
    }

    #[test]
    fn screens_navigate() {
        let mut app = App::new();
        app.apply(Action::OpenServices);
        assert_eq!(app.screen, Screen::Services);
        assert_eq!(app.tap(CW as i32 / 2, CH as i32 - 100), Action::Back);
        app.apply(Action::Back);
        assert_eq!(app.screen, Screen::Home);
    }

    #[test]
    fn draws_without_panicking() {
        let app = App::new();
        let mut c = Canvas::new(CW, CH, BG);
        app.draw(&mut c);
        assert!(c.px.iter().any(|v| *v != BG));
    }
}
