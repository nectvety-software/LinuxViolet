//! `nova-camraw` - read a Spectra RAW10 capture, demosaic it and show/save it.
//!
//!   nova-camraw <raw> <w> <h> <rggb|bggr|grbg|gbrg> <out.ppm> [--display]
//!
//! `--display` draws the frame on the panel through DRM (Nova UI) and holds it
//! for a few seconds; without a display the PPM is still written.

use nova_device::raw::{
    demosaic, rgb24_to_rgb565, scale_rgb24, unpack_raw10, write_ppm, Bayer,
};
use nova_ui::canvas::Canvas;
use nova_ui::fb::Fb;

const SCREEN_W: usize = 720;
const SCREEN_H: usize = 1560;

fn usage() -> &'static str {
    "nova-camraw 0.1.0\n\
     usage: nova-camraw <raw> <w> <h> <rggb|bggr|grbg|gbrg> <out.ppm> [--display]\n"
}

fn run(args: &[String]) -> Result<(), String> {
    if args.len() < 5 {
        print!("{}", usage());
        return Ok(());
    }
    let data = std::fs::read(&args[0]).map_err(|e| format!("{}: {e}", args[0]))?;
    let w: usize = args[1].parse().map_err(|_| "bad width".to_string())?;
    let h: usize = args[2].parse().map_err(|_| "bad height".to_string())?;
    let bayer = Bayer::parse(&args[3]).ok_or("bayer must be rggb|bggr|grbg|gbrg")?;
    let out = &args[4];
    let display = args.iter().any(|a| a == "--display");

    let mosaic = unpack_raw10(&data);
    let need = w * h;
    if mosaic.len() < need {
        return Err(format!("raw too short: {} < {need}", mosaic.len()));
    }
    let rgb = demosaic(&mosaic[..need], w, h, bayer);
    write_ppm(out, &rgb, w, h).map_err(|e| e.to_string())?;
    println!("wrote {out} {w}x{h} bayer={}", args[3]);

    if display {
        let mut fb = Fb::open().map_err(|e| format!("display: {e}"))?;
        let mut canvas = Canvas::new(SCREEN_W, SCREEN_H, 0);
        // Fit to width, centre vertically.
        let dst_w = SCREEN_W;
        let dst_h = (h * dst_w / w.max(1)).min(SCREEN_H);
        let scaled = scale_rgb24(&rgb, w, h, dst_w, dst_h);
        let px = rgb24_to_rgb565(&scaled);
        let y0 = (SCREEN_H - dst_h) / 2;
        for y in 0..dst_h {
            for x in 0..dst_w {
                canvas.px[(y0 + y) * SCREEN_W + x] = px[y * dst_w + x];
            }
        }
        fb.present(&canvas);
        println!("displayed for 5 s");
        std::thread::sleep(std::time::Duration::from_secs(5));
    }
    Ok(())
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-camraw {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if let Err(e) = run(&args) {
        eprintln!("nova-camraw: {e}");
        std::process::exit(1);
    }
}
