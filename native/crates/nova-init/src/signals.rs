//! Signal handling for PID 1.
//!
//! Handlers only set atomic flags; the main loop does the actual work
//! (reaping, shutdown), which keeps async-signal-safety simple. As PID 1 the
//! kernel already ignores unhandled signals, but we still install handlers so
//! `SIGTERM`/`SIGINT` can request an orderly shutdown and `SIGCHLD` wakes the
//! reaper.

use std::io;
use std::sync::atomic::{AtomicBool, Ordering};

static TERM: AtomicBool = AtomicBool::new(false);
static INT: AtomicBool = AtomicBool::new(false);
static CHLD: AtomicBool = AtomicBool::new(false);

extern "C" fn handler(sig: libc::c_int) {
    match sig {
        libc::SIGTERM => TERM.store(true, Ordering::SeqCst),
        libc::SIGINT => INT.store(true, Ordering::SeqCst),
        libc::SIGCHLD => CHLD.store(true, Ordering::SeqCst),
        _ => {}
    }
}

pub fn install() -> io::Result<()> {
    for sig in [libc::SIGTERM, libc::SIGINT, libc::SIGCHLD] {
        // SAFETY: zeroed sigaction is a valid starting point; the handler is
        // an extern "C" fn and the mask is filled by sigemptyset.
        unsafe {
            let mut sa: libc::sigaction = std::mem::zeroed();
            let h: extern "C" fn(libc::c_int) = handler;
            sa.sa_sigaction = h as usize;
            libc::sigemptyset(&mut sa.sa_mask);
            sa.sa_flags = libc::SA_RESTART;
            if libc::sigaction(sig, &sa, std::ptr::null_mut()) != 0 {
                return Err(io::Error::last_os_error());
            }
        }
    }
    Ok(())
}

fn take(flag: &AtomicBool) -> bool {
    flag.swap(false, Ordering::SeqCst)
}

pub fn take_term() -> bool {
    take(&TERM)
}

pub fn take_int() -> bool {
    take(&INT)
}

pub fn take_chld() -> bool {
    take(&CHLD)
}
