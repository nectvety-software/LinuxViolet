//! Storage inspection: partitions from `/proc/partitions` and mounts from
//! `/proc/self/mountinfo`. Read-only in phase B; destructive operations
//! (format, fsck write) are deliberately not implemented yet.

use std::fs;
use std::io;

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
        let (Ok(major), Ok(minor), Ok(blocks)) =
            (f[0].parse(), f[1].parse(), f[2].parse())
        else {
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
}
