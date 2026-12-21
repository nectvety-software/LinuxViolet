//! Storage inspection: partitions from `/proc/partitions` and mounts from
//! `/proc/self/mountinfo`. Read-only in phase B; destructive operations
//! (format, fsck write) are deliberately not implemented yet.

use std::ffi::CString;
use std::fs;
use std::io;
use std::mem::MaybeUninit;

pub use nova_mount::{is_mounted, mountinfo, MountEntry};

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Partition {
    pub major: u32,
    pub minor: u32,
    pub blocks: u64,
    pub name: String,
}

/// 1 KiB blocks, as reported by the kernel.
impl Partition {
    pub fn kib(&self) -> u64 {
        self.blocks
    }

    pub fn bytes(&self) -> u64 {
        self.blocks.saturating_mul(1024)
    }
}

pub fn partitions() -> io::Result<Vec<Partition>> {
    let text = fs::read_to_string("/proc/partitions")?;
    let mut out = Vec::new();
    for line in text.lines().skip(2) {
        let f: Vec<&str> = line.split_whitespace().collect();
        if f.len() != 4 {
            continue;
        }
        let (Ok(major), Ok(minor), Ok(blocks)) = (f[0].parse(), f[1].parse(), f[2].parse()) else {
            continue;
        };
        out.push(Partition {
            major,
            minor,
            blocks,
            name: f[3].to_string(),
        });
    }
    Ok(out)
}

/// The userdata partition mounted at `/opt` (the only writable store in the
/// current design).
pub fn userdata_mounted() -> bool {
    is_mounted("/opt")
}

/// Filesystem space, from `statvfs(2)`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SpaceInfo {
    pub block_size: u64,
    pub blocks: u64,
    pub free_blocks: u64,
    pub avail_blocks: u64,
}

impl SpaceInfo {
    pub fn total_bytes(&self) -> u64 {
        self.blocks.saturating_mul(self.block_size)
    }

    pub fn free_bytes(&self) -> u64 {
        self.free_blocks.saturating_mul(self.block_size)
    }

    pub fn available_bytes(&self) -> u64 {
        self.avail_blocks.saturating_mul(self.block_size)
    }

    pub fn used_bytes(&self) -> u64 {
        self.total_bytes().saturating_sub(self.free_bytes())
    }
}

pub fn statvfs(path: &str) -> io::Result<SpaceInfo> {
    let p = CString::new(path).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
    let mut st = MaybeUninit::<libc::statvfs>::uninit();
    // SAFETY: valid C string and an out pointer to a statvfs struct.
    let rc = unsafe { libc::statvfs(p.as_ptr(), st.as_mut_ptr()) };
    if rc != 0 {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: the call succeeded and initialized the struct.
    let st = unsafe { st.assume_init() };
    Ok(SpaceInfo {
        block_size: st.f_bsize as u64,
        blocks: st.f_blocks as u64,
        free_blocks: st.f_bfree as u64,
        avail_blocks: st.f_bavail as u64,
    })
}

/// Mounts a filesystem read-write (kernel ext4/vfat support does the work;
/// no filesystem is implemented here).
pub fn mount_rw(source: &str, target: &str, fstype: &str, data: Option<&str>) -> io::Result<()> {
    nova_mount::mount(source, target, fstype, 0, data)
}

pub fn unmount(target: &str) -> io::Result<()> {
    nova_mount::umount(target, false)
}

/// Mounts the GPT partition named `userdata` at `/opt` (the phone's only
/// writable store). Returns the device path when it mounted something, or
/// `None` when `/opt` is already mounted.
pub fn mount_userdata() -> io::Result<Option<String>> {
    if is_mounted("/opt") {
        return Ok(None);
    }
    let disk = "/dev/mmcblk0";
    let part = nova_device::find_partition(disk, "userdata")?
        .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, "no userdata partition"))?;
    let dev = part.device(disk);
    std::fs::create_dir_all("/opt")?;
    nova_mount::mount(&dev, "/opt", "ext4", 0, None)?;
    Ok(Some(dev))
}

/// Per-device I/O counters from `/sys/block/<dev>/stat`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct IoStats {
    pub reads: u64,
    pub read_sectors: u64,
    pub writes: u64,
    pub write_sectors: u64,
    pub io_ms: u64,
    pub weighted_io_ms: u64,
}

pub fn io_stats(dev: &str) -> io::Result<IoStats> {
    let text = fs::read_to_string(format!("/sys/block/{dev}/stat"))?;
    let f: Vec<u64> = text
        .split_whitespace()
        .filter_map(|s| s.parse().ok())
        .collect();
    if f.len() < 11 {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "short block stat",
        ));
    }
    Ok(IoStats {
        reads: f[0],
        read_sectors: f[2],
        writes: f[4],
        write_sectors: f[6],
        io_ms: f[9],
        weighted_io_ms: f[10],
    })
}

/// True when sysfs still reports the block device as running (not offline).
/// Filesystem errors themselves surface through mount/statvfs failures.
pub fn device_online(dev: &str) -> io::Result<bool> {
    match fs::read_to_string(format!("/sys/block/{dev}/device/state")) {
        Ok(s) => Ok(s.trim() == "running"),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(true),
        Err(e) => Err(e),
    }
}

/// Flushes all filesystems before power loss.
pub fn sync_all() {
    // SAFETY: sync takes no arguments.
    unsafe {
        libc::sync();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lists_partitions() {
        let parts = partitions().unwrap();
        assert!(!parts.is_empty());
        assert!(parts.iter().all(|p| !p.name.is_empty()));
        assert!(parts[0].bytes() >= 1024);
    }

    #[test]
    fn mount_table_is_available() {
        assert!(mountinfo().is_ok());
        assert!(is_mounted("/"));
    }

    #[test]
    fn space_and_io_stats() {
        let sp = statvfs("/").unwrap();
        assert!(sp.block_size > 0);
        assert!(sp.total_bytes() >= sp.free_bytes());
        assert!(sp.used_bytes() <= sp.total_bytes());
        if let Some(dev) = partitions().unwrap().first() {
            let base = dev.name.trim_end_matches(|c: char| c.is_ascii_digit());
            let _ = io_stats(base);
            let _ = device_online(base);
        }
    }

    #[test]
    fn bad_paths_fail_cleanly() {
        assert!(statvfs("/definitely/not/here").is_err());
        assert!(unmount("/definitely/not/mounted").is_err());
    }
}
