use nova_media::convert::{convert, View};
use nova_media::video::VideoFrameData;
use std::time::Instant;

fn main() {
    let w = 1280usize;
    let h = 720usize;
    let cw = w / 2;
    let ch = h / 2;
    let mut y = vec![0u8; w * h];
    let mut u = vec![0u8; cw * ch];
    let mut v = vec![0u8; cw * ch];
    for row in 0..h {
        for x in 0..w {
            y[row * w + x] = ((x + row) & 255) as u8;
        }
    }
    for i in 0..u.len() {
        u[i] = ((i * 7) & 255) as u8;
        v[i] = ((i * 13) & 255) as u8;
    }
    let frame = VideoFrameData {
        width: w as u32,
        height: h as u32,
        format: 0,
        planes: vec![y, u, v],
        linesize: [w as i32, cw as i32, cw as i32, 0, 0, 0, 0, 0],
        plane_w: [w as u32, cw as u32, cw as u32, 0, 0, 0, 0, 0],
        plane_h: [h as u32, ch as u32, ch as u32, 0, 0, 0, 0, 0],
        pts_us: 0,
        color_space: 0,
        rotation: 0,
        sar_num: 1,
        sar_den: 1,
    };
    let view = View {
        src_x: 0.0,
        src_y: 0.0,
        src_w: 1280.0,
        src_h: 720.0,
        rotation: 0,
        full_range: false,
        bt709: false,
    };
    let mut out = Vec::new();
    convert(&frame, &view, 1080, 608, &mut out);
    let mut sum: u64 = 0;
    for &b in &out {
        sum += b as u64;
    }
    let n: usize = std::env::args()
        .nth(1)
        .and_then(|s| s.parse().ok())
        .unwrap_or(30);
    let t0 = Instant::now();
    for _ in 0..n {
        convert(&frame, &view, 1080, 608, &mut out);
    }
    let ms = t0.elapsed().as_secs_f64() * 1000.0 / n as f64;
    println!("avg {:.2} ms sum={} len={}", ms, sum, out.len());
}
