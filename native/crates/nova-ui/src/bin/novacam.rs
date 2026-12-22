//! `novacam` - Rust camera app for the Nova Native display.
//!
//!   novacam [--device /dev/videoN] [--ppm OUT]
//!       Live viewfinder from a V4L2 capture node; tap the shutter circle to
//!       save a snapshot under /opt/storage/Pictures, long press to exit.
//!       `--ppm OUT` grabs exactly one frame without a display and exits.
//!   novacam --raw FILE W H <rggb|bggr|grbg|gbrg> [--ppm OUT]
//!       Shows/saves an ISP RAW10 capture (the path camctl writes).
//!
//! It talks to the kernel through the standard V4L2 interface (the driver
//! contract), so it works with any capture node the camera driver exposes.

use std::time::{Duration, Instant};

use nova_device::raw::{
    demosaic, rgb24_to_rgb565, scale_rgb24, unpack_raw10, write_ppm, Bayer,
};
use nova_device::v4l2::{list_devices, Capture, Frame};
use nova_ui::canvas::{rgb, Canvas};
use nova_ui::fb::Fb;
use nova_ui::touch::{Touch, TouchEvent};

const W: usize = 720;
const H: usize = 1560;
const SHUTTER_R: i32 = 80;

fn usage() -> &'static str {
    "novacam 0.1.0\n\
     usage: novacam [--device /dev/videoN] [--ppm OUT]\n\
            novacam --raw FILE W H <rggb|bggr|grbg|gbrg> [--ppm OUT]\n"
}

fn rgb565_of(frame: &Frame) -> Option<Vec<u16>> {
    let rgb = frame.rgb24()?;
    let scaled = scale_rgb24(
        &rgb,
        frame.width as usize,
        frame.height as usize,
        W,
        H,
    );
    Some(rgb24_to_rgb565(&scaled))
}

fn save_snapshot(frame: &Frame) -> Result<String, String> {
    let dir = "/opt/storage/Pictures";
    std::fs::create_dir_all(dir).map_err(|e| e.to_string())?;
    let path = format!("{dir}/cam-{}.ppm", std::process::id());
    match frame.rgb24() {
        Some(rgb) => {
            write_ppm(&path, &rgb, frame.width as usize, frame.height as usize)
                .map_err(|e| e.to_string())?;
        }
        None => {
            std::fs::write(&path, &frame.data).map_err(|e| e.to_string())?;
        }
    }
    Ok(path)
}

fn draw_hud(canvas: &mut Canvas, shots: u32) {
    let cx = W as i32 / 2;
    let cy = H as i32 - 140;
    canvas.rounded_rect(cx - SHUTTER_R, cy - SHUTTER_R, SHUTTER_R * 2,
                        SHUTTER_R * 2, SHUTTER_R, rgb(235, 240, 250));
    canvas.rounded_rect(cx - SHUTTER_R + 12, cy - SHUTTER_R + 12,
                        SHUTTER_R * 2 - 24, SHUTTER_R * 2 - 24,
                        SHUTTER_R - 12, rgb(40, 46, 60));
    canvas.text(24, H as i32 - 300, 2, rgb(235, 240, 250),
                &format!("Da chup: {shots}"));
    canvas.text(24, H as i32 - 270, 2, rgb(150, 165, 185),
                "Cham vong tron: chup  -  Giu: thoat");
}

fn run_raw(
    file: &str,
    w: usize,
    h: usize,
    bayer: Bayer,
    ppm: Option<&str>,
) -> Result<(), String> {
    let data = std::fs::read(file).map_err(|e| format!("{file}: {e}"))?;
    let mosaic = unpack_raw10(&data);
    if mosaic.len() < w * h {
        return Err(format!("raw too short: {} < {}", mosaic.len(), w * h));
    }
    let rgb24 = demosaic(&mosaic[..w * h], w, h, bayer);
    if let Some(out) = ppm {
        return write_ppm(out, &rgb24, w, h).map_err(|e| e.to_string());
    }
    let mut canvas = Canvas::new(W, H, rgb(8, 10, 14));
    let scaled = scale_rgb24(&rgb24, w, h, W, H);
    let px = rgb24_to_rgb565(&scaled);
    canvas.px.copy_from_slice(&px);
    let mut fb = Fb::open().map_err(|e| format!("display: {e}"))?;
    fb.present(&canvas);
    Ok(())
}

