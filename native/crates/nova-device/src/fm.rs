//! FM radio through the V4L2 radio interface (/dev/radio0).
//!
//! The kernel tuner driver owns the RDS/TX hardware; userspace tunes with the
//! standard V4L2 ioctls. Frequencies are exchanged in kHz here and converted
//! to the V4L2 unit (62.5 Hz = 1/16 kHz).

use std::ffi::CString;
use std::io;
use std::os::fd::RawFd;

const VIDIOC_QUERYCAP: u32 = 0x8068_5600;
const VIDIOC_G_FREQUENCY: u32 = 0xc02c_5638;
const VIDIOC_S_FREQUENCY: u32 = 0x402c_5639;
const VIDIOC_G_TUNER: u32 = 0xc054_561d;
pub const V4L2_TUNER_RADIO: u32 = 1;
pub const V4L2_CAP_RADIO: u32 = 0x0004_0000;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct V4l2Capability {
    pub driver: [u8; 16],
    pub card: [u8; 32],
    pub bus_info: [u8; 32],
    pub version: u32,
    pub capabilities: u32,
    pub device_caps: u32,
    pub reserved: [u32; 3],
}

impl Default for V4l2Capability {
    fn default() -> Self {
        // SAFETY: all-zero is a valid POD struct.
        unsafe { std::mem::zeroed() }
    }
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct V4l2Frequency {
    pub tuner: u32,
    pub type_: u32,
    pub frequency: u32,
    pub reserved: [u32; 8],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct V4l2Tuner {
    pub index: u32,
    pub name: [u8; 32],
    pub type_: u32,
    pub capability: u32,
    pub rangelow: u32,
    pub rangehigh: u32,
    pub rxsubchans: u32,
    pub audmode: u32,
    pub signal: i32,
    pub afc: i32,
    pub reserved: [u32; 4],
}

impl Default for V4l2Tuner {
    fn default() -> Self {
        // SAFETY: all-zero is a valid POD struct.
        unsafe { std::mem::zeroed() }
    }
}

pub fn khz_to_v4l2(khz: u32) -> u32 {
    khz.saturating_mul(16)
}

pub fn v4l2_to_khz(value: u32) -> u32 {
    value / 16
}

pub struct FmRadio {
    fd: RawFd,
    pub card: String,
}

fn ioctl<T>(fd: RawFd, req: u32, arg: &mut T) -> io::Result<()> {
    // SAFETY: arg points to a valid T and req was built for that T.
    let rc = unsafe { libc::ioctl(fd, req as libc::Ioctl, arg as *mut T) };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

impl FmRadio {
    pub fn open(path: &str) -> io::Result<Self> {
        let c = CString::new(path).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
        // SAFETY: valid C path; open returns an owned fd.
        let fd = unsafe { libc::open(c.as_ptr(), libc::O_RDWR | libc::O_NONBLOCK) };
        if fd < 0 {
            return Err(io::Error::last_os_error());
        }
        let radio = FmRadio {
            fd,
            card: String::new(),
        };
        let mut cap = V4l2Capability::default();
        ioctl(fd, VIDIOC_QUERYCAP, &mut cap)?;
        if cap.capabilities & V4L2_CAP_RADIO == 0 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "device is not a V4L2 radio",
            ));
        }
        let end = cap.card.iter().position(|b| *b == 0).unwrap_or(32);
        let mut radio = radio;
        radio.card = String::from_utf8_lossy(&cap.card[..end]).into_owned();
        Ok(radio)
    }

    pub fn set_khz(&self, khz: u32) -> io::Result<()> {
        let mut f = V4l2Frequency {
            tuner: 0,
            type_: V4L2_TUNER_RADIO,
            frequency: khz_to_v4l2(khz),
            ..Default::default()
        };
        ioctl(self.fd, VIDIOC_S_FREQUENCY, &mut f)
    }

    pub fn get_khz(&self) -> io::Result<u32> {
        let mut f = V4l2Frequency {
            tuner: 0,
            type_: V4L2_TUNER_RADIO,
            ..Default::default()
        };
        ioctl(self.fd, VIDIOC_G_FREQUENCY, &mut f)?;
        Ok(v4l2_to_khz(f.frequency))
    }

    /// (signal 0..65535, stereo flag)
    pub fn status(&self) -> io::Result<(i32, bool)> {
        let mut t = V4l2Tuner {
            index: 0,
            ..Default::default()
        };
        ioctl(self.fd, VIDIOC_G_TUNER, &mut t)?;
        Ok((t.signal, t.rxsubchans & 2 != 0))
    }
}

impl Drop for FmRadio {
    fn drop(&mut self) {
        // SAFETY: fd owned by this radio.
        unsafe {
            libc::close(self.fd);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn uapi_layout_matches_videodev2_h() {
        assert_eq!(std::mem::size_of::<V4l2Capability>(), 104);
        assert_eq!(std::mem::size_of::<V4l2Frequency>(), 44);
        assert_eq!(std::mem::size_of::<V4l2Tuner>(), 84);
    }

    #[test]
    fn frequency_units() {
        // 99.5 MHz = 99_500 kHz -> V4L2 62.5 Hz units.
        assert_eq!(khz_to_v4l2(99_500), 1_592_000);
        assert_eq!(v4l2_to_khz(1_592_000), 99_500);
        assert_eq!(v4l2_to_khz(khz_to_v4l2(87_500)), 87_500);
    }

    #[test]
    fn open_missing_radio_is_a_clean_error() {
        assert!(FmRadio::open("/dev/definitely-not-radio").is_err());
    }
}
