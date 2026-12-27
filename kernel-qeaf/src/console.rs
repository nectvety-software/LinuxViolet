//! Framebuffer console + QEAF Os status dashboard on the ABL continuous splash
//! or UEFI GOP framebuffer.

#![cfg(target_os = "none")]

use crate::arch::{clean_dcache_range, hex_byte, uart_puts};
use qeaf_boot_protocol::{
    FramebufferInfo, FB_FORMAT_UEFI_RGBX8888, FB_FORMAT_XRGB8888,
};
use qeaf_kernel::font;

const FALLBACK_FB: FramebufferInfo = FramebufferInfo {
    addr: 0x9c00_0000,
    width: 1080,
    height: 2340,
    stride: 1080,
    bpp: 32,
    format: FB_FORMAT_XRGB8888,
    flags: 0,
    reserved: 0,
};

static mut FB: FramebufferInfo = FALLBACK_FB;

pub fn init(info: FramebufferInfo) {
    unsafe {
        FB = if info.is_valid() { info } else { FALLBACK_FB };
        if FB.bpp != 32 {
            // Only 32bpp is supported for the text dashboard.
            uart_puts(b"FB: unsupported bpp, using 32bpp splash fallback\r\n");
            FB = FALLBACK_FB;
        }
    }
}

#[inline]
fn pixel_word(r: u8, g: u8, b: u8, format: u32) -> u32 {
    if format == FB_FORMAT_UEFI_RGBX8888 {
        (r as u32) | ((g as u32) << 8) | ((b as u32) << 16) | 0xff00_0000
    } else {
        // XRGB8888 / UEFI_BGRX8888: memory bytes B,G,R,X -> u32 0x00RRGGBB
        ((r as u32) << 16) | ((g as u32) << 8) | (b as u32)
    }
}

pub fn fill(x: usize, y: usize, w: usize, h: usize, rgb: (u8, u8, u8)) {
    unsafe {
        let fb = FB;
        if fb.addr == 0 {
            return;
        }
        let word = pixel_word(rgb.0, rgb.1, rgb.2, fb.format);
        let sw = fb.stride as usize;
        let sh = fb.height as usize;
        for py in y..(y + h).min(sh) {
            for px in x..(x + w).min(sw) {
                let off = (py * sw + px) * 4;
                core::ptr::write_volatile((fb.addr as usize + off) as *mut u32, word);
            }
        }
        let start = fb.addr as usize + (y.min(sh) * sw + x.min(sw)) * 4;
        let end = fb.addr as usize + ((y + h).min(sh) * sw + (x + w).min(sw)) * 4;
        clean_dcache_range(start, end);
    }
}

pub fn text(s: &[u8], x0: usize, y0: usize, scale: usize, rgb: (u8, u8, u8)) {
    unsafe {
        let fb = FB;
        let word = pixel_word(rgb.0, rgb.1, rgb.2, fb.format);
        let sw = fb.stride as usize;
        let sh = fb.height as usize;
        let mut cx = x0;
        for &ch in s {
            let Some(rows) = font::glyph(ch) else {
                cx += 6 * scale;
                continue;
            };
            for (row, bits) in rows.iter().enumerate() {
                for col in 0..font::GLYPH_W {
                    if bits & (0b10000 >> col) != 0 {
                        for dy in 0..scale {
                            let py = y0 + row * scale + dy;
                            if py >= sh {
                                continue;
                            }
                            for dx in 0..scale {
                                let px = cx + col * scale + dx;
                                if px < sw {
                                    core::ptr::write_volatile(
                                        (fb.addr as usize + (py * sw + px) * 4) as *mut u32,
                                        word,
                                    );
                                }
                            }
                        }
                    }
                }
            }
            cx += 6 * scale;
        }
        let start = fb.addr as usize + (y0.min(sh) * sw + x0.min(sw)) * 4;
        let end = fb.addr as usize + ((y0 + font::GLYPH_H * scale + scale).min(sh) * sw) * 4;
        clean_dcache_range(start, end);
    }
}

pub fn hex32(v: u32, x: usize, y: usize, scale: usize, rgb: (u8, u8, u8)) {
    let mut buf = [0u8; 8];
    for i in 0..8 {
        buf[i] = hex_byte((v >> (28 - i * 4)) as u8);
    }
    text(&buf, x, y, scale, rgb);
}

/// Paint the QEAF Os boot dashboard. Keeps the existing dark/cyan visual
/// language of the UI without touching any UI source files.
pub fn dashboard(title: &[u8], lines: &[&[u8]]) {
    unsafe {
        let fb = FB;
        let w = fb.width as usize;
        let h = fb.height as usize;
        fill(0, 0, w, h, (16, 20, 24));
        fill(0, 0, w, 18, (15, 63, 111));
        fill(0, h * 3 / 4, w, h / 4, (10, 44, 78));
        text(title, 64, 120, 10, (0, 240, 160));
        let mut y = 260;
        for line in lines {
            text(line, 64, y, 5, (235, 240, 245));
            y += 70;
        }
        clean_dcache_range(fb.addr as usize, fb.addr as usize + w * h * 4);
    }
}
