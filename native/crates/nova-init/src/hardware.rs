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
    Line {
        status,
        text: text.into(),
    }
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

/// Replaces an existing symlink/file (legacy `ln -sf` for QCA Bluetooth
/// firmware which the driver expects under /lib/firmware/qca).
fn symlink_force(src: &Path, dst: &Path) -> std::io::Result<()> {
    if std::fs::symlink_metadata(dst).is_ok() {
        let _ = std::fs::remove_file(dst);
    }
    std::os::unix::fs::symlink(src, dst)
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
            let Some(name) = src.file_name() else {
                continue;
            };
            if symlink_missing(&src, &fw.join(name)).unwrap_or(false) {
                links += 1;
            }
        }
        // Bluetooth firmware on the modem partition lives in image/qca or
        // as crbt*/crnv* files; hci_qca looks in /lib/firmware/qca and as a
        // fallback in /lib/firmware directly.
        let qca = fw.join("qca");
        let _ = std::fs::create_dir_all(&qca);
        let mut bt_links = 0usize;
        for entry in std::fs::read_dir(Path::new(target).join("image"))
            .into_iter()
            .flatten()
            .filter_map(Result::ok)
        {
            let src = entry.path();
            let Some(name) = src.file_name().and_then(|n| n.to_str()) else {
                continue;
            };
            let low = name.to_ascii_lowercase();
            if low.starts_with("crbt")
                || low.starts_with("crnv")
                || (low.contains("bt") && (low.ends_with(".tlv") || low.ends_with(".bin")))
            {
                if symlink_force(&src, &qca.join(name)).is_ok() {
                    bt_links += 1;
                }
                let _ = symlink_force(&src, &fw.join(name));
            }
        }
        if let Ok(qentries) = std::fs::read_dir(Path::new(target).join("image/qca")) {
            for entry in qentries.filter_map(Result::ok) {
                let src = entry.path();
                let Some(name) = src.file_name() else {
                    continue;
                };
                if symlink_force(&src, &qca.join(name)).is_ok() {
                    bt_links += 1;
                }
                let _ = symlink_force(&src, &fw.join(name));
            }
        }
        links += bt_links;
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
            let low = name.to_ascii_lowercase();
            if !(low.starts_with("crbtfw") || low.starts_with("crnv")) {
                continue;
            }
            if symlink_missing(&src, &qca.join(name)).unwrap_or(false) {
                links += 1;
            }
            let _ = symlink_missing(&src, &Path::new("/lib/firmware").join(name));
        }
    }
    Ok(links)
}

/// Firmware tree aliases the QRTR/modem helpers expect (legacy wifi-up.sh).
fn firmware_tree_links() -> usize {
    let mut n = 0;
    let pairs = [
        ("/modem/image", "/lib/firmware/image"),
        ("/modem/image/modem_pr", "/lib/firmware/modem_pr"),
    ];
    for (src, dst) in pairs {
        if Path::new(src).exists() {
            if symlink_force(Path::new(src), Path::new(dst)).is_ok() {
                n += 1;
            }
        }
    }
    n
}

fn modem_online() -> bool {
    for i in 0..8 {
        let base = format!("/sys/bus/msm_subsys/devices/subsys{i}");
        let name = std::fs::read_to_string(format!("{base}/name")).unwrap_or_default();
        let state = std::fs::read_to_string(format!("{base}/state")).unwrap_or_default();
        if name.trim() == "modem" && state.trim() == "ONLINE" {
            return true;
        }
    }
    false
}

/// Boot ADSP only after the modem/QMI service locator and audio PDR are up.
/// Booting it at 1 s makes ADSP miss the `msm/adsp/audio_pd` indication, so
/// the PDR audio clients (`lpi_pinctrl`, WCD937x, machine driver) never probe
/// and ALSA has no sm6150 sound card. Wait for modem ONLINE (nova-wifid
/// brings it up via WLFW) plus settle time, with a bounded fallback for
/// images without the Wi-Fi service.
fn schedule_adsp_boot() {
    let _ = std::thread::spawn(|| {
        let start = std::time::Instant::now();
        while !modem_online() && start.elapsed() < std::time::Duration::from_secs(16) {
            std::thread::sleep(std::time::Duration::from_millis(250));
        }
        std::thread::sleep(std::time::Duration::from_secs(2));
        let _ = write_attr("/sys/kernel/boot_adsp/boot", "1");
    });
}