fn run_live(device: Option<&str>, ppm: Option<&str>) -> Result<(), String> {
    let dev = match device {
        Some(d) => d.to_string(),
        None => list_devices()
            .into_iter()
            .find(|d| d.can_capture())
            .map(|d| d.path)
            .ok_or("no V4L2 capture device")?,
    };
    println!("novacam: {dev}");
    let mut cap = Capture::open(&dev, 1280, 720).map_err(|e| e.to_string())?;
    println!(
        "novacam: {}x{} format 0x{:x}",
        cap.width(),
        cap.height(),
        cap.pixel_format()
    );
    let mut canvas = Canvas::new(W, H, rgb(8, 10, 14));
    let mut fb = Fb::open().ok();
    let mut touch = Touch::open().ok();
    let mut shots = 0u32;
    let mut last: Option<Frame> = None;
    let start = Instant::now();
    loop {
        if let Some(frame) = cap.grab(500).map_err(|e| e.to_string())? {
            if let Some(px) = rgb565_of(&frame) {
                canvas.px.copy_from_slice(&px);
            }
            draw_hud(&mut canvas, shots);
            if let Some(fb) = fb.as_mut() {
                fb.present(&canvas);
            }
            if let Some(out) = ppm {
                return match frame.rgb24() {
                    Some(rgb) => {
                        write_ppm(out, &rgb, frame.width as usize, frame.height as usize)
                            .map_err(|e| e.to_string())
                    }
                    None => std::fs::write(out, &frame.data).map_err(|e| e.to_string()),
                };
            }
            last = Some(frame);
        }
        if let Some(t) = touch.as_mut() {
            for ev in t.drain().unwrap_or_default() {
                match ev {
                    TouchEvent::Up(x, y) => {
                        let dx = x - W as i32 / 2;
                        let dy = y - (H as i32 - 140);
                        if dx * dx + dy * dy <= SHUTTER_R * SHUTTER_R {
                            if let Some(frame) = last.as_ref() {
                                match save_snapshot(frame) {
                                    Ok(path) => {
                                        shots += 1;
                                        println!("novacam: saved {path}");
                                    }
                                    Err(e) => eprintln!("novacam: save: {e}"),
                                }
                            }
                        }
                    }
                    _ => {}
                }
            }
        }
        // Headless run: no display and no touch, stop after a few seconds.
        if fb.is_none() && start.elapsed() > Duration::from_secs(3) {
            return Ok(());
        }
    }
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("novacam {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    let mut device: Option<String> = None;
    let mut ppm: Option<String> = None;
    let mut raw: Option<(String, usize, usize, Bayer)> = None;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--device" => {
                i += 1;
                device = args.get(i).cloned();
            }
            "--ppm" => {
                i += 1;
                ppm = args.get(i).cloned();
            }
            "--raw" => {
                let file = args.get(i + 1).cloned().unwrap_or_default();
                let w: usize = args.get(i + 2).and_then(|s| s.parse().ok()).unwrap_or(0);
                let h: usize = args.get(i + 3).and_then(|s| s.parse().ok()).unwrap_or(0);
                let bayer = args
                    .get(i + 4)
                    .and_then(|s| Bayer::parse(s))
                    .unwrap_or(Bayer::Rggb);
                raw = Some((file, w, h, bayer));
                i += 4;
            }
            other => {
                eprintln!("novacam: unknown argument {other}");
                print!("{}", usage());
                std::process::exit(2);
            }
        }
        i += 1;
    }
    let result = match raw {
        Some((file, w, h, bayer)) => {
            if w == 0 || h == 0 {
                Err("--raw needs width and height".to_string())
            } else {
                run_raw(&file, w, h, bayer, ppm.as_deref())
            }
        }
        None => run_live(device.as_deref(), ppm.as_deref()),
    };
    if let Err(e) = result {
        eprintln!("novacam: {e}");
        std::process::exit(1);
    }
}
