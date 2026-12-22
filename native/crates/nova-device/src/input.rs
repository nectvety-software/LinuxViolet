//! Input/switch helpers: headset jack detection and power-domain info.
//!
//! The WCD937x MBHC driver reports jack state as evdev switches
//! (`SW_HEADPHONE_INSERT`, `SW_MICROPHONE_INSERT`, ...). Userspace only reads
//! them, so this module scans `/dev/input/event*` with EVIOCGBIT/EVIOCGSW.

use std::fs::File;
use std::io;
use std::os::fd::AsRawFd;

pub const EV_SW: u8 = 0x05;
pub const SW_HEADPHONE_INSERT: u32 = 0x02;
pub const SW_MICROPHONE_INSERT: u32 = 0x04;
pub const SW_LINEOUT_INSERT: u32 = 0x06;
pub const SW_JACK_PHYSICAL_INSERT: u32 = 0x07;

fn ioc(dir: u32, ty: u8, nr: u8, size: usize) -> libc::Ioctl {
    ((dir << 30) | ((size as u32) << 16) | ((ty as u32) << 8) | nr as u32) as libc::Ioctl
}

fn eviocgbit(ev: u8, len: usize) -> libc::Ioctl {
    ioc(2, b'E', 0x20 + ev, len)
}

fn eviocgsw(len: usize) -> libc::Ioctl {
    ioc(2, b'E', 0x18, len)
}

fn eviocgname(len: usize) -> libc::Ioctl {
    ioc(2, b'E', 0x06, len)
}

pub fn switch_names(bits: u64) -> Vec<&'static str> {
    let mut out = Vec::new();
    for (bit, name) in [
        (SW_HEADPHONE_INSERT, "headphone"),
        (SW_MICROPHONE_INSERT, "microphone"),
        (SW_LINEOUT_INSERT, "lineout"),
        (SW_JACK_PHYSICAL_INSERT, "jack"),
    ] {
        if bits & (1 << bit) != 0 {
            out.push(name);
        }
    }
    out
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SwitchDevice {
    pub name: String,
    pub bits: u64,
}

/// All evdev devices that expose EV_SW, with their current switch bitmap.
pub fn switch_devices() -> io::Result<Vec<SwitchDevice>> {
    let mut out = Vec::new();
    let word = std::mem::size_of::<libc::c_ulong>();
    for i in 0..32 {
        let path = format!("/dev/input/event{i}");
        let Ok(file) = File::open(&path) else {
            continue;
        };
        let fd = file.as_raw_fd();
        let mut sw_bits = [0u8; 8];
        // SAFETY: buffers are valid for the requested ioctl lengths.
        let has_sw = unsafe {
            libc::ioctl(
                fd,
                eviocgbit(EV_SW, sw_bits.len()),
                sw_bits.as_mut_ptr() as *mut libc::c_void,
            )
        } == 0;
        if !has_sw || sw_bits.iter().all(|b| *b == 0) {
            continue;
        }
        let mut state = [0u8; 8];
        if unsafe {
            libc::ioctl(
                fd,
                eviocgsw(word),
                state.as_mut_ptr() as *mut libc::c_void,
            )
        } != 0
        {
            continue;
        }
        let mut name_buf = [0u8; 80];
        let name = if unsafe {
            libc::ioctl(
                fd,
                eviocgname(name_buf.len()),
                name_buf.as_mut_ptr() as *mut libc::c_void,
            )
        } >= 0
        {
            let end = name_buf.iter().position(|b| *b == 0).unwrap_or(80);
            String::from_utf8_lossy(&name_buf[..end]).into_owned()
        } else {
            path.clone()
        };
        out.push(SwitchDevice {
            name,
            bits: u64::from_ne_bytes(state),
        });
    }
    Ok(out)
}

/// What `/sys/power/state` advertises (`freeze mem disk`).
pub fn power_states() -> io::Result<Vec<String>> {
    Ok(std::fs::read_to_string("/sys/power/state")?
        .split_whitespace()
        .map(str::to_string)
        .collect())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn decodes_switch_names() {
        let bits = (1 << SW_HEADPHONE_INSERT) | (1 << SW_MICROPHONE_INSERT);
        assert_eq!(switch_names(bits), vec!["headphone", "microphone"]);
        assert!(switch_names(0).is_empty());
        assert_eq!(switch_names(1 << SW_JACK_PHYSICAL_INSERT), vec!["jack"]);
    }

    #[test]
    fn scan_is_tolerant_on_host() {
        // WSL has input event nodes or not; either way no panic.
        assert!(switch_devices().is_ok());
        if let Ok(states) = power_states() {
            assert!(states.iter().any(|s| s == "mem"));
        }
    }
}
