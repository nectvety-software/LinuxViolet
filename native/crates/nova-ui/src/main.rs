//! `nova-ui` - minimal framebuffer launcher for the native initramfs.
//!
//! On device: draws on /dev/fb0 and reads the touchscreen. On the host:
//! `nova-ui --preview out.ppm [--screen services|log]` renders without
//! opening any device.

use std::time::Duration;

use nova_ui::app::{Action, App, Screen, BG, CH, CW};
use nova_ui::canvas::Canvas;
use nova_ui::fb::Fb;
use nova_ui::touch::{Touch, TouchEvent};

fn usage() -> &'static str {
    "nova-ui 0.1.0\n\
     usage: nova-ui [--preview OUT.ppm] [--screen home|services|log]\n"
}

fn note(msg: &str) {
    // Survives outside /run, so the ACM console can `cat` it after boot.
    use std::io::Write;
    if let Ok(mut f) = std::fs::OpenOptions::new()
        .create(true)
        .append(true)
        .open("/var/log/nova-ui.log")
    {
        let _ = writeln!(f, "{msg}");
    }
}

fn power(action: libc::c_int) {
    // SAFETY: sync takes no arguments; reboot(2) is the shutdown path for a
    // root process with CAP_SYS_BOOT (PID 1's child).
    unsafe {
        libc::sync();
        libc::reboot(action);
    }
    eprintln!(
        "nova-ui: cannot reboot: {}",
        std::io::Error::last_os_error()
    );
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mut preview: Option<String> = None;
    let mut screen = Screen::Home;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--preview" => {
                i += 1;
                preview = args.get(i).cloned();
            }
            "--screen" => {
                i += 1;
                screen = match args.get(i).map(String::as_str) {
                    Some("services") => Screen::Services,
                    Some("log") => Screen::Log,
                    _ => Screen::Home,
                };
            }
            "--version" | "-V" => {
                println!("nova-ui {}", env!("CARGO_PKG_VERSION"));
                return;
            }
            "--help" | "-h" => {
                print!("{}", usage());
                return;
            }
            other => {
                eprintln!("nova-ui: unknown argument {other}");
                std::process::exit(2);
            }
        }
        i += 1;
    }

    let mut app = App::new();
    app.screen = screen;
    match screen {
        Screen::Services => app.refresh_services(),
        Screen::Log => app.refresh_log(),
        Screen::Home => {}
    }
    let mut canvas = Canvas::new(CW, CH, BG);

    if let Some(path) = preview {
        app.draw(&mut canvas);
        if let Err(e) = std::fs::write(&path, canvas.to_ppm()) {
            eprintln!("nova-ui: {path}: {e}");
            std::process::exit(1);
        }
        println!("preview written: {path}");
        return;
    }

    let mut fb = match Fb::open() {
        Ok(f) => {
            let (w, h) = f.size();
            note(&format!("display: DRM/fbdev ok {w}x{h}"));
            f
        }
        Err(e) => {
            note(&format!("display: open failed: {e}"));
            eprintln!("nova-ui: display: {e}");
            std::process::exit(1);
        }
    };
    let mut touch = match Touch::open() {
        Ok(t) => Some(t),
        Err(e) => {
            note(&format!("touch: open failed: {e}"));
            eprintln!("nova-ui: no touchscreen ({e}), static screen");
            None
        }
    };

    loop {
        app.draw(&mut canvas);
        fb.present(&canvas);
        if let Some(t) = touch.as_mut() {
            for ev in t.drain().unwrap_or_default() {
                let TouchEvent::Up(x, y) = ev else { continue };
                let (ox, oy, vw, vh) = fb.view(CW, CH);
                let cx = (x - ox) * CW as i32 / vw.max(1) as i32;
                let cy = (y - oy) * CH as i32 / vh.max(1) as i32;
                let action = app.tap(cx, cy);
                match action {
                    Action::Reboot => power(libc::RB_AUTOBOOT),
                    Action::PowerOff => power(libc::RB_POWER_OFF),
                    other => app.apply(other),
                }
                app.pressed = None;
            }
        }
        std::thread::sleep(Duration::from_millis(40));
    }
}
