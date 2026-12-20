//! Minimal framebuffer indicator for the native initramfs.
//!
//! Fills the screen with a background colour and a top status band so a boot
//! test is visible even before the shell exists: green = init running,
//! amber = degraded, red = recovery. Geometry comes from sysfs
//! (`/sys/class/graphics/fb0`), so no ioctl structs are needed; 16- and
//! 32-bit pixels are both handled, and a missing framebuffer is skipped.

use std::fs::OpenOptions;
use std::os::fd::AsRawFd;
use std::ptr;

use nova_logging::Logger;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Status {
    Running,
    Degraded,
}

impl Status {
    pub fn band(self) -> u32 {
        match self {
            Status::Running => 0x2E9B4B,
            Status::Degraded => 0xE3A008,
        }
    }
}

const BG: u32 = 0x101418;

fn attr(name: &str) -> Option<String> {
    std::fs::read_to_string(format!("/sys/class/graphics/fb0/{name}"))
        .ok()
        .map(|s| s.trim().to_string())
}

pub fn splash(status: Status, logger: &Logger) {
    let file = match OpenOptions::new().read(true).write(true).open("/dev/fb0") {
        Ok(f) => f,
        Err(e) => {
            logger.warn(&format!("splash: no /dev/fb0 ({e})"));
            return;
        }
    };
    let Some(size_text) = attr("virtual_size") else {
        logger.warn("splash: no virtual_size");
        return;
    };
    let Some((w, h)) = size_text.split_once(',') else {
        logger.warn("splash: bad virtual_size");
        return;
    };
    let (w, h): (usize, usize) = match (w.trim().parse(), h.trim().parse()) {
        (Ok(w), Ok(h)) => (w, h),
        _ => {
            logger.warn("splash: bad virtual_size numbers");
            return;
        }
    };
    let stride: usize = attr("stride").and_then(|s| s.parse().ok()).unwrap_or(w * 4);
    let bpp: usize = attr("bits_per_pixel")
        .and_then(|s| s.parse().ok())
        .unwrap_or(32)
        / 8;
    if w == 0 || h == 0 || bpp < 2 {
        return;
    }
    let len = stride.saturating_mul(h);
    // SAFETY: shared read/write mapping of the framebuffer for its full size.
    let map = unsafe {
        libc::mmap(
            ptr::null_mut(),
            len,
            libc::PROT_READ | libc::PROT_WRITE,
            libc::MAP_SHARED,
            file.as_raw_fd(),
            0,
        )
    };
    if map == libc::MAP_FAILED {
        logger.warn("splash: mmap failed");
        return;
    }
    let band_h = (h / 12).max(8);
    let put = |x: usize, y: usize, rgb: u32| {
        if x >= w || y >= h {
            return;
        }
        let off = y * stride + x * bpp;
        let r = (rgb >> 16) & 0xFF;
        let g = (rgb >> 8) & 0xFF;
        let b = rgb & 0xFF;
        // SAFETY: offset < stride*h == mapped length.
        unsafe {
            let p = (map as *mut u8).add(off);
            if bpp >= 4 {
                *p = b as u8;
                *p.add(1) = g as u8;
                *p.add(2) = r as u8;
                *p.add(3) = 0xFF;
            } else {
                let v = (((r >> 3) as u16) << 11)
                    | (((g >> 2) as u16) << 5)
                    | ((b >> 3) as u16);
                *(p as *mut u16) = v;
            }
        }
    };
    for y in 0..h {
        let rgb = if y < band_h { status.band() } else { BG };
        for x in 0..w {
            put(x, y, rgb);
        }
    }
    // SAFETY: unmapping exactly the region we mapped.
    unsafe {
        libc::munmap(map, len);
    }
    let depth = bpp * 8;
    logger.info(&format!("splash drawn ({w}x{h} {depth}bpp)"));
}
