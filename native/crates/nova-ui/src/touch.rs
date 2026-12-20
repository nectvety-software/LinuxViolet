//! Touch input for the native UI: raw evdev, no libinput.

use std::fs::{File, OpenOptions};
use std::io;
use std::os::fd::{AsRawFd, RawFd};

/* linux/input-event-codes.h values: libc does not bind them. */
const EV_SYN: u16 = 0;
const EV_KEY: u16 = 1;
const EV_ABS: u16 = 3;
const SYN_REPORT: u16 = 0;
const ABS_X: u16 = 0;
const ABS_Y: u16 = 1;
const ABS_MT_POSITION_X: u16 = 0x35;
const ABS_MT_POSITION_Y: u16 = 0x36;
const BTN_TOUCH: u16 = 0x14a;

/// `EVIOCGABS(abs)` = _IOR('E', 0x40 + abs, struct input_absinfo).
fn eviocgabs(abs: u16) -> libc::Ioctl {
    let size = std::mem::size_of::<libc::input_absinfo>() as u32;
    ((2u32 << 30) | (size << 16) | ((b'E' as u32) << 8) | (0x40 + abs as u32))
        as libc::Ioctl
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TouchEvent {
    Down(i32, i32),
    Move(i32, i32),
    Up(i32, i32),
}

pub struct Touch {
    file: File,
    x: i32,
    y: i32,
    down: bool,
    sent_down: bool,
    moved: bool,
}

fn abs_range(fd: RawFd, code: u16) -> Option<(i32, i32)> {
    // SAFETY: EVIOCGABS fills a valid absinfo for a valid fd.
    unsafe {
        let mut ai: libc::input_absinfo = std::mem::zeroed();
        if libc::ioctl(fd, eviocgabs(code), &mut ai) == 0 && ai.maximum > ai.minimum
        {
            Some((ai.minimum, ai.maximum))
        } else {
            None
        }
    }
}

impl Touch {
    pub fn open() -> io::Result<Self> {
        for i in 0..32 {
            let path = format!("/dev/input/event{i}");
            let file = match OpenOptions::new().read(true).write(false).open(&path) {
                Ok(f) => f,
                Err(_) => continue,
            };
            let fd = file.as_raw_fd();
            if abs_range(fd, ABS_MT_POSITION_X).is_some()
                || abs_range(fd, ABS_X).is_some()
            {
                // Non-blocking so drain() never stalls the UI loop.
                // SAFETY: fcntl on our own fd.
                unsafe {
                    let flags = libc::fcntl(fd, libc::F_GETFL);
                    libc::fcntl(fd, libc::F_SETFL, flags | libc::O_NONBLOCK);
                }
                return Ok(Touch {
                    file,
                    x: 0,
                    y: 0,
                    down: false,
                    sent_down: false,
                    moved: false,
                });
            }
        }
        Err(io::Error::new(
            io::ErrorKind::NotFound,
            "no touchscreen evdev device",
        ))
    }

    pub fn drain(&mut self) -> io::Result<Vec<TouchEvent>> {
        let mut events = Vec::new();
        let mut buf = [0u8; std::mem::size_of::<libc::input_event>() * 64];
        loop {
            // SAFETY: buffer is valid for its length.
            let n = unsafe {
                libc::read(
                    self.file.as_raw_fd(),
                    buf.as_mut_ptr() as *mut libc::c_void,
                    buf.len(),
                )
            };
            if n < 0 {
                let e = io::Error::last_os_error();
                if e.kind() == io::ErrorKind::WouldBlock {
                    break;
                }
                return Err(e);
            }
            if n == 0 {
                break;
            }
            let chunk = &buf[..n as usize];
            let size = std::mem::size_of::<libc::input_event>();
            for raw in chunk.chunks_exact(size) {
                // SAFETY: read_unaligned handles the buffer alignment.
                let ev: libc::input_event =
                    unsafe { std::ptr::read_unaligned(raw.as_ptr() as *const _) };
                if ev.type_ == EV_ABS {
                    if ev.code == ABS_MT_POSITION_X || ev.code == ABS_X {
                        self.x = ev.value;
                        self.moved = true;
                    } else if ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y {
                        self.y = ev.value;
                        self.moved = true;
                    }
                } else if ev.type_ == EV_KEY && ev.code == BTN_TOUCH {
                    self.down = ev.value != 0;
                } else if ev.type_ == EV_SYN && ev.code == SYN_REPORT {
                    if self.down && !self.sent_down {
                        self.sent_down = true;
                        self.moved = false;
                        events.push(TouchEvent::Down(self.x, self.y));
                    } else if self.down && self.moved {
                        self.moved = false;
                        events.push(TouchEvent::Move(self.x, self.y));
                    } else if !self.down && self.sent_down {
                        self.sent_down = false;
                        events.push(TouchEvent::Up(self.x, self.y));
                    }
                }
            }
        }
        Ok(events)
    }
}
