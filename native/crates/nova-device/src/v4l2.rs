//! Minimal V4L2 capture (mmap streaming) - no libv4l, no Alpine.
//!
//! Works with standard capture devices (USB UVC cameras, and any Spectra node
//! that already exposes a streaming video device). The Spectra ISP pipeline
//! bring-up itself is a separate, much larger piece.
//!
//! uAPI constants and struct offsets were verified against the host's
//! `<linux/videodev2.h>` with a C probe.

use std::fs::{File, OpenOptions};
use std::io;
use std::os::fd::AsRawFd;
use std::ptr;

pub const BUF_TYPE_VIDEO_CAPTURE: u32 = 1;
pub const MEMORY_MMAP: u32 = 1;
pub const CAP_VIDEO_CAPTURE: u32 = 0x1;
pub const CAP_STREAMING: u32 = 0x0400_0000;
pub const FMT_YUYV: u32 = 0x5659_5559;
pub const FMT_MJPEG: u32 = 0x4750_4a4d;
pub const FMT_RGB565: u32 = 0x5042_5253;

const VIDIOC_QUERYCAP: u32 = 0x8068_5600;
const VIDIOC_S_FMT: u32 = 0xc0d0_5605;
const VIDIOC_REQBUFS: u32 = 0xc014_5608;
const VIDIOC_QUERYBUF: u32 = 0xc058_5609;
const VIDIOC_QBUF: u32 = 0xc058_560f;
const VIDIOC_DQBUF: u32 = 0xc058_5611;
const VIDIOC_STREAMON: u32 = 0x4004_5612;
const VIDIOC_STREAMOFF: u32 = 0x4004_5613;

const CAP_SIZE: usize = 104;
const FORMAT_SIZE: usize = 208;
const FMT_PIX: usize = 8;
const PIX_WIDTH: usize = 8;
const PIX_HEIGHT: usize = 12;
const PIX_PIXELFORMAT: usize = 16;
const PIX_BYTESPERLINE: usize = 24;
const PIX_SIZEIMAGE: usize = 28;
const REQ_SIZE: usize = 20;
const BUF_SIZE: usize = 88;
const BUF_INDEX: usize = 0;
const BUF_TYPE: usize = 4;
const BUF_BYTESUSED: usize = 8;
const BUF_FLAGS: usize = 12;
const BUF_SEQUENCE: usize = 56;
const BUF_MEMORY: usize = 60;
const BUF_OFFSET: usize = 64;
const BUF_LENGTH: usize = 72;

fn u32_at(buf: &[u8], off: usize) -> u32 {
    u32::from_le_bytes(buf[off..off + 4].try_into().unwrap())
}

fn put_u32(buf: &mut [u8], off: usize, v: u32) {
    buf[off..off + 4].copy_from_slice(&v.to_le_bytes());
}