/// Keep modem/LPASS failures from triggering a full-system restart (the
/// legacy wifi-up.sh workaround for the CAF 4.14 subsystem_restart driver).
fn subsystem_restart_workaround() -> Vec<Line> {
    let mut out = Vec::new();
    for (path, value, label) in [
        (
            "/sys/module/subsystem_restart/parameters/disable_restart_work",
            "2559172333",
            "subsystem_restart work disabled",
        ),
        (
            "/sys/devices/platform/soc/4080000.qcom,mss/subsys1/restart_level",
            "RELATED",
            "modem restart_level RELATED",
        ),
        (
            "/sys/devices/platform/soc/62400000.qcom,lpass/subsys0/restart_level",
            "RELATED",
            "lpass restart_level RELATED",
        ),
    ] {
        if Path::new(path).exists() {
            match write_attr(path, value) {
                Ok(()) => out.push(line(Status::Ok, format!("{label}: {value}"))),
                Err(e) => out.push(line(Status::Warn, format!("{label}: {e}"))),
            }
        }
    }
    out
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
    if Path::new("/dev/uio0").exists() && std::fs::symlink_metadata("/dev/qcom_rmtfs_uio1").is_err()
    {
        let _ = std::os::unix::fs::symlink("/dev/uio0", "/dev/qcom_rmtfs_uio1");
    }
}

/// Unblocks Bluetooth rfkill switches exposed by the kernel (WCN3990 hci0
/// appears after btattach; writing 0 here covers switches that already exist).
fn unblock_bluetooth_rfkill() -> usize {
    let mut n = 0;
    if let Ok(rd) = std::fs::read_dir("/sys/class/rfkill") {
        for entry in rd.filter_map(Result::ok) {
            let base = entry.path();
            let kind = std::fs::read_to_string(base.join("type")).unwrap_or_default();
            if kind.trim() == "bluetooth"
                && std::fs::symlink_metadata(base.join("soft")).is_ok()
                && write_attr(base.join("soft").to_str().unwrap_or(""), "0").is_ok()
            {
                n += 1;
            }
        }
    }
    n
}

/// Runs the hardware bring-up; every step is best-effort and reported.
pub fn bringup(logger: &Logger, disk: &str) -> Vec<Line> {
    let mut out = Vec::new();
    let _ = std::fs::create_dir_all("/lib/firmware");
    legacy_device_links();

    // Overlay the self-built FFmpeg over the legacy Alpine one so the media
    // players dlopen our musl build; the old files stay underneath and the
    // overlay disappears on reboot.
    if Path::new("/usr/lib/ffmpeg").is_dir() && Path::new("/opt/ffmpeg/lib").is_dir() {
        match nova_mount::mount(
            "/usr/lib/ffmpeg",
            "/opt/ffmpeg/lib",
            "",
            libc::MS_BIND as u64,
            None,
        ) {
            Ok(()) => out.push(line(
                Status::Ok,
                "ffmpeg: bind mount over /opt/ffmpeg/lib",
            )),
            Err(e) => out.push(line(Status::Warn, format!("ffmpeg bind mount: {e}"))),
        }
    }

    match mount_firmware_partition(disk, "modem", "/modem") {
        Ok(n) => out.push(line(
            Status::Ok,
            format!("modem firmware: {n} file(s) linked"),
        )),
        Err(e) => out.push(line(Status::Warn, format!("modem firmware: {e}"))),
    }
    match bluetooth_firmware(disk) {
        Ok(n) => out.push(line(
            Status::Ok,
            format!("bluetooth firmware: {n} file(s) linked"),
        )),
        Err(e) => out.push(line(Status::Warn, format!("bluetooth firmware: {e}"))),
    }
    let fw_aliases = firmware_tree_links();
    if fw_aliases > 0 {
        out.push(line(
            Status::Ok,
            format!("firmware aliases: {fw_aliases} link(s)"),
        ));
    }
    out.extend(subsystem_restart_workaround());
    let rfkill = unblock_bluetooth_rfkill();
    if rfkill > 0 {
        out.push(line(
            Status::Ok,
            format!("bluetooth rfkill unblocked: {rfkill}"),
        ));
    }

    if Path::new("/sys/kernel/boot_cdsp/boot").exists() {
        match write_attr("/sys/kernel/boot_cdsp/boot", "1") {
            Ok(()) => out.push(line(Status::Ok, "cdsp: boot requested".to_string())),
            Err(e) => out.push(line(Status::Warn, format!("cdsp: {e}"))),
        }
    } else {
        out.push(line(Status::Info, "cdsp: no boot node".to_string()));
    }
    if Path::new("/sys/kernel/boot_adsp/boot").exists() {
        out.push(line(
            Status::Info,
            "adsp: deferred until modem/services ready".to_string(),
        ));
        schedule_adsp_boot();
    } else {
        out.push(line(Status::Info, "adsp: no boot node".to_string()));
    }

    let mut gov = 0;
    for cpu in 0..8 {
        let p = format!("/sys/devices/system/cpu/cpu{cpu}/cpufreq/scaling_governor");
        if Path::new(&p).exists() && write_attr(&p, "schedutil").is_ok() {
            gov += 1;
        }
    }
    out.push(line(
        Status::Ok,
        format!("cpu governor schedutil: {gov} cpu"),
    ));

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
