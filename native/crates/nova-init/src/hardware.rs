//! Hardware bootstrap for PID 1: firmware partitions, DSP bring-up and the
//! few sysfs knobs the old shell init used to set.
//!
//! This is configuration of existing kernel drivers, not driver code:
//! modem/Bluetooth firmware partitions are mounted read-only and exposed
//! through /lib/firmware, ADSP/CDSP are booted through their sysfs nodes,
//! the CPU governor and touch I2C power policy are written, and the panel
//! backlight is initialised.

use std::path::Path;

use nova_logging::Logger;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Status {
    Ok,
    Warn,
    Info,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Line {
    pub status: Status,
    pub text: String,
}

fn line(status: Status, text: impl Into<String>) -> Line {
    Line { status, text: text.into() }
}

fn write_attr(path: &str, value: &str) -> std::io::Result<()> {
    std::fs::write(path, format!("{value}\n"))
}

/// Creates `dst` as a symlink to `src` when no entry exists at `dst`.
/// `symlink_metadata` is used on purpose: `exists()` would follow a dangling
/// firmware link and report false.
fn symlink_missing(src: &Path, dst: &Path) -> std::io::Result<bool> {
    if std::fs::symlink_metadata(dst).is_ok() {
        return Ok(false);
    }
    std::os::unix::fs::symlink(src, dst)?;
    Ok(true)
}

fn mount_firmware_partition(disk: &str, gpt_name: &str, target: &str) -> Result<usize, String> {
    if nova_mount::is_mounted(target) {
        return Ok(0);
    }
    let part = nova_device::find_partition(disk, gpt_name)
        .map_err(|e| e.to_string())?
        .ok_or_else(|| format!("no {gpt_name} partition"))?;
    let dev = part.device(disk);
    std::fs::create_dir_all(target).map_err(|e| e.to_string())?;
    nova_mount::mount(&dev, target, "vfat", libc::MS_RDONLY as u64, None)
        .map_err(|e| format!("mount {dev} {target}: {e}"))?;
    let mut links = 0;
    if let Ok(entries) = std::fs::read_dir(Path::new(target).join("image")) {
        let fw = Path::new("/lib/firmware");
        let _ = std::fs::create_dir_all(fw);
        for entry in entries.filter_map(Result::ok) {
            let src = entry.path();
            if !src.is_file() {
                continue;
            }
            let Some(name) = src.file_name() else { continue };
            if symlink_missing(&src, &fw.join(name)).unwrap_or(false) {
                links += 1;
            }
        }
    }
    Ok(links)
}

fn bluetooth_firmware(disk: &str) -> Result<usize, String> {
    let part = nova_device::find_partition(disk, "bluetooth")
        .map_err(|e| e.to_string())?
        .ok_or_else(|| "no bluetooth partition".to_string())?;
    let dev = part.device(disk);
    let target = "/btfw";
    if !nova_mount::is_mounted(target) {
        std::fs::create_dir_all(target).map_err(|e| e.to_string())?;
        nova_mount::mount(&dev, target, "vfat", libc::MS_RDONLY as u64, None)
            .map_err(|e| format!("mount {dev} {target}: {e}"))?;
    }
    let qca = Path::new("/lib/firmware/qca");
    std::fs::create_dir_all(qca).map_err(|e| e.to_string())?;
    let mut links = 0;
    if let Ok(entries) = std::fs::read_dir(Path::new(target).join("image")) {
        for entry in entries.filter_map(Result::ok) {
            let src = entry.path();
            let name = src.file_name().and_then(|n| n.to_str()).unwrap_or("");
            if !(name.starts_with("crbtfw") || name.starts_with("crnv")) {
                continue;
            }
            if symlink_missing(&src, &qca.join(name)).unwrap_or(false) {
                links += 1;
            }
        }
    }
    Ok(links)
}

/// Legacy device names modem/rmtfs services expect (the old shell init
/// created them from the fixed violet partition layout).
fn legacy_device_links() {
    let _ = std::fs::create_dir_all("/dev/disk/by-partlabel");
    for (name, dev) in [
        ("modemst1", "/dev/mmcblk0p64"),
        ("modemst2", "/dev/mmcblk0p65"),
        ("fsc", "/dev/mmcblk0p14"),
        ("fsg", "/dev/mmcblk0p62"),
    ] {
        let dst = format!("/dev/disk/by-partlabel/{name}");
        if Path::new(dev).exists() && std::fs::symlink_metadata(&dst).is_err() {
            let _ = std::os::unix::fs::symlink(dev, &dst);
        }
    }
    if Path::new("/dev/uio0").exists()
        && std::fs::symlink_metadata("/dev/qcom_rmtfs_uio1").is_err()
    {
        let _ = std::os::unix::fs::symlink("/dev/uio0", "/dev/qcom_rmtfs_uio1");
    }
}

/// Runs the hardware bring-up; every step is best-effort and reported.
pub fn bringup(logger: &Logger, disk: &str) -> Vec<Line> {
    let mut out = Vec::new();
    let _ = std::fs::create_dir_all("/lib/firmware");
    legacy_device_links();

    match mount_firmware_partition(disk, "modem", "/modem") {
        Ok(n) => out.push(line(Status::Ok, format!("modem firmware: {n} file(s) linked"))),
        Err(e) => out.push(line(Status::Warn, format!("modem firmware: {e}"))),
    }
    match bluetooth_firmware(disk) {
        Ok(n) => out.push(line(Status::Ok, format!("bluetooth firmware: {n} file(s) linked"))),
        Err(e) => out.push(line(Status::Warn, format!("bluetooth firmware: {e}"))),
    }

    for (node, label) in [
        ("/sys/kernel/boot_adsp/boot", "adsp"),
        ("/sys/kernel/boot_cdsp/boot", "cdsp"),
    ] {
        if Path::new(node).exists() {
            match write_attr(node, "1") {
                Ok(()) => out.push(line(Status::Ok, format!("{label}: boot requested"))),
                Err(e) => out.push(line(Status::Warn, format!("{label}: {e}"))),
            }
        } else {
            out.push(line(Status::Info, format!("{label}: no boot node")));
        }
    }

    let mut gov = 0;
    for cpu in 0..8 {
        let p = format!("/sys/devices/system/cpu/cpu{cpu}/cpufreq/scaling_governor");
        if Path::new(&p).exists() && write_attr(&p, "schedutil").is_ok() {
            gov += 1;
        }
    }
    out.push(line(Status::Ok, format!("cpu governor schedutil: {gov} cpu")));

    for i in 0..4 {
        let p = format!("/sys/bus/i2c/devices/i2c-{i}/power/control");
        if Path::new(&p).exists() {
            let _ = write_attr(&p, "on");
        }
    }
    out.push(line(Status::Ok, "touch i2c power: on".to_string()));

    if Path::new("/sys/class/backlight/panel0-backlight/brightness").exists() {
        match write_attr("/sys/class/backlight/panel0-backlight/brightness", "3200") {
            Ok(()) => out.push(line(Status::Ok, "backlight: 3200")),
            Err(e) => out.push(line(Status::Warn, format!("backlight: {e}"))),
        }
    }

    for l in &out {
        match l.status {
            Status::Ok => logger.info(&l.text),
            Status::Warn => logger.warn(&l.text),
            Status::Info => logger.info(&l.text),
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn symlink_is_created_once_and_dangling_links_count() {
        let base = std::env::temp_dir().join(format!("nova-hw-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        std::fs::create_dir_all(base.join("fw")).unwrap();
        std::fs::write(base.join("src.bin"), b"x").unwrap();
        let dst = base.join("fw/link.bin");
        assert!(symlink_missing(&base.join("src.bin"), &dst).unwrap());
        assert!(!symlink_missing(&base.join("src.bin"), &dst).unwrap());
        // Dangling: source removed, the link still exists.
        std::fs::remove_file(base.join("src.bin")).unwrap();
        assert!(!symlink_missing(&base.join("src.bin"), &dst).unwrap());
        let _ = std::fs::remove_dir_all(base);
    }

    #[test]
    fn lines_carry_status() {
        let l = line(Status::Warn, "x");
        assert_eq!(l.status, Status::Warn);
        assert_eq!(l.text, "x");
    }
}