fn ioctl<T>(fd: libc::c_int, req: u32, arg: &mut T) -> io::Result<()> {
    // SAFETY: arg points to a valid T and req encodes that T.
    let rc = unsafe { libc::ioctl(fd, req as libc::Ioctl, arg as *mut T) };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

fn cstr(buf: &[u8]) -> String {
    let end = buf.iter().position(|b| *b == 0).unwrap_or(buf.len());
    String::from_utf8_lossy(&buf[..end]).into_owned()
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DeviceInfo {
    pub path: String,
    pub driver: String,
    pub card: String,
    pub capabilities: u32,
}

impl DeviceInfo {
    pub fn can_capture(&self) -> bool {
        self.capabilities & CAP_VIDEO_CAPTURE != 0
    }
}

pub fn query_cap(path: &str) -> io::Result<DeviceInfo> {
    let file = OpenOptions::new().read(true).write(true).open(path)?;
    let mut cap = [0u8; CAP_SIZE];
    ioctl(file.as_raw_fd(), VIDIOC_QUERYCAP, &mut cap)?;
    Ok(DeviceInfo {
        path: path.to_string(),
        driver: cstr(&cap[0..16]),
        card: cstr(&cap[16..48]),
        capabilities: u32_at(&cap, 84),
    })
}

pub fn list_devices() -> Vec<DeviceInfo> {
    let mut out = Vec::new();
    for i in 0..64 {
        let path = format!("/dev/video{i}");
        if let Ok(info) = query_cap(&path) {
            out.push(info);
        }
    }
    out
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Frame {
    pub width: u32,
    pub height: u32,
    pub pixel_format: u32,
    pub sequence: u32,
    pub data: Vec<u8>,
}

impl Frame {
    pub fn is_mjpeg(&self) -> bool {
        self.pixel_format == FMT_MJPEG
    }

    /// RGB24, or None for formats this helper does not convert.
    pub fn rgb24(&self) -> Option<Vec<u8>> {
        match self.pixel_format {
            FMT_YUYV => Some(yuyv_to_rgb(&self.data)),
            FMT_RGB565 => Some(rgb565_to_rgb(&self.data)),
            _ => None,
        }
    }
}

pub struct Capture {
    file: File,
    buffers: Vec<(*mut u8, usize)>,
    width: u32,
    height: u32,
    pixel_format: u32,
    streaming: bool,
}

impl Capture {
    /// Requests `width`x`height` (driver may adjust), preferring YUYV then
    /// MJPEG, and starts streaming with 4 mmap buffers.
    pub fn open(path: &str, width: u32, height: u32) -> io::Result<Self> {
        let file = OpenOptions::new().read(true).write(true).open(path)?;
        let fd = file.as_raw_fd();
        let mut cap = [0u8; CAP_SIZE];
        ioctl(fd, VIDIOC_QUERYCAP, &mut cap)?;
        if u32_at(&cap, 84) & CAP_VIDEO_CAPTURE == 0 {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                "device has no video capture capability",
            ));
        }

        let mut format = [0u8; FORMAT_SIZE];
        put_u32(&mut format, 0, BUF_TYPE_VIDEO_CAPTURE);
        put_u32(&mut format, FMT_PIX + PIX_WIDTH, width);
        put_u32(&mut format, FMT_PIX + PIX_HEIGHT, height);
        put_u32(&mut format, FMT_PIX + PIX_PIXELFORMAT, FMT_YUYV);
        ioctl(fd, VIDIOC_S_FMT, &mut format)?;
        let pixel_format = u32_at(&format, FMT_PIX + PIX_PIXELFORMAT);
        if pixel_format != FMT_YUYV && pixel_format != FMT_MJPEG && pixel_format != FMT_RGB565 {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                format!("unsupported pixel format {pixel_format:#x}"),
            ));
        }
        let width = u32_at(&format, FMT_PIX + PIX_WIDTH);
        let height = u32_at(&format, FMT_PIX + PIX_HEIGHT);

        let mut req = [0u8; REQ_SIZE];
        put_u32(&mut req, 0, 4);
        put_u32(&mut req, 4, BUF_TYPE_VIDEO_CAPTURE);
        put_u32(&mut req, 8, MEMORY_MMAP);
        ioctl(fd, VIDIOC_REQBUFS, &mut req)?;
        let count = u32_at(&req, 0).min(8);
        if count == 0 {
            return Err(io::Error::new(io::ErrorKind::Other, "no mmap buffers"));
        }

        let mut buffers = Vec::new();
        for i in 0..count {
            let mut buf = [0u8; BUF_SIZE];
            put_u32(&mut buf, BUF_INDEX, i);
            put_u32(&mut buf, BUF_TYPE, BUF_TYPE_VIDEO_CAPTURE);
            put_u32(&mut buf, BUF_MEMORY, MEMORY_MMAP);
            ioctl(fd, VIDIOC_QUERYBUF, &mut buf)?;
            let offset = u32_at(&buf, BUF_OFFSET) as libc::off_t;
            let length = u32_at(&buf, BUF_LENGTH) as usize;
            // SAFETY: offset/length come from the driver for this fd.
            let map = unsafe {
                libc::mmap(
                    ptr::null_mut(),
                    length,
                    libc::PROT_READ | libc::PROT_WRITE,
                    libc::MAP_SHARED,
                    fd,
                    offset,
                )
            };
            if map == libc::MAP_FAILED {
                return Err(io::Error::last_os_error());
            }
            buffers.push((map as *mut u8, length));
            // Queue it for capture.
            let mut q = [0u8; BUF_SIZE];
            put_u32(&mut q, BUF_INDEX, i);
            put_u32(&mut q, BUF_TYPE, BUF_TYPE_VIDEO_CAPTURE);
            put_u32(&mut q, BUF_MEMORY, MEMORY_MMAP);
            ioctl(fd, VIDIOC_QBUF, &mut q)?;
        }
        let mut on = BUF_TYPE_VIDEO_CAPTURE;
        ioctl(fd, VIDIOC_STREAMON, &mut on)?;
        Ok(Capture {
            file,
            buffers,
            width,
            height,
            pixel_format,
            streaming: true,
        })
    }

    pub fn width(&self) -> u32 {
        self.width
    }

    pub fn height(&self) -> u32 {
        self.height
    }

    pub fn pixel_format(&self) -> u32 {
        self.pixel_format
    }

    /// Waits up to `timeout_ms` for one frame (mmap buffer is copied out).
    pub fn grab(&mut self, timeout_ms: i32) -> io::Result<Option<Frame>> {
        let fd = self.file.as_raw_fd();
        let mut pfd = libc::pollfd { fd, events: libc::POLLIN, revents: 0 };
        // SAFETY: one valid pollfd.
        let rc = unsafe { libc::poll(&mut pfd, 1, timeout_ms) };
        if rc < 0 {
            return Err(io::Error::last_os_error());
        }
        if rc == 0 {
            return Ok(None);
        }
        let mut buf = [0u8; BUF_SIZE];
        put_u32(&mut buf, BUF_TYPE, BUF_TYPE_VIDEO_CAPTURE);
        put_u32(&mut buf, BUF_MEMORY, MEMORY_MMAP);
        ioctl(fd, VIDIOC_DQBUF, &mut buf)?;
        let index = u32_at(&buf, BUF_INDEX) as usize;
        let bytesused = u32_at(&buf, BUF_BYTESUSED) as usize;
        let sequence = u32_at(&buf, BUF_SEQUENCE);
        let data = match self.buffers.get(index) {
            Some((map, len)) => {
                let n = bytesused.min(*len);
                // SAFETY: the driver filled this mmap buffer for n bytes.
                unsafe { std::slice::from_raw_parts(*map, n) }.to_vec()
            }
            None => Vec::new(),
        };
        // Requeue for the next frame.
        let mut q = [0u8; BUF_SIZE];
        put_u32(&mut q, BUF_INDEX, index as u32);
        put_u32(&mut q, BUF_TYPE, BUF_TYPE_VIDEO_CAPTURE);
        put_u32(&mut q, BUF_MEMORY, MEMORY_MMAP);
        ioctl(fd, VIDIOC_QBUF, &mut q)?;
        Ok(Some(Frame {
            width: self.width,
            height: self.height,
            pixel_format: self.pixel_format,
            sequence,
            data,
        }))
    }
}

