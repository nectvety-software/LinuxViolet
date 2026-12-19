//! Early filesystem setup for PID 1: mount the API filesystems the rest of
//! the userspace expects. Every mount is skipped when the target is already
//! a mount point, so running inside a prepared initramfs or a test namespace
//! is safe.

use std::ffi::CString;
use std::io;
use std::path::Path;

use nova_logging::Logger;

pub fn mount(
    source: &str,
    target: &str,
    fstype: &str,
    flags: u64,
    data: Option<&str>,
) -> io::Result<()> {
    let src = CString::new(source).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
    let tgt = CString::new(target).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
    let fs = CString::new(fstype).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
    let dat = data
        .map(CString::new)
        .transpose()
        .map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
    let data_ptr = dat
        .as_ref()
        .map(|d| d.as_ptr() as *const libc::c_void)
        .unwrap_or(std::ptr::null());
    // SAFETY: all strings are valid NUL-terminated C strings that outlive the
    // call; the kernel copies them.
    let rc = unsafe {
        libc::mount(
            src.as_ptr(),
            tgt.as_ptr(),
            fs.as_ptr(),
            flags as libc::c_ulong,
            data_ptr,
        )
    };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

fn ensure(target: &str, fstype: &str, logger: &Logger) -> io::Result<()> {
    if nova_mount::is_mounted(target) {
        logger.info(&format!("mount {target}: already mounted"));
        return Ok(());
    }
    if !Path::new(target).exists() {
        std::fs::create_dir_all(target)?;
    }
    match mount("none", target, fstype, 0, None) {
        Ok(()) => {
            logger.info(&format!("mount {target}: {fstype}"));
            Ok(())
        }
        Err(e) if e.raw_os_error() == Some(libc::EBUSY) => {
            logger.info(&format!("mount {target}: busy, keeping existing"));
            Ok(())
        }
        Err(e) => {
            logger.warn(&format!("mount {target} ({fstype}) failed: {e}"));
            Err(e)
        }
    }
}

/// Mounts /proc, /sys, /dev, /dev/pts, /run and /tmp. Returns the number of
/// filesystems that could not be mounted (0 = fully ready).
pub fn api_filesystems(logger: &Logger) -> usize {
    let mut failed = 0;
    std::fs::create_dir_all("/dev/pts").ok();
    std::fs::create_dir_all("/run").ok();
    std::fs::create_dir_all("/tmp").ok();

    for (target, fstype) in [
        ("/proc", "proc"),
        ("/sys", "sysfs"),
        ("/dev", "devtmpfs"),
        ("/dev/pts", "devpts"),
        ("/run", "tmpfs"),
        ("/tmp", "tmpfs"),
    ] {
        if let Err(e) = ensure(target, fstype, logger) {
            failed += 1;
            // devtmpfs can be absent on kernels without DEVTMPFS: a tmpfs
            // /dev still lets init create the few nodes it needs later.
            if target == "/dev" && e.raw_os_error() == Some(libc::ENODEV) {
                let _ = mount("none", "/dev", "tmpfs", 0, None);
            }
        }
    }

    // /dev/ptmx is the master side of the devpts mount.
    if !Path::new("/dev/ptmx").exists() {
        // SAFETY: both arguments are static C strings.
        unsafe {
            libc::symlink(
                b"pts/ptmx\0".as_ptr() as *const libc::c_char,
                b"/dev/ptmx\0".as_ptr() as *const libc::c_char,
            );
        }
    }
    logger.info(&format!("api filesystems: failed={failed}"));
    failed
}
