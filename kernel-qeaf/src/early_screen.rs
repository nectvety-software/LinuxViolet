//! Direct splash-framebuffer diagnostics that work before MMU/cache setup,
//! from exception handlers, and without touching UART clocks.
//! Writes to the physical `cont_splash_region` at 0x9c00_0000 (1080x2340x32bpp)
//! and cleans data cache lines so ABL/DSI continuous scanout sees pixels.

#![cfg(target_os = "none")]

use crate::arch::{clean_dcache_range, dsb_sy};

const FB: usize = 0x9c00_0000;
const WIDTH: usize = 1080;

pub fn fill(x0: usize, y0: usize, w: usize, h: usize, rgb: u32) {
    unsafe {
        for y in y0..y0 + h {
            if y >= 2340 { break; }
            let row = (FB as *mut u32).add(y * WIDTH);
            for x in x0..x0 + w {
                if x < WIDTH {
                    core::ptr::write_volatile(row.add(x), rgb);
                }
            }
        }
        clean_dcache_range(FB + y0 * WIDTH * 4, FB + (y0 + h) * WIDTH * 4);
        dsb_sy();
    }
}

pub fn text(s: &[u8], mut x: usize, y: usize, scale: usize, rgb: u32) {
    for &ch in s {
        if let Some(rows) = crate::font::glyph(ch) {
            for (r, bits) in rows.iter().enumerate() {
                for c in 0..5usize {
                    if bits & (0b10000 >> c) != 0 {
                        fill(x + c * scale, y + r * scale, scale, scale, rgb);
                    }
                }
            }
        }
        x += 6 * scale;
    }
}

pub fn hex64(v: u64, x: usize, y: usize, scale: usize, rgb: u32) {
    const H: &[u8; 16] = b"0123456789abcdef";
    let mut b = [0u8; 16];
    for i in 0..16 {
        b[i] = H[((v >> (60 - i * 4)) & 0xf) as usize];
    }
    text(&b, x, y, scale, rgb);
}

/// Persistent stage counter in the top-left corner: updates stage number
/// and a green band width proportional to progress.
pub fn stage(step: u32, label: &[u8]) {
    fill(0, 0, WIDTH, 180, 0x0010_1418);
    text(b"QEAF EARLY", 20, 16, 4, 0x0000_f0a0);
    let mut digits = [0u8; 4];
    digits[0] = b'0' + ((step / 100) % 10) as u8;
    digits[1] = b'0' + ((step / 10) % 10) as u8;
    digits[2] = b'0' + (step % 10) as u8;
    digits[3] = 0;
    text(&digits[..3], 380, 16, 4, 0x00ff_d028);
    text(label, 20, 80, 2, 0x00ff_ffff);
}

pub fn paint_exception(esr: u64, far: u64, elr: u64, spsel: u64) {
    fill(0, 0, WIDTH, 900, 0x0050_0000);
    text(b"QEAF EXCEPTION", 20, 20, 5, 0x00ff_ffff);
    text(b"ESR", 20, 140, 3, 0x00ff_d028); hex64(esr, 220, 140, 3, 0x00ff_ffff);
    text(b"FAR", 20, 240, 3, 0x00ff_d028); hex64(far, 220, 240, 3, 0x00ff_ffff);
    text(b"ELR", 20, 340, 3, 0x00ff_d028); hex64(elr, 220, 340, 3, 0x00ff_ffff);
    hex64(spsel, 20, 440, 3, 0x00ff_ffff);
}
