//! Display output for the native UI.
//!
//! The kernel on violet does not expose `/dev/fb0` even with fbdev
//! emulation, so the primary backend is DRM/KMS (`/dev/dri/card0`): pick the
//! connected connector + preferred mode, create one dumb buffer, add an FB,
//! set the CRTC and draw straight into the mapped buffer. A fbdev fallback is
//! kept for environments that do provide `/dev/fb0`.
//!
//! Only the kernel DRM uAPI is used; the structs below mirror `drm_mode.h`.

use std::fs::{File, OpenOptions};
use std::io;
use std::os::fd::{AsRawFd, RawFd};
use std::ptr;

use crate::canvas::Canvas;

/* ---------- DRM uAPI structs (mirror of drm_mode.h) ---------- */

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct CardRes {
    fb_id_ptr: u64,
    crtc_id_ptr: u64,
    connector_id_ptr: u64,
    encoder_id_ptr: u64,
    count_fbs: u32,
    count_crtcs: u32,
    count_connectors: u32,
    count_encoders: u32,
    min_width: u32,
    max_width: u32,
    min_height: u32,
    max_height: u32,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct ModeInfo {
    clock: u32,
    hdisplay: u16,
    hsync_start: u16,
    hsync_end: u16,
    htotal: u16,
    hskew: u16,
    vdisplay: u16,
    vsync_start: u16,
    vsync_end: u16,
    vtotal: u16,
    vscan: u16,
    vrefresh: u32,
    flags: u32,
    mode_type: u32,
    name: [u8; 32],
}

impl Default for ModeInfo {
    fn default() -> Self {
        // SAFETY: all-zero is a valid ModeInfo.
        unsafe { std::mem::zeroed() }
    }
}

impl ModeInfo {
    fn _name_len(&self) -> usize {
        self.name.iter().position(|b| *b == 0).unwrap_or(32)
    }
}

const MODE_TYPE_PREFERRED: u32 = 1 << 3;

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct GetConnector {
    encoders_ptr: u64,
    modes_ptr: u64,
    props_ptr: u64,
    prop_values_ptr: u64,
    count_modes: u32,
    count_props: u32,
    count_encoders: u32,
    encoder_id: u32,
    connector_id: u32,
    connector_type: u32,
    connector_type_id: u32,
    connection: u32,
    mm_width: u32,
    mm_height: u32,
    subpixel: u32,
    pad: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct GetEncoder {
    encoder_id: u32,
    encoder_type: u32,
    crtc_id: u32,
    possible_crtcs: u32,
    possible_clones: u32,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct Crtc {
    set_connectors_ptr: u64,
    count_connectors: u32,
    crtc_id: u32,
    fb_id: u32,
    x: u32,
    y: u32,
    gamma_size: u32,
    mode_valid: u32,
    mode: ModeInfo,
}

impl Default for Crtc {
    fn default() -> Self {
        // SAFETY: all-zero is a valid Crtc.
        unsafe { std::mem::zeroed() }
    }
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct CreateDumb {
    height: u32,
    width: u32,
    bpp: u32,
    flags: u32,
    handle: u32,
    pitch: u32,
    size: u64,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct MapDumb {
    handle: u32,
    pad: u32,
    offset: u64,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct FbCmd2 {
    fb_id: u32,
    width: u32,
    height: u32,
    pixel_format: u32,
    flags: u32,
    handles: [u32; 4],
    pitches: [u32; 4],
    offsets: [u32; 4],
    modifier: [u64; 4],
}

/// DRM_FORMAT_XRGB8888 (fourcc 'X','R','2','4').
const XRGB8888: u32 = 0x3432_5258;
/// DRM_IOCTL_SET_MASTER = DRM_IO(0x1e): modeset ioctls need DRM master.
const SET_MASTER: libc::Ioctl = 0x641e;

/* ---------- ioctl encoding ---------- */

fn iowr<T>(nr: u32) -> libc::Ioctl {
    let size = std::mem::size_of::<T>() as u32;
    ((3u32 << 30) | (size << 16) | ((b'd' as u32) << 8) | nr) as libc::Ioctl
}

fn ioctl<T>(fd: RawFd, req: libc::Ioctl, arg: &mut T) -> io::Result<()> {
    // SAFETY: arg points to a valid T for the duration of the call and the
    // request was built from the same T.
    let rc = unsafe { libc::ioctl(fd, req, arg as *mut T) };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

/* ---------- display ---------- */

enum Backend {
    Drm { file: File, dumb: u32, fb: u32 },
    Fbdev { _file: File },
}

pub struct Fb {
    backend: Backend,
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
        match Self::open_drm() {
            Ok(fb) => Ok(fb),
            Err(drm_err) => Self::open_fbdev().map_err(|fb_err| {
                io::Error::new(
                    io::ErrorKind::NotFound,
                    format!("no /dev/dri/card0 ({drm_err}) and no /dev/fb0 ({fb_err})"),
                )
            }),
        }
    }

    fn open_drm() -> io::Result<Self> {
        let file = OpenOptions::new()
            .read(true)
            .write(true)
            .open("/dev/dri/card0")?;
        let fd = file.as_raw_fd();
        // Become DRM master so SETCRTC/ADDFB are allowed (the legacy C UI does
        // the same; failure is not fatal).
        // SAFETY: SET_MASTER takes no argument.
        unsafe {
            libc::ioctl(fd, SET_MASTER);
        }

        let mut res = CardRes::default();
        ioctl(fd, iowr::<CardRes>(0xA0), &mut res)?;
        let mut conns = vec![0u32; res.count_connectors as usize];
        let mut crtcs = vec![0u32; res.count_crtcs as usize];
        let mut encs = vec![0u32; res.count_encoders as usize];
        let mut fbs = vec![0u32; res.count_fbs as usize];
        res.connector_id_ptr = conns.as_mut_ptr() as u64;
        res.crtc_id_ptr = crtcs.as_mut_ptr() as u64;
        res.encoder_id_ptr = encs.as_mut_ptr() as u64;
        res.fb_id_ptr = fbs.as_mut_ptr() as u64;
        ioctl(fd, iowr::<CardRes>(0xA0), &mut res)?;
        if crtcs.is_empty() {
            return Err(io::Error::new(io::ErrorKind::NotFound, "no CRTC"));
        }

        for cid in conns {
            let mut conn = GetConnector {
                connector_id: cid,
                ..Default::default()
            };
            ioctl(fd, iowr::<GetConnector>(0xA7), &mut conn)?;
            let mut modes = vec![ModeInfo::default(); conn.count_modes as usize];
            let mut enc_list = vec![0u32; conn.count_encoders as usize];
            conn.modes_ptr = modes.as_mut_ptr() as u64;
            conn.encoders_ptr = enc_list.as_mut_ptr() as u64;
            // The kernel copies count_props entries to props_ptr: no props
            // buffer is requested here, so both must be zero (EFAULT otherwise).
            conn.props_ptr = 0;
            conn.prop_values_ptr = 0;
            conn.count_props = 0;
            if ioctl(fd, iowr::<GetConnector>(0xA7), &mut conn).is_err() {
                continue;
            }
            if conn.connection != 1 || modes.is_empty() {
                continue;
            }
            // DRM_MODE_CONNECTOR_Virtual is always "connected" and would
            // steal the modeset from the real panel.
            if conn.connector_type == 17 {
                continue;
            }
            let mode = modes
                .iter()
                .find(|m| m.mode_type & MODE_TYPE_PREFERRED != 0)
                .copied()
                .unwrap_or(modes[0]);

            let mut enc = GetEncoder {
                encoder_id: conn.encoder_id,
                ..Default::default()
            };
            ioctl(fd, iowr::<GetEncoder>(0xA6), &mut enc)?;
            let crtc_id = if enc.crtc_id != 0 {
                enc.crtc_id
            } else {
                crtcs
                    .iter()
                    .copied()
                    .enumerate()
                    .find(|(i, _)| enc.possible_crtcs & (1 << i) != 0)
                    .map(|(_, id)| id)
                    .unwrap_or(crtcs[0])
            };

            let mut dumb = CreateDumb {
                width: mode.hdisplay as u32,
                height: mode.vdisplay as u32,
                bpp: 32,
                ..Default::default()
            };
            ioctl(fd, iowr::<CreateDumb>(0xB2), &mut dumb)?;
            let mut map_arg = MapDumb {
                handle: dumb.handle,
                ..Default::default()
            };
            ioctl(fd, iowr::<MapDumb>(0xB3), &mut map_arg)?;
            let len = dumb.size as usize;
            // SAFETY: offset/length come from the kernel's map_dumb answer.
            let map = unsafe {
                libc::mmap(
                    ptr::null_mut(),
                    len,
                    libc::PROT_READ | libc::PROT_WRITE,
                    libc::MAP_SHARED,
                    fd,
                    map_arg.offset as libc::off_t,
                )
            };
            if map == libc::MAP_FAILED {
                return Err(io::Error::last_os_error());
            }
            let mut addfb = FbCmd2 {
                width: dumb.width,
                height: dumb.height,
                pixel_format: XRGB8888,
                handles: [dumb.handle, 0, 0, 0],
                pitches: [dumb.pitch, 0, 0, 0],
                ..Default::default()
            };
            ioctl(fd, iowr::<FbCmd2>(0xB8), &mut addfb)?;
            let mut connector = cid;
            let mut crtc = Crtc {
                set_connectors_ptr: &mut connector as *mut u32 as u64,
                count_connectors: 1,
                crtc_id,
                fb_id: addfb.fb_id,
                mode_valid: 1,
                mode,
                ..Default::default()
            };
            ioctl(fd, iowr::<Crtc>(0xA2), &mut crtc)?;
            return Ok(Fb {
                backend: Backend::Drm {
                    file,
                    dumb: dumb.handle,
                    fb: addfb.fb_id,
                },
                w: dumb.width as usize,
                h: dumb.height as usize,
                stride: dumb.pitch as usize,
                bpp: 4,
                len,
                map: map as *mut u8,
            });
        }
        Err(io::Error::new(
            io::ErrorKind::NotFound,
            "no connected DRM connector",
        ))
    }

    fn open_fbdev() -> io::Result<Self> {
        let file = OpenOptions::new().read(true).write(true).open("/dev/fb0")?;
        let size = attr("virtual_size")
            .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, "virtual_size"))?;
        let (w, h) = size
            .split_once(',')
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidData, "bad virtual_size"))?;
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
        Ok(Fb {
            backend: Backend::Fbdev { _file: file },
            w,
            h,
            stride,
            bpp,
            len,
            map: map as *mut u8,
        })
    }

    pub fn drop_master(&self) {
        if let Backend::Drm { file, .. } = &self.backend {
            // SAFETY: DRM_IOCTL_DROP_MASTER takes no argument.
            unsafe {
                libc::ioctl(file.as_raw_fd(), 0x641f);
            }
        }
    }

    pub fn size(&self) -> (usize, usize) {
        (self.w, self.h)
    }

    /// Letterbox view of a canvas inside the display.
    pub fn view(&self, cw: usize, ch: usize) -> (i32, i32, usize, usize) {
        let mut vw = self.w;
        let mut vh = (ch * self.w / cw.max(1)).max(1);
        if vh > self.h {
            vh = self.h;
            vw = (cw * self.h / ch.max(1)).max(1);
        }
        (
            ((self.w - vw) / 2) as i32,
            ((self.h - vh) / 2) as i32,
            vw,
            vh,
        )
    }

    pub fn present(&mut self, canvas: &Canvas) {
        let (ox, oy, vw, vh) = self.view(canvas.w, canvas.h);
        for y in 0..self.h {
            for x in 0..self.w {
                self.put(x as i32, y as i32, crate::canvas::rgb(16, 20, 24));
            }
        }
        for dy in 0..vh {
            let sy = dy * canvas.h / vh;
            for dx in 0..vw {
                let sx = dx * canvas.w / vw;
                self.put(
                    ox + dx as i32,
                    oy + dy as i32,
                    canvas.px[sy * canvas.w + sx],
                );
            }
        }
    }

    /// Blits only a canvas rectangle (scaled). Used by the animated boot log
    /// so each new line costs one small write instead of a full-screen one.
    pub fn present_rect(&mut self, canvas: &Canvas, rx: i32, ry: i32, rw: i32, rh: i32) {
        let (ox, oy, vw, vh) = self.view(canvas.w, canvas.h);
        let cx0 = rx.max(0).min(canvas.w as i32) as i64;
        let cx1 = (rx + rw).max(0).min(canvas.w as i32) as i64;
        let cy0 = ry.max(0).min(canvas.h as i32) as i64;
        let cy1 = (ry + rh).max(0).min(canvas.h as i32) as i64;
        if cx0 >= cx1 || cy0 >= cy1 {
            return;
        }
        let dx0 = (cx0 * vw as i64 / canvas.w as i64) as i32 + ox;
        let dx1 = (cx1 * vw as i64 / canvas.w as i64) as i32 + ox;
        let dy0 = (cy0 * vh as i64 / canvas.h as i64) as i32 + oy;
        let dy1 = (cy1 * vh as i64 / canvas.h as i64) as i32 + oy;
        for dy in dy0..dy1 {
            let sy = ((dy - oy) as i64 * canvas.h as i64 / vh as i64) as usize;
            if sy >= canvas.h {
                continue;
            }
            for dx in dx0..dx1 {
                let sx = ((dx - ox) as i64 * canvas.w as i64 / vw as i64) as usize;
                if sx < canvas.w {
                    self.put(dx, dy, canvas.px[sy * canvas.w + sx]);
                }
            }
        }
    }

    fn put(&mut self, x: i32, y: i32, color: u16) {
        if x < 0 || y < 0 || x as usize >= self.w || y as usize >= self.h {
            return;
        }
        let off = y as usize * self.stride + x as usize * self.bpp;
        if off + self.bpp > self.len {
            return;
        }
        let r = ((color >> 11) & 0x1F) as u8;
        let g = ((color >> 5) & 0x3F) as u8;
        let b = (color & 0x1F) as u8;
        let r = (r << 3) | (r >> 2);
        let g = (g << 2) | (g >> 4);
        let b = (b << 3) | (b >> 2);
        // SAFETY: off + bpp <= len, the mapped region.
        unsafe {
            let p = self.map.add(off);
            if self.bpp >= 4 {
                *p = b;
                *p.add(1) = g;
                *p.add(2) = r;
                *p.add(3) = 0xFF;
            } else {
                *(p as *mut u16) =
                    ((r as u16 >> 3) << 11) | ((g as u16 >> 2) << 5) | (b as u16 >> 3);
            }
        }
    }
}

impl Drop for Fb {
    fn drop(&mut self) {
        // SAFETY: unmapping exactly the region mapped in open.
        unsafe {
            libc::munmap(self.map as *mut libc::c_void, self.len);
        }
        if let Backend::Drm { file, dumb, fb } = &self.backend {
            let fd = file.as_raw_fd();
            let mut fb_id = *fb;
            let _ = ioctl(fd, iowr::<u32>(0xAF), &mut fb_id);
            #[repr(C)]
            #[derive(Default)]
            struct DestroyDumb {
                handle: u32,
            }
            let mut d = DestroyDumb { handle: *dumb };
            let _ = ioctl(fd, iowr::<DestroyDumb>(0xB4), &mut d);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The uAPI layouts mirrored from drm_mode.h; verified against a C probe
    /// including the kernel's expected ioctl numbers.
    #[test]
    fn uapi_layout_matches_drm_mode_h() {
        assert_eq!(std::mem::size_of::<CardRes>(), 64);
        assert_eq!(std::mem::size_of::<ModeInfo>(), 68);
        assert_eq!(std::mem::size_of::<GetConnector>(), 80);
        assert_eq!(std::mem::size_of::<GetEncoder>(), 20);
        assert_eq!(std::mem::size_of::<Crtc>(), 104);
        assert_eq!(std::mem::size_of::<CreateDumb>(), 32);
        assert_eq!(std::mem::size_of::<MapDumb>(), 16);
        assert_eq!(std::mem::size_of::<FbCmd2>(), 104);
        assert_eq!(iowr::<CardRes>(0xA0) as u64, 0xC04064A0);
        assert_eq!(iowr::<Crtc>(0xA1) as u64, 0xC06864A1);
        assert_eq!(iowr::<Crtc>(0xA2) as u64, 0xC06864A2);
        assert_eq!(iowr::<GetConnector>(0xA7) as u64, 0xC05064A7);
        assert_eq!(iowr::<GetEncoder>(0xA6) as u64, 0xC01464A6);
        assert_eq!(iowr::<FbCmd2>(0xB8) as u64, 0xC06864B8);
        assert_eq!(iowr::<u32>(0xAF) as u64, 0xC00464AF);
        assert_eq!(iowr::<CreateDumb>(0xB2) as u64, 0xC02064B2);
        assert_eq!(iowr::<MapDumb>(0xB3) as u64, 0xC01064B3);
    }
}
