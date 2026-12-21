//! Infrared sending through the Linux LIRC interface (/dev/lirc0).
//!
//! The kernel driver owns the IR LED and carrier; userspace only encodes the
//! protocol and writes pulse/space durations. NEC is implemented here (the
//! same timing as tools/drives-rs drv-ir, but usable from Linux userspace).

use std::ffi::CString;
use std::io;
use std::os::fd::RawFd;

/// LIRC_SET_SEND_MODE / LIRC_SET_SEND_CARRIER (linux/lirc.h, u32 argument).
/// Kept as u32: libc::Ioctl is i32 on aarch64-musl and u32 values exceed it.
const LIRC_SET_SEND_MODE: u32 = 0x4004_6911;
const LIRC_SET_SEND_CARRIER: u32 = 0x4004_6913;
/// LIRC_MODE_PULSE: write u32 pulse/space durations in microseconds.
pub const LIRC_MODE_PULSE: u32 = 2;
pub const NEC_CARRIER: u32 = 38_000;

/// NEC frame: 9 ms mark, 4.5 ms space, 32 bits LSB-first
/// (addr, ~addr, cmd, ~cmd), each bit 560 µs mark + 560/1690 µs space,
/// terminated by a 560 µs mark.
pub fn nec_durations(addr: u8, cmd: u8) -> Vec<u32> {
    let mut v = vec![9000, 4500];
    for byte in [addr, !addr, cmd, !cmd] {
        for bit in 0..8 {
            v.push(560);
            v.push(if byte & (1 << bit) != 0 { 1690 } else { 560 });
        }
    }
    v.push(560);
    v
}

pub struct LircSender {
    fd: RawFd,
}

impl LircSender {
    pub fn open(path: &str) -> io::Result<Self> {
        let c = CString::new(path).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
        // SAFETY: valid C path; open returns an owned fd.
        let fd = unsafe { libc::open(c.as_ptr(), libc::O_RDWR | libc::O_CLOEXEC) };
        if fd < 0 {
            return Err(io::Error::last_os_error());
        }
        let sender = LircSender { fd };
        sender.configure()?;
        Ok(sender)
    }

    fn ioctl_u32(&self, req: u32, mut value: u32) -> io::Result<()> {
        // SAFETY: the request encodes a u32 argument and we pass exactly that.
        let rc = unsafe { libc::ioctl(self.fd, req as libc::Ioctl, &mut value as *mut u32) };
        if rc == 0 {
            Ok(())
        } else {
            Err(io::Error::last_os_error())
        }
    }

    fn configure(&self) -> io::Result<()> {
        self.ioctl_u32(LIRC_SET_SEND_CARRIER, NEC_CARRIER)?;
        self.ioctl_u32(LIRC_SET_SEND_MODE, LIRC_MODE_PULSE)
    }

    /// Writes alternating mark/space durations in microseconds.
    pub fn send(&self, durations: &[u32]) -> io::Result<()> {
        let mut bytes = Vec::with_capacity(durations.len() * 4);
        for d in durations {
            bytes.extend_from_slice(&d.to_le_bytes());
        }
        let mut written = 0;
        while written < bytes.len() {
            // SAFETY: slice pointer + remaining length are valid.
            let n = unsafe {
                libc::write(
                    self.fd,
                    bytes[written..].as_ptr() as *const libc::c_void,
                    bytes.len() - written,
                )
            };
            if n < 0 {
                let e = io::Error::last_os_error();
                if e.kind() == io::ErrorKind::Interrupted {
                    continue;
                }
                return Err(e);
            }
            written += n as usize;
        }
        Ok(())
    }
}

impl Drop for LircSender {
    fn drop(&mut self) {
        // SAFETY: fd owned by this sender.
        unsafe {
            libc::close(self.fd);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn nec_frame_shape() {
        let v = nec_durations(0x20, 0x10);
        assert_eq!(v[0], 9000);
        assert_eq!(v[1], 4500);
        assert_eq!(*v.last().unwrap(), 560);
        assert_eq!(v.len(), 2 + 32 * 2 + 1);
        // Each (byte, !byte) pair contributes exactly eight 1-bits.
        assert_eq!(v.iter().filter(|d| **d == 1690).count(), 16);
        assert_eq!(v.iter().filter(|d| **d == 560).count(), 32 + 16 + 1);
    }

    #[test]
    fn nec_is_lsb_first() {
        // addr 0x01: first data bit is 1 -> 1690 after the first 560 mark.
        let v = nec_durations(0x01, 0x00);
        assert_eq!(v[3], 1690);
        // addr 0x02: second bit is 1.
        let v = nec_durations(0x02, 0x00);
        assert_eq!(v[3], 560);
        assert_eq!(v[5], 1690);
    }

    #[test]
    fn open_missing_device_is_a_clean_error() {
        assert!(LircSender::open("/dev/definitely-not-lirc").is_err());
    }
}
