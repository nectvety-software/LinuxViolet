//! MIPI RAW10 unpacking and Bayer demosaic for camera frames.
//!
//! The Spectra ISP writes RAW10 (RDI0) into a camera buffer; this module
//! turns it into displayable RGB. Pure integer code with unit tests - no
//! hardware needed.

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Bayer {
    Rggb,
    Bggr,
    Grbg,
    Gbrg,
}

impl Bayer {
    pub fn parse(s: &str) -> Option<Self> {
        match s.to_ascii_lowercase().as_str() {
            "rggb" => Some(Bayer::Rggb),
            "bggr" => Some(Bayer::Bggr),
            "grbg" => Some(Bayer::Grbg),
            "gbrg" => Some(Bayer::Gbrg),
            _ => None,
        }
    }

    /// Colour of the sample at (x, y): 0 = R, 1 = G, 2 = B.
    pub fn color_at(self, x: usize, y: usize) -> u8 {
        let (even_x, even_y) = (x % 2 == 0, y % 2 == 0);
        match self {
            // Top-left 2x2:
            // RG   BG   GR   GB
            // GB   GR   BG   RG
            Bayer::Rggb => match (even_x, even_y) {
                (true, true) => 0,
                (false, false) => 2,
                _ => 1,
            },
            Bayer::Bggr => match (even_x, even_y) {
                (true, true) => 2,
                (false, false) => 0,
                _ => 1,
            },
            Bayer::Grbg => match (even_x, even_y) {
                (true, false) => 2,
                (false, true) => 0,
                _ => 1,
            },
            Bayer::Gbrg => match (even_x, even_y) {
                (true, false) => 0,
                (false, true) => 2,
                _ => 1,
            },
        }
    }
}

/// Unpacks MIPI RAW10: every 5 bytes carry 4 pixels (8 MSB + 2 LSB shared).
pub fn unpack_raw10(data: &[u8]) -> Vec<u16> {
    let mut out = Vec::with_capacity(data.len() / 5 * 4);
    for chunk in data.chunks_exact(5) {
        let lsb = chunk[4] as u16;
        out.push(((chunk[0] as u16) << 2) | (lsb & 0x3));
        out.push(((chunk[1] as u16) << 2) | ((lsb >> 2) & 0x3));
        out.push(((chunk[2] as u16) << 2) | ((lsb >> 4) & 0x3));
        out.push(((chunk[3] as u16) << 2) | ((lsb >> 6) & 0x3));
    }
    out
}

/// Packs RAW10 back (used by tests and by synthetic frame generation).
pub fn pack_raw10(pixels: &[u16]) -> Vec<u8> {
    let mut out = Vec::with_capacity(pixels.len() / 4 * 5);
    for p in pixels.chunks_exact(4) {
        out.push((p[0] >> 2) as u8);
        out.push((p[1] >> 2) as u8);
        out.push((p[2] >> 2) as u8);
        out.push((p[3] >> 2) as u8);
        out.push(
            ((p[0] & 0x3) as u8)
                | (((p[1] & 0x3) as u8) << 2)
                | (((p[2] & 0x3) as u8) << 4)
                | (((p[3] & 0x3) as u8) << 6),
        );
    }
    out
}

fn sample(px: &[u16], w: usize, h: usize, x: isize, y: isize, want: u8, bayer: Bayer) -> u32 {
    let cx = x.clamp(0, w as isize - 1) as usize;
    let cy = y.clamp(0, h as isize - 1) as usize;
    if bayer.color_at(cx, cy) == want {
        px[cy * w + cx] as u32
    } else {
        0
    }
}

/// Bilinear demosaic to RGB24. Values are 10-bit scaled to 8-bit.
pub fn demosaic(px: &[u16], w: usize, h: usize, bayer: Bayer) -> Vec<u8> {
    let mut out = vec![0u8; w * h * 3];
    for y in 0..h {
        for x in 0..w {
            let c = bayer.color_at(x, y);
            let (xi, yi) = (x as isize, y as isize);
            let mut rgb = [0u32; 3];
            rgb[c as usize] = px[y * w + x] as u32;
            for want in 0..3u8 {
                if want == c {
                    continue;
                }
                // Average the nearest same-colour sites in a 3x3 window.
                let mut sum = 0u32;
                let mut n = 0u32;
                for dy in -1isize..=1 {
                    for dx in -1isize..=1 {
                        if (dx == 0 && dy == 0) || (dx.abs() + dy.abs()) > 2 {
                            continue;
                        }
                        if bayer.color_at(
                            (xi + dx).clamp(0, w as isize - 1) as usize,
                            (yi + dy).clamp(0, h as isize - 1) as usize,
                        ) == want
                        {
                            sum += sample(px, w, h, xi + dx, yi + dy, want, bayer);
                            n += 1;
                        }
                    }
                }
                rgb[want as usize] = if n > 0 { sum / n } else { sum };
            }
            let o = (y * w + x) * 3;
            for k in 0..3 {
                // 10-bit -> 8-bit
                out[o + k] = (rgb[k].min(1023) >> 2) as u8;
            }
        }
    }
    out
}

