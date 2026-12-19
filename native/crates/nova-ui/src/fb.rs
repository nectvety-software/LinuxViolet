//! Framebuffer output for the native UI (DRM fbdev emulation, /dev/fb0).

use std::fs::{File, OpenOptions};
use std::io;
use std::os::fd::AsRawFd;
use std::ptr;

use crate::canvas::Canvas;

pub struct Fb {
    _file: File,
    w: usize,
    h: usize,
    stride: usize,
    bpp: usize,
    len: usize,
    map: *mut u8,
}

fn attr(name: &str) -> Option<String> {
    std::fs::read_to_string(format!("/sys/class/graphics/fb0/{name}"))
        .ok()
        .map(|s| s.trim().to_string())
}

impl Fb {
    pub fn open() -> io::Result<Self> {
        let file = OpenOptions::new().read(true).write(true).open("/dev/fb0")?;
        let size = attr("virtual_size")
            .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, "virtual_size"))?;
        let (w, h) = size.split_once(',').ok_or_else(|| {
            io::Error::new(io::ErrorKind::InvalidData, "bad virtual_size")
        })?;
        let w: usize = w.trim().parse().unwrap_or(0);
        let h: usize = h.trim().parse().unwrap_or(0);
        let stride: usize = attr("stride").and_then(|s| s.parse().ok()).unwrap_or(w * 4);
        let bpp = attr("bits_per_pixel")
            .and_then(|s| s.parse::<usize>().ok())
            .unwrap_or(32)
            / 8;
        if w == 0 || h == 0 || bpp < 2 {
            return Err(io::Error::new(io::ErrorKind::InvalidData, "empty fb"));
        }
        let len = stride * h;
        // SAFETY: shared mapping of the framebuffer for its full length.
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
            return Err(io::Error::last_os_error());
        }
        Ok(Fb { _file: file, w, h, stride, bpp, len, map: map as *mut u8 })
    }

    pub fn size(&self) -> (usize, usize) {
        (self.w, self.h)
    }

    /// Letterbox view of a canvas inside the framebuffer.
    pub fn view(&self, cw: usize, ch: usize) -> (i32, i32, usize, usize) {
        let mut vw = self.w;
        let mut vh = (ch * self.w / cw.max(1)).max(1);
        if vh > self.h {
            vh = self.h;
            vw = (cw * self.h / ch.max(1)).max(1);
        }
        (((self.w - vw) / 2) as i32, ((self.h - vh) / 2) as i32, vw, vh)
    }

    pub fn present(&mut self, canvas: &Canvas) {
        let (ox, oy, vw, vh) = self.view(canvas.w, canvas.h);
        let backdrop = crate::canvas::rgb(16, 20, 24);
        for y in 0..self.h {
            for x in 0..self.w {
                self.put(x as i32, y as i32, backdrop);
            }
        }
        for dy in 0..vh {
            let sy = dy * canvas.h / vh;
            for dx in 0..vw {
                let sx = dx * canvas.w / vw;
                self.put(ox + dx as i32, oy + dy as i32, canvas.px[sy * canvas.w + sx]);
            }
        }
    }

    fn put(&mut self, x: i32, y: i32, color: u16) {
        if x < 0 || y < 0 || x as usize >= self.w || y as usize >= self.h {
            return;
        }
        let off = y as usize * self.stride + x as usize * self.bpp;
        let r = ((color >> 11) & 0x1F) as u8;
        let g = ((color >> 5) & 0x3F) as u8;
        let b = (color & 0x1F) as u8;
        let r = (r << 3) | (r >> 2);
        let g = (g << 2) | (g >> 4);
        let b = (b << 3) | (b >> 2);
        // SAFETY: off < stride*h == mapped length.
        unsafe {
            let p = self.map.add(off);
            if self.bpp >= 4 {
                *p = b;
                *p.add(1) = g;
                *p.add(2) = r;
                *p.add(3) = 0xFF;
            } else {
                *(p as *mut u16) = ((r as u16 >> 3) << 11)
                    | ((g as u16 >> 2) << 5)
                    | (b as u16 >> 3);
            }
        }
    }
}

impl Drop for Fb {
    fn drop(&mut self) {
        // SAFETY: unmapping exactly the region mapped in open().
        unsafe {
            libc::munmap(self.map as *mut libc::c_void, self.len);
        }
    }
}