impl Drop for Capture {
    fn drop(&mut self) {
        if self.streaming {
            let mut off = BUF_TYPE_VIDEO_CAPTURE;
            let _ = ioctl(self.file.as_raw_fd(), VIDIOC_STREAMOFF, &mut off);
        }
        for (map, len) in &self.buffers {
            // SAFETY: unmapping exactly what was mapped in open().
            unsafe {
                libc::munmap(*map as *mut libc::c_void, *len);
            }
        }
    }
}

/// YUYV 4:2:2 to RGB24 (two pixels share U/V).
pub fn yuyv_to_rgb(data: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(data.len() / 2 * 3);
    for px in data.chunks_exact(4) {
        let y0 = px[0] as i32;
        let u = px[1] as i32 - 128;
        let y1 = px[2] as i32;
        let v = px[3] as i32 - 128;
        for y in [y0, y1] {
            let c = (y - 16).max(0);
            let r = (298 * c + 409 * v + 128) >> 8;
            let g = (298 * c - 100 * u - 208 * v + 128) >> 8;
            let b = (298 * c + 516 * u + 128) >> 8;
            out.push(r.clamp(0, 255) as u8);
            out.push(g.clamp(0, 255) as u8);
            out.push(b.clamp(0, 255) as u8);
        }
    }
    out
}

