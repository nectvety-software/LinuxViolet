//! `nova-sdcard` - microSD hot-plug watcher for the Nova Native userspace.
//!
//! Mirrors the legacy `/init` `mount_sd` loop without BusyBox: when an
//! `mmcblk1` card (or partition) is present it mounts the first exFAT/VFAT
//! filesystem rw at `/mnt/sdcard` with world-readable permissions, and
//! unmounts it when the card is removed.  The kernel already has exFAT and
//! VFAT built in; this is only mount orchestration, not a filesystem driver.

use std::fs;
use std::path::Path;
use std::time::Duration;

use nova_storage::{is_mounted, mount_rw, unmount};

const MOUNT_POINT: &str = "/mnt/sdcard";

fn candidates() -> Vec<String> {
    let mut devs: Vec<String> = Vec::new();
    let Ok(rd) = fs::read_dir("/dev") else {
        return devs;
    };
    for e in rd.filter_map(Result::ok) {
        let name = e.file_name().to_string_lossy().into_owned();
        if name.starts_with("mmcblk1p") || name == "mmcblk1" {
            devs.push(name);
        }
    }
    // Partitions first, then the whole card, like the legacy loop.
    devs.sort_by_key(|n| (n == "mmcblk1", n.clone()));
    devs.into_iter().map(|n| format!("/dev/{n}")).collect()
}

fn mount_sd() {
    if !Path::new("/dev/mmcblk1").exists() {
        if is_mounted(MOUNT_POINT) {
            let _ = unmount(MOUNT_POINT);
            println!("sdcard: removed, unmounted");
        }
        return;
    }
    if is_mounted(MOUNT_POINT) {
        return;
    }
    let _ = fs::create_dir_all(MOUNT_POINT);
    for dev in candidates() {
        for fstype in ["exfat", "vfat"] {
            if mount_rw(&dev, MOUNT_POINT, fstype, Some("umask=000")).is_ok() {
                println!("sdcard: {dev} mounted as {fstype}");
                return;
            }
        }
    }
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-sdcard {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if args.iter().any(|a| a == "--once") {
        mount_sd();
        return;
    }
    println!("nova-sdcard: watching /dev/mmcblk1 every 10s");
    loop {
        mount_sd();
        std::thread::sleep(Duration::from_secs(10));
    }
}
