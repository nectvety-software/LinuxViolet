use nova_media::convert::{convert, View};
use nova_media::ff;
use nova_media::video::{Decoder, PacketOut};
use std::time::Instant;

fn main() {
    let path = std::env::args().nth(1).expect("path");
    let sw = 1080i32;
    let sh = 2340i32;
    let mut dec = match Decoder::open(&path) {
        Ok(d) => d,
        Err(e) => {
            eprintln!("open: {e}");
            std::process::exit(1);
        }
    };
    let info = dec.info();
    let disp_w = info.width as f32;
    let disp_h = info.height as f32;
    let scale = (sw as f32 / disp_w).min(sh as f32 / disp_h);
    let dw = ((disp_w * scale).round() as i32).max(1);
    let dh = ((disp_h * scale).round() as i32).max(1);
    let mut rgb = Vec::new();
    let mut frames = 0u64;
    let mut audio_pkts = 0u64;
    let mut decode_ns = 0u128;
    let mut conv_ns = 0u128;
    let t_all = Instant::now();
    loop {
        let t0 = Instant::now();
        match dec.next() {
            Ok(PacketOut::Video(f)) => {
                decode_ns += t0.elapsed().as_nanos();
                let view = View {
                    src_x: 0.0,
                    src_y: 0.0,
                    src_w: f.width as f32,
                    src_h: f.height as f32,
                    rotation: f.rotation,
                    full_range: matches!(
                        f.format,
                        ff::PF_YUVJ420P | ff::PF_YUVJ422P | ff::PF_YUVJ444P
                    ),
                    bt709: f.color_space == ff::COL_BT709,
                };
                let t1 = Instant::now();
                convert(&f, &view, dw, dh, &mut rgb);
                conv_ns += t1.elapsed().as_nanos();
                frames += 1;
            }
            Ok(PacketOut::Audio(_)) => {
                audio_pkts += 1;
            }
            Ok(PacketOut::Eof) => break,
            Err(e) => {
                eprintln!("decode error: {e}");
                break;
            }
        }
    }
    dec.close();
    let total_ms = t_all.elapsed().as_secs_f64() * 1000.0;
    let n = frames.max(1) as f64;
    println!(
        "frames={} audio_pkts={} dst={}x{} total_ms={:.1} decode_avg_ms={:.2} conv_avg_ms={:.2} combined_avg_ms={:.2} potential_fps={:.1}",
        frames,
        audio_pkts,
        dw,
        dh,
        total_ms,
        decode_ns as f64 / 1e6 / n,
        conv_ns as f64 / 1e6 / n,
        total_ms / n,
        n * 1000.0 / total_ms,
    );
}
