//! Mount/umount helpers for the Nova Native userspace.
//!
//! Phase B implements the read-only half: parsing `/proc/self/mountinfo`
//! and answering "is this path mounted?". The actual `mount(2)`/`umount2(2)`
//! calls arrive with `nova-init` in phase C so they share one audited
//! syscall layer.

use std::ffi::CString;
use std::fs;
use std::io;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MountEntry {
    pub id: u32,
    pub parent: u32,
    pub device: String,
    pub root: String,
    pub mount_point: String,
    pub options: String,
    pub fs_type: String,
    pub source: String,
    pub super_options: String,
}

/// Parses one mountinfo line: `36 35 98:0 /mnt1 /mnt2 rw,noatime
/// master:1 - ext3 /dev/root rw,errors=continue`.
pub fn parse_mountinfo_line(line: &str) -> Option<MountEntry> {
    let fields: Vec<&str> = line.split_whitespace().collect();
    let sep = fields.iter().position(|f| *f == "-")?;
    if sep < 6 || fields.len() < sep + 4 {
        return None;
    }
    Some(MountEntry {
        id: fields[0].parse().ok()?,
        parent: fields[1].parse().ok()?,
        device: fields[2].to_string(),
        root: fields[3].to_string(),
        mount_point: fields[4].to_string(),
        options: fields[5].to_string(),
        fs_type: fields[sep + 1].to_string(),
        source: fields[sep + 2].to_string(),
        super_options: fields[sep + 3..].join(" "),
    })
}

pub fn mountinfo() -> io::Result<Vec<MountEntry>> {
    let text = fs::read_to_string("/proc/self/mountinfo")?;
    Ok(text.lines().filter_map(parse_mountinfo_line).collect())
}

pub fn is_mounted(path: &str) -> bool {
    let want = path.trim_end_matches('/');
    mountinfo()
        .map(|v| {
            v.iter().any(|m| {
                let mp = m.mount_point.trim_end_matches('/');
                mp == want
            })
        })
        .unwrap_or(false)
}

/// `mount(2)` wrapper. The kernel copies the strings, so they may be
/// temporary; `data` is filesystem-specific (e.g. `"umask=000"` for vfat).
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
    // SAFETY: NUL-terminated strings outlive the call; the kernel copies them.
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

/// `umount2(2)`. `lazy` detaches even when files are still open.
pub fn umount(target: &str, lazy: bool) -> io::Result<()> {
    let tgt = CString::new(target).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
    let flags = if lazy { libc::MNT_DETACH } else { 0 };
    // SAFETY: valid C string, no other pointers.
    let rc = unsafe { libc::umount2(tgt.as_ptr(), flags) };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

/// Mounts `fstype` at `target` unless it is already mounted. Returns true
/// when it mounted something new.
pub fn ensure_mounted(target: &str, fstype: &str) -> io::Result<bool> {
    if is_mounted(target) {
        return Ok(false);
    }
    fs::create_dir_all(target)?;
    mount("none", target, fstype, 0, None)?;
    Ok(true)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn root_is_mounted() {
        assert!(is_mounted("/"));
        assert!(!mountinfo().unwrap().is_empty());
        assert_eq!(ensure_mounted("/", "rootfs").unwrap(), false);
    }

    #[test]
    fn mount_errors_are_reported_not_fatal() {
        let e = mount("none", "/definitely/not/here", "tmpfs", 0, None).unwrap_err();
        assert!(e.raw_os_error().is_some());
        assert!(umount("/definitely/not/mounted", false).is_err());
    }

    #[test]
    fn parses_a_line() {
        let m = parse_mountinfo_line(
            "36 35 98:0 /mnt1 /mnt2 rw,noatime master:1 - ext3 /dev/root rw,errors=continue",
        )
        .unwrap();
        assert_eq!(m.id, 36);
        assert_eq!(m.mount_point, "/mnt2");
        assert_eq!(m.fs_type, "ext3");
        assert_eq!(m.source, "/dev/root");
        assert_eq!(m.super_options, "rw,errors=continue");
        assert!(parse_mountinfo_line("garbage").is_none());
    }
}