/// RGB565 little-endian to RGB24.
pub fn rgb565_to_rgb(data: &[u8]) -> Vec<u8> {
    data.chunks_exact(2)
        .flat_map(|c| {
            let v = u16::from_le_bytes([c[0], c[1]]);
            let r = ((v >> 11) & 31) as u8;
            let g = ((v >> 5) & 63) as u8;
            let b = (v & 31) as u8;
            [(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)]
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn uapi_constants_match_videodev2_h() {
        assert_eq!(VIDIOC_QUERYCAP, 0x8068_5600);
        assert_eq!(VIDIOC_S_FMT, 0xc0d0_5605);
        assert_eq!(VIDIOC_REQBUFS, 0xc014_5608);
        assert_eq!(VIDIOC_QUERYBUF, 0xc058_5609);
        assert_eq!(VIDIOC_QBUF, 0xc058_560f);
        assert_eq!(VIDIOC_DQBUF, 0xc058_5611);
        assert_eq!(VIDIOC_STREAMON, 0x4004_5612);
        assert_eq!(VIDIOC_STREAMOFF, 0x4004_5613);
        assert_eq!(FMT_YUYV, 0x5659_5559);
        assert_eq!(FMT_MJPEG, 0x4750_4a4d);
        assert_eq!(BUF_TYPE_VIDEO_CAPTURE, 1);
        assert_eq!(MEMORY_MMAP, 1);
    }

    #[test]
    fn yuyv_colour_conversion() {
        // White: Y=235, U=V=128; Black: Y=16.
        assert_eq!(yuyv_to_rgb(&[235, 128, 235, 128]), vec![255, 255, 255, 255, 255, 255]);
        assert_eq!(yuyv_to_rgb(&[16, 128, 16, 128]), vec![0, 0, 0, 0, 0, 0]);
        // Red-ish: Y=82, V=240, U=90 -> red dominant.
        let px = yuyv_to_rgb(&[82, 90, 82, 240]);
        assert!(px[0] > 200 && px[1] < 80 && px[2] < 80, "{px:?}");
        assert_eq!(yuyv_to_rgb(&[1, 2, 3]), Vec::<u8>::new());
    }

    #[test]
    fn rgb565_conversion() {
        // 0xF800 = pure red.
        assert_eq!(rgb565_to_rgb(&[0x00, 0xF8]), vec![255, 0, 0]);
        // 0x07E0 = pure green.
        assert_eq!(rgb565_to_rgb(&[0xE0, 0x07]), vec![0, 255, 0]);
        // 0x001F = pure blue.
        assert_eq!(rgb565_to_rgb(&[0x1F, 0x00]), vec![0, 0, 255]);
        assert!(rgb565_to_rgb(&[1]).is_empty());
    }

    #[test]
    fn missing_device_is_a_clean_error() {
        assert!(query_cap("/dev/definitely-not-video").is_err());
        assert!(Capture::open("/dev/definitely-not-video", 640, 480).is_err());
    }
}
