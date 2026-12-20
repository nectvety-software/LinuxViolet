//! `nova-watchdog` - pets /dev/watchdog when the kernel exposes one.
//!
//! A hardware watchdog that nobody pets resets the device after its timeout
//! (the ~1 minute reboot loop). When the kernel has no watchdog device this
//! exits 0 and the service is simply inactive.

use std::ffi::CString;
use std::time::Duration;

/* linux/watchdog.h, kept as u32: libc::Ioctl is i32 on aarch64-musl. */
const WDIOC_SETTIMEOUT: u32 = 0xC004_5706;
const WDIOC_KEEPALIVE: u32 = 0x8004_5705;

fn main() {
    let path = CString::new("/dev/watchdog").unwrap();
    // SAFETY: valid C path; open returns an owned fd.
    let fd = unsafe { libc::open(path.as_ptr(), libc::O_WRONLY | libc::O_CLOEXEC) };
    if fd < 0 {
        eprintln!(
            "nova-watchdog: no /dev/watchdog ({})",
            std::io::Error::last_os_error()
        );
        return;
    }
    let mut timeout: libc::c_int = 30;
    // SAFETY: the ioctl takes an int pointer and we pass a valid one.
    unsafe {
        libc::ioctl(fd, WDIOC_SETTIMEOUT as libc::Ioctl, &mut timeout);
    }
    eprintln!("nova-watchdog: timeout {timeout}s, keepalive every 10s");
    let mut tick: u32 = 0;
    loop {
        // SAFETY: WDIOC_KEEPALIVE ignores its argument.
        unsafe {
            libc::ioctl(fd, WDIOC_KEEPALIVE as libc::Ioctl, &mut tick);
        }
        std::thread::sleep(Duration::from_secs(10));
    }
}