/// RGB24 to RGB565 (the display's native format).
pub fn rgb24_to_rgb565(rgb: &[u8]) -> Vec<u16> {
    rgb.chunks_exact(3)
        .map(|c| {
            (((c[0] as u16) >> 3) << 11) | (((c[1] as u16) >> 2) << 5) | ((c[2] as u16) >> 3)
        })
        .collect()
}

/// Scales an RGB24 image to fit `dst_w` x `dst_h` (nearest neighbour).
pub fn scale_rgb24(src: &[u8], w: usize, h: usize, dst_w: usize, dst_h: usize) -> Vec<u8> {
    let mut out = vec![0u8; dst_w * dst_h * 3];
    if w == 0 || h == 0 {
        return out;
    }
    for y in 0..dst_h {
        let sy = y * h / dst_h;
        for x in 0..dst_w {
            let sx = x * w / dst_w;
            let s = (sy * w + sx) * 3;
            let d = (y * dst_w + x) * 3;
            out[d..d + 3].copy_from_slice(&src[s..s + 3]);
        }
    }
    out
}

/// Writes a binary PPM (P6).
pub fn write_ppm(path: &str, rgb: &[u8], w: usize, h: usize) -> std::io::Result<()> {
    let mut data = format!("P6\n{w} {h}\n255\n").into_bytes();
    data.extend_from_slice(rgb);
    std::fs::write(path, data)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn raw10_roundtrip() {
        let px: Vec<u16> = vec![0, 1, 2, 1023, 512, 300, 4, 1000];
        let packed = pack_raw10(&px);
        assert_eq!(packed.len(), 10);
        assert_eq!(unpack_raw10(&packed), px);
        // Known layout: 0xAA,0xBB,0xCC,0xDD + 0b11100100 -> 10-bit values.
        assert_eq!(
            unpack_raw10(&[0xAA, 0xBB, 0xCC, 0xDD, 0b1110_0100]),
            vec![0x2A8, 0x2ED, 0x332, 0x377]
        );
        assert!(unpack_raw10(&[1, 2, 3]).is_empty());
    }

    #[test]
    fn bayer_layouts() {
        assert_eq!(Bayer::parse("RGGB"), Some(Bayer::Rggb));
        assert_eq!(Bayer::parse("nope"), None);
        let b = Bayer::Rggb;
        assert_eq!(b.color_at(0, 0), 0); // R
        assert_eq!(b.color_at(1, 0), 1); // G
        assert_eq!(b.color_at(0, 1), 1); // G
        assert_eq!(b.color_at(1, 1), 2); // B
        let b = Bayer::Bggr;
        assert_eq!(b.color_at(0, 0), 2);
        assert_eq!(b.color_at(1, 1), 0);
        let b = Bayer::Grbg;
        assert_eq!(b.color_at(0, 0), 1);
        assert_eq!(b.color_at(0, 1), 2);
        let b = Bayer::Gbrg;
        assert_eq!(b.color_at(0, 0), 1);
        assert_eq!(b.color_at(1, 0), 2);
    }

    /// Builds a Bayer mosaic from an RGB image, demosaics and checks that the
    /// interior colours come back close to the original.
    #[test]
    fn demosaic_recovers_colours() {
        let w = 8;
        let h = 8;
        let mut rgb = vec![0u8; w * h * 3];
        for y in 0..h {
            for x in 0..w {
                let o = (y * w + x) * 3;
                rgb[o] = (x * 32) as u8;
                rgb[o + 1] = (y * 32) as u8;
                rgb[o + 2] = 128;
            }
        }
        let bayer = Bayer::Rggb;
        let mut mosaic = vec![0u16; w * h];
        for y in 0..h {
            for x in 0..w {
                let o = (y * w + x) * 3;
                let v = match bayer.color_at(x, y) {
                    0 => rgb[o] as u16,
                    1 => rgb[o + 1] as u16,
                    _ => rgb[o + 2] as u16,
                };
                mosaic[y * w + x] = v << 2; // to 10-bit
            }
        }
        let out = demosaic(&mosaic, w, h, bayer);
        // Centre pixel: compare each channel within tolerance.
        let o = ((h / 2) * w + w / 2) * 3;
        let want = ((h / 2) * w + w / 2) * 3;
        for k in 0..3 {
            let got = out[o + k] as i32;
            let exp = rgb[want + k] as i32;
            assert!((got - exp).abs() <= 24, "channel {k}: {got} vs {exp}");
        }
    }

    #[test]
    fn rgb_and_scaling() {
        let px = rgb24_to_rgb565(&[255, 0, 0, 0, 255, 0, 0, 0, 255]);
        assert_eq!(px, vec![0xF800, 0x07E0, 0x001F]);
        let src = vec![1u8, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12];
        let out = scale_rgb24(&src, 2, 2, 4, 4);
        assert_eq!(out.len(), 4 * 4 * 3);
        assert_eq!(&out[0..3], &[1, 2, 3]);
        assert_eq!(&out[(3 * 4 + 3) * 3..(3 * 4 + 3) * 3 + 3], &[10, 11, 12]);
    }
}
