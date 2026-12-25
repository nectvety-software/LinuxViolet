//! Stitch / Collage (port của `view-stitch` trong Photon_Gallery/app.js).

use crate::ffi::DecodedImage;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum StitchDir { Horizontal, Vertical }

pub const BACKGROUNDS: [u32; 8] = [
    0x171b_10, 0x0000_00, 0xf5f2_ec, 0x7f2f_2f,
    0x2c4a_5a, 0x6b5a_3a, 0x4038_4f, 0xd8b6_a0,
];

fn rgb(v: u32) -> (u8, u8, u8) {
    (((v >> 16) & 0xff) as u8, ((v >> 8) & 0xff) as u8, (v & 0xff) as u8)
}

/// Ghép các ảnh theo hàng ngang hoặc cột dọc, lêtre gap (px) và nền `bg`.
/// Ảnh được co đều về chiều cao (Horizontal) / chiều rộng (Vertical) chung.
pub fn compose(imgs: &[&DecodedImage], dir: StitchDir, gap: i32, bg: u32, cell: i32)
    -> Option<(Vec<u8>, i32, i32)>
{
    if imgs.is_empty() || cell <= 0 { return None; }
    let gap = gap.max(0);
    let (mut out_w, mut out_h, n) = match dir {
        StitchDir::Horizontal => {
            let h = cell;
            let ws: Vec<i32> = imgs.iter().map(|im| (im.w as i64 * h as i64 / im.h.max(1) as i64).max(1) as i32).collect();
            (ws.iter().sum::<i32>() + gap * (imgs.len() as i32 - 1), h, ws)
        }
        StitchDir::Vertical => {
            let w = cell;
            let hs: Vec<i32> = imgs.iter().map(|im| (im.h as i64 * w as i64 / im.w.max(1) as i64).max(1) as i32).collect();
            (w, hs.iter().sum::<i32>() + gap * (imgs.len() as i32 - 1), hs)
        }
    };
    // Giới hạn kích thước ảnh ghép để không tốn RAM trên máy.
    let cap = 4096;
    if out_w > cap || out_h > cap {
        let s = (cap as f32 / out_w.max(out_h) as f32).min(1.0);
        out_w = (out_w as f32 * s) as i32;
        out_h = (out_h as f32 * s) as i32;
    }
    let (br, bgc, bb) = rgb(bg);
    let mut out = vec![0u8; (out_w as usize) * (out_h as usize) * 4];
    for p in out.chunks_exact_mut(4) {
        p[0] = br; p[1] = bgc; p[2] = bb; p[3] = 255;
    }
    let mut off = 0i32;
    for (i, im) in imgs.iter().enumerate() {
        let (dx, dy, dw, dh) = match dir {
            StitchDir::Horizontal => (off, 0, n[i], out_h),
            StitchDir::Vertical => (0, off, out_w, n[i]),
        };
        let src = unsafe { std::slice::from_raw_parts(im.px, (im.w as usize) * (im.h as usize) * 4) };
        for y in 0..dh.min(out_h - dy) {
            let sy = (y as i64 * im.h as i64 / dh.max(1) as i64).clamp(0, im.h as i64 - 1) as usize;
            for x in 0..dw.min(out_w - dx) {
                let sx = (x as i64 * im.w as i64 / dw.max(1) as i64).clamp(0, im.w as i64 - 1) as usize;
                let si = (sy * im.w as usize + sx) * 4;
                let di = ((dy + y) as usize * out_w as usize + (dx + x) as usize) * 4;
                out[di..di + 4].copy_from_slice(&src[si..si + 4]);
            }
        }
        off += match dir {
            StitchDir::Horizontal => dw,
            StitchDir::Vertical => dh,
        } + gap;
    }
    Some((out, out_w, out_h))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn compose_horizontal_and_vertical() {
        let dir = std::env::temp_dir().join(format!("nova_stitch_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let pa = dir.join("a.png");
        let pb = dir.join("b.png");
        let a = vec![255u8; 4 * 4 * 4];
        let b = vec![0u8; 4 * 4 * 4];
        assert!(crate::ffi::save_png(&pa, &a, 4, 4));
        assert!(crate::ffi::save_png(&pb, &b, 4, 4));
        let ia = DecodedImage::load(&pa).unwrap();
        let ib = DecodedImage::load(&pb).unwrap();
        let (rgb, w, h) = compose(&[&ia, &ib], StitchDir::Horizontal, 2, 0x112233, 4).unwrap();
        assert_eq!((w, h), (10, 4));
        let gap_px = 4 * 4; // hàng 0, cột 4 (ngay sau ảnh đầu)
        assert_eq!(&rgb[gap_px..gap_px + 4], &[0x11, 0x22, 0x33, 255]);
        let (_, w2, h2) = compose(&[&ia, &ib], StitchDir::Vertical, 0, 0, 4).unwrap();
        assert_eq!((w2, h2), (4, 8));
        let _ = std::fs::remove_dir_all(&dir);
    }
}
