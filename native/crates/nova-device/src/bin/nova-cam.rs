//! `nova-cam` - V4L2 capture CLI (no libv4l, no Alpine).
//!
//!   nova-cam list
//!   nova-cam capture <dev> <out.ppm|.jpg> [width height]

use nova_device::v4l2::{list_devices, Capture, FMT_MJPEG, FMT_RGB565, FMT_YUYV};

fn format_name(f: u32) -> &'static str {
    match f {
        FMT_YUYV => "YUYV",
        FMT_MJPEG => "MJPEG",
        FMT_RGB565 => "RGB565",
        _ => "unknown",
    }
}

fn usage() -> &'static str {
    "nova-cam 0.1.0\n\
     usage: nova-cam list\n\
            nova-cam capture <dev> <out.ppm|.jpg> [width height]\n"
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-cam {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    let result: Result<(), String> = (|| {
        match args.first().map(String::as_str) {
            Some("list") => {
                let devices = list_devices();
                if devices.is_empty() {
                    println!("no V4L2 devices");
                }
                for d in devices {
                    println!(
                        "{} driver={} card={} caps=0x{:x} capture={}",
                        d.path,
                        d.driver,
                        d.card,
                        d.capabilities,
                        d.can_capture()
                    );
                }
            }
            Some("capture") => {
                let dev = args.get(1).ok_or("capture needs a device")?;
                let out = args.get(2).ok_or("capture needs an output path")?;
                let w: u32 = args.get(3).and_then(|s| s.parse().ok()).unwrap_or(640);
                let h: u32 = args.get(4).and_then(|s| s.parse().ok()).unwrap_or(480);
                let mut cap = Capture::open(dev, w, h).map_err(|e| e.to_string())?;
                println!(
                    "{}x{} format {}",
                    cap.width(),
                    cap.height(),
                    format_name(cap.pixel_format())
                );
                let frame = loop {
                    if let Some(f) = cap.grab(3000).map_err(|e| e.to_string())? {
                        break f;
                    }
                };
                if frame.is_mjpeg() || out.ends_with(".jpg") {
                    std::fs::write(out, &frame.data).map_err(|e| e.to_string())?;
                } else if let Some(rgb) = frame.rgb24() {
                    let mut ppm =
                        format!("P6\n{} {}\n255\n", frame.width, frame.height).into_bytes();
                    ppm.extend_from_slice(&rgb);
                    std::fs::write(out, ppm).map_err(|e| e.to_string())?;
                } else {
                    return Err(format!(
                        "no conversion for format {}",
                        format_name(frame.pixel_format)
                    ));
                }
                println!(
                    "wrote {out} ({} bytes, sequence {})",
                    frame.data.len(),
                    frame.sequence
                );
            }
            _ => print!("{}", usage()),
        }
        Ok(())
    })();
    if let Err(e) = result {
        eprintln!("nova-cam: {e}");
        std::process::exit(1);
    }
}
