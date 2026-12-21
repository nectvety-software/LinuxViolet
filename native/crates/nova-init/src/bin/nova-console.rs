//! `nova-console` - minimal serial console for the native initramfs.
//!
//! Opens a TTY (default /dev/ttyGS0, the USB ACM gadget) and offers a few
//! rescue commands without needing a shell: inspect status/mounts/logs and
//! power off or reboot. Runs as a normal service under `nova-init`.

use std::fs::OpenOptions;
use std::io::{BufRead, BufReader, Read, Write};

use nova_mount::mountinfo;

fn tail(path: &str, count: usize) -> Vec<String> {
    let text = std::fs::read_to_string(path).unwrap_or_default();
    let lines: Vec<&str> = text.lines().collect();
    let start = lines.len().saturating_sub(count);
    lines[start..].iter().map(|s| s.to_string()).collect()
}

/// The init log moved out of /run (a tmpfs mounted after the logger opened
/// its file would hide it); accept both locations.
fn log_path() -> &'static str {
    for p in ["/var/log/nova-init.log", "/run/nova-init.log"] {
        if std::path::Path::new(p).exists() {
            return p;
        }
    }
    "/var/log/nova-init.log"
}

fn gpu(out: &mut impl Write) {
    let _ = writeln!(out, "=== gpu (kgsl) ===");
    for (label, path) in [
        ("model", "/sys/class/kgsl/kgsl-3d0/gpu_model"),
        ("busy", "/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage"),
        ("freq", "/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq"),
        ("max", "/sys/class/kgsl/kgsl-3d0/devfreq/max_freq"),
        ("governor", "/sys/class/kgsl/kgsl-3d0/devfreq/governor"),
        ("temp", "/sys/class/kgsl/kgsl-3d0/temp"),
        ("gpubusy", "/sys/class/kgsl/kgsl-3d0/gpubusy"),
    ] {
        let v = std::fs::read_to_string(path).unwrap_or_else(|_| "n/a".into());
        let v: String = v.trim().chars().take(48).collect();
        let _ = writeln!(out, "{label:>9}: {v}");
    }
}

fn bt(
    cmd: Option<&str>,
    arg: Option<&str>,
    out: &mut impl Write,
) {
    use nova_device::bt::{
        parse_device_found, parse_mac, parse_user_confirm, Mgmt, MGMT_EV_DEVICE_FOUND,
        MGMT_EV_USER_CONFIRM_REQUEST, MGMT_SETTING_POWERED,
    };
    let mgmt = match Mgmt::open() {
        Ok(m) => m,
        Err(e) => {
            let _ = writeln!(out, "bt: {e}");
            return;
        }
    };
    let indexes = match mgmt.index_list() {
        Ok(v) => v,
        Err(e) => {
            let _ = writeln!(out, "bt: {e}");
            return;
        }
    };
    let Some(index) = indexes.first().copied() else {
        let _ = writeln!(out, "bt: no controller");
        return;
    };
    match cmd {
        Some("power") => {
            let on = arg == Some("on");
            match mgmt.set_powered(index, on) {
                Ok(i) => {
                    let _ = writeln!(
                        out,
                        "bt powered={}",
                        i.current_settings & MGMT_SETTING_POWERED != 0
                    );
                }
                Err(e) => {
                    let _ = writeln!(out, "bt: {e}");
                }
            }
        }
        Some("scan") => {
            let secs: u64 = arg.and_then(|s| s.parse().ok()).unwrap_or(8);
            if let Err(e) = mgmt.start_discovery(index) {
                let _ = writeln!(out, "bt: {e}");
                return;
            }
            let _ = writeln!(out, "bt scan {secs}s...");
            let deadline = std::time::Instant::now() + std::time::Duration::from_secs(secs);
            while std::time::Instant::now() < deadline {
                match mgmt.recv(500) {
                    Ok(Some(ev)) if ev.opcode == MGMT_EV_DEVICE_FOUND => {
                        if let Some(d) = parse_device_found(&ev.data) {
                            let _ = writeln!(
                                out,
                                "{} rssi={} type={}",
                                d.address, d.rssi, d.address_type
                            );
                        }
                    }
                    Ok(Some(ev)) if ev.opcode == MGMT_EV_USER_CONFIRM_REQUEST => {
                        if let Some((addr, _, value)) = parse_user_confirm(&ev.data) {
                            let _ = writeln!(out, "pair confirm {addr} value={value} -> yes");
                            if let Some(raw) = parse_mac(&addr) {
                                let _ = mgmt.confirm(index, &raw, true);
                            }
                        }
                    }
                    Ok(_) => {}
                    Err(e) => {
                        let _ = writeln!(out, "bt: {e}");
                        break;
                    }
                }
            }
            let _ = mgmt.stop_discovery(index);
        }
        _ => match mgmt.info(index) {
            Ok(i) => {
                let _ = writeln!(
                    out,
                    "bt index={index} addr={} powered={} supported=0x{:x}",
                    i.address,
                    i.current_settings & MGMT_SETTING_POWERED != 0,
                    i.supported_settings
                );
            }
            Err(e) => {
                let _ = writeln!(out, "bt: {e}");
            }
        },
    }
}

fn hw(out: &mut impl Write) {    let _ = writeln!(out, "=== hardware ===");
    for (label, path) in [
        ("display", "/sys/class/drm/card0-DSI-1/status"),
        // Keep the raw gauge value separate from the UI's OCV-corrected SOC.
        // On violet the QG can stay at 2% while pack voltage is near 4.4 V;
        // reporting that lone value as "battery" made a healthy/full pack
        // look like a virtual or dead battery in diagnostics.
        ("battery-gauge", "/sys/class/power_supply/battery/capacity"),
        ("battery-status", "/sys/class/power_supply/battery/status"),
        ("battery-mV", "/sys/class/power_supply/battery/voltage_now"),
        ("battery-uA", "/sys/class/power_supply/battery/current_now"),
        ("battery-uAh", "/sys/class/power_supply/battery/charge_counter"),
        ("battery-full", "/sys/class/power_supply/battery/charge_full"),
        ("charger", "/sys/class/power_supply/usb/online"),
        ("usb-max-uA", "/sys/class/power_supply/usb/current_max"),
        ("usb-mode", "/opt/state/usb_mode"),
        ("wifi", "/sys/class/net/wlan0/operstate"),
        ("bt", "/sys/class/bluetooth/hci0/address"),
        ("gpu", "/sys/class/kgsl/kgsl-3d0/gpu_model"),
        (
            "cpu-gov",
            "/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor",
        ),
        (
            "backlight",
            "/sys/class/backlight/panel0-backlight/brightness",
        ),
    ] {
        let v = std::fs::read_to_string(path).unwrap_or_else(|_| "n/a".into());
        let v = v.trim();
        let v: String = v.chars().take(40).collect();
        let _ = writeln!(out, "{label:>10}: {v}");
    }
    if let Ok(b) = nova_device::battery::read() {
        let _ = writeln!(
            out,
            "{:>10}: {}% (gauge {}%, {} mV, {} uA)",
            "battery",
            nova_device::battery::display_percent(&b),
            b.gauge_pct,
            b.voltage_uv / 1000,
            b.current_ua
        );
    }
    for i in 0..8 {
        let base = format!("/sys/bus/msm_subsys/devices/subsys{i}");
        let name = std::fs::read_to_string(format!("{base}/name")).unwrap_or_default();
        let state = std::fs::read_to_string(format!("{base}/state")).unwrap_or_default();
        if !name.trim().is_empty() {
            let _ = writeln!(out, "{:>10}: {}", name.trim(), state.trim());
        }
    }
}

fn ps(out: &mut impl Write) {
    let mut rows = Vec::new();
    if let Ok(rd) = std::fs::read_dir("/proc") {
        for e in rd.filter_map(Result::ok) {
            let name = e.file_name().to_string_lossy().into_owned();
            let Ok(pid) = name.parse::<u32>() else {
                continue;
            };
            let comm = std::fs::read_to_string(format!("/proc/{pid}/comm"))
                .unwrap_or_default()
                .trim()
                .to_string();
            let state = nova_process::state(pid).unwrap_or('?');
            rows.push((pid, state, comm));
        }
    }
    rows.sort();
    for (pid, state, comm) in rows {
        let _ = writeln!(out, "{pid:>6} {state} {comm}");
    }
}

fn ls(path: &str, out: &mut impl Write) {
    match std::fs::read_dir(path) {
        Ok(rd) => {
            let mut names: Vec<_> = rd
                .filter_map(Result::ok)
                .map(|e| e.file_name().to_string_lossy().into_owned())
                .collect();
            names.sort();
            for n in names {
                let _ = writeln!(out, "{n}");
            }
        }
        Err(e) => {
            let _ = writeln!(out, "{path}: {e}");
        }
    }
}

fn cat(path: &str, max: usize, out: &mut impl Write) {
    match std::fs::read(path) {
        Ok(mut data) => {
            if data.len() > max {
                data.truncate(max);
            }
            for line in String::from_utf8_lossy(&data).lines() {
                let _ = writeln!(out, "{line}");
            }
        }
        Err(e) => {
            let _ = writeln!(out, "{path}: {e}");
        }
    }
}

/// Writes the Android BCB `boot-recovery` command into misc (/dev/mmcblk0p50)
/// so the bootloader enters recovery on the next boot. The existing block is
/// saved to /opt/state/misc-bcb-backup.bin first when /opt is mounted.
fn arm_recovery() -> std::io::Result<()> {
    use std::io::{Read, Seek, SeekFrom, Write};
    let mut f = std::fs::OpenOptions::new()
        .read(true)
        .write(true)
        .open("/dev/mmcblk0p50")?;
    let mut block = [0u8; 2048];
    f.read_exact(&mut block)?;
    let _ = std::fs::create_dir_all("/opt/state");
    let _ = std::fs::write("/opt/state/misc-bcb-backup.bin", block);
    block.fill(0);
    block[..13].copy_from_slice(b"boot-recovery");
    block[64..74].copy_from_slice(b"--recovery");
    f.seek(SeekFrom::Start(0))?;
    f.write_all(&block)?;
    f.sync_all()?;
    // SAFETY: sync flushes filesystem data; the BCB write is already synced.
    unsafe {
        libc::sync();
    }
    Ok(())
}

/// Best effort fastboot entry: Linux reboot with the "bootloader" reason is
/// what Android's `reboot bootloader` uses; Qualcomm ABL usually honours it.
/// Writes an image to the boot or recovery partition and verifies the
/// read-back. Other partitions (especially userdata/misc) are refused.
fn flash_partition(file: &str, name: &str) -> Result<String, String> {
    if !matches!(name, "boot" | "recovery") {
        return Err(format!("chỉ cho phép boot/recovery, không phải {name}"));
    }
    let part = nova_device::find_partition("/dev/mmcblk0", name)
        .map_err(|e| e.to_string())?
        .ok_or_else(|| format!("không thấy phân vùng {name}"))?;
    let dev = part.device("/dev/mmcblk0");
    let data = std::fs::read(file).map_err(|e| format!("{file}: {e}"))?;
    if data.is_empty() {
        return Err("ảnh rỗng".into());
    }
    let capacity = part.sectors() * 512;
    if data.len() as u64 > capacity {
        return Err(format!(
            "ảnh {} B lớn hơn phân vùng {} B",
            data.len(),
            capacity
        ));
    }
    let mut f = std::fs::OpenOptions::new()
        .write(true)
        .open(&dev)
        .map_err(|e| format!("{dev}: {e}"))?;
    f.write_all(&data).map_err(|e| e.to_string())?;
    f.sync_all().map_err(|e| e.to_string())?;
    let mut back = vec![0u8; data.len()];
    let mut rf = std::fs::File::open(&dev).map_err(|e| e.to_string())?;
    rf.read_exact(&mut back).map_err(|e| e.to_string())?;
    if back != data {
        return Err("read-back không khớp".into());
    }
    Ok(format!(
        "đã ghi + verify {} B vào {dev} ({name})",
        data.len()
    ))
}

fn arm_bootloader(out: &mut impl Write) {
    // SAFETY: raw reboot(2) with the documented magic numbers and a static
    // NUL-terminated reason string.
    unsafe {
        libc::sync();
        libc::syscall(
            libc::SYS_reboot,
            libc::LINUX_REBOOT_MAGIC1,
            libc::LINUX_REBOOT_MAGIC2,
            libc::LINUX_REBOOT_CMD_RESTART2,
            b"bootloader\0".as_ptr() as *const libc::c_void,
        );
    }
    let _ = writeln!(
        out,
        "không vào được bootloader: {}",
        std::io::Error::last_os_error()
    );
}

fn uptime_s() -> f64 {
    std::fs::read_to_string("/proc/uptime")
        .ok()
        .and_then(|s| s.split_whitespace().next().and_then(|v| v.parse().ok()))
        .unwrap_or(0.0)
}

fn power(action: libc::c_int, out: &mut impl Write) {
    // SAFETY: sync takes no arguments; reboot(2) is the documented shutdown
    // path for PID 1 or a root process with CAP_SYS_BOOT.
    unsafe {
        libc::sync();
        libc::reboot(action);
    }
    let _ = writeln!(
        out,
        "không thể {}: {}",
        if action == libc::RB_POWER_OFF {
            "tắt máy"
        } else {
            "khởi động lại"
        },
        std::io::Error::last_os_error()
    );
}

fn main() {
    // Dropbear runs the passwd shell as `nova-console -c "<command>"` for
    // non-interactive SSH/scp. Hand that form to /bin/sh so root keeps the
    // same scripting contract as the legacy image; interactive sessions (no
    // arguments) stay on the minimal rescue console below.
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.first().map(String::as_str) == Some("-c") {
        let cmd = args.get(1).map(String::as_str).unwrap_or("");
        let status = std::process::Command::new("/bin/sh")
            .arg("-c")
            .arg(cmd)
            .status();
        let code = match status {
            Ok(s) => s.code().unwrap_or(1),
            Err(e) => {
                eprintln!("nova-console: /bin/sh: {e}");
                1
            }
        };
        std::process::exit(code);
    }
    // With a tty path: write to that tty (the USB ACM console service).
    // Without an argument: use stdin/stdout (SSH session, root's shell).
    let arg = args.first().cloned();
    let (input, mut out): (Box<dyn BufRead>, Box<dyn Write>) = match arg {
        Some(path) => {
            let tty = match OpenOptions::new().read(true).write(true).open(&path) {
                Ok(t) => t,
                Err(e) => {
                    eprintln!("nova-console: {path}: {e}");
                    std::process::exit(1);
                }
            };
            let out = match tty.try_clone() {
                Ok(t) => t,
                Err(e) => {
                    eprintln!("nova-console: {e}");
                    std::process::exit(1);
                }
            };
            (Box::new(BufReader::new(tty)), Box::new(out))
        }
        None => (
            Box::new(BufReader::new(std::io::stdin())),
            Box::new(std::io::stdout()),
        ),
    };
    let _ = writeln!(out, "\nNovaLinux native console");
    let _ = writeln!(out, "gõ 'help' để xem lệnh, 'exit' để thoát");
    let _ = write!(out, "nova> ");
    let _ = out.flush();
    for line in input.lines() {
        let Ok(line) = line else { break };
        let mut it = line.split_whitespace();
        match it.next().unwrap_or("") {
            "" => {}
            "help" => {
                let _ = writeln!(
                    out,
                    "help | status | ps | hw | gpu | mixer list|get|set | bt [info|power on|off|scan [s]] | torch on|off | vibrate [ms] | fm <MHz|status> | oobe [reset] | write <path> <value> | log [n] | mounts | ls [path] | cat <path> [max] | tail <path> [lines] | usbmode [charge|tether|debug|mtp|ptp] | flash <img> <boot|recovery> --yes | recovery | fastboot | poweroff | reboot | exit"
                );
            }
            "status" => {
                let _ = writeln!(
                    out,
                    "pid={} uptime={:.1}s kernel={}",
                    std::process::id(),
                    uptime_s(),
                    std::fs::read_to_string("/proc/sys/kernel/osrelease")
                        .unwrap_or_default()
                        .trim()
                );
                for line in tail(log_path(), 6) {
                    let _ = writeln!(out, "  {line}");
                }
            }
            "ps" => ps(&mut out),
            "hw" => hw(&mut out),
            "gpu" => gpu(&mut out),
            "bt" => bt(it.next().as_deref(), it.next().as_deref(), &mut out),
            "mixer" => match it.next() {
                Some("list") => match nova_device::audio::Mixer::open_default() {
                    Ok(m) => match m.controls() {
                        Ok(cs) => {
                            for c in cs {
                                let _ = writeln!(
                                    out,
                                    "{:<32} type={} count={} range={}..{}",
                                    c.name, c.type_, c.count, c.min, c.max
                                );
                            }
                        }
                        Err(e) => {
                            let _ = writeln!(out, "mixer: {e}");
                        }
                    },
                    Err(e) => {
                        let _ = writeln!(out, "mixer: {e}");
                    }
                },
                Some("get") => {
                    let name = it.next().unwrap_or("");
                    match nova_device::audio::Mixer::open_default().and_then(|m| m.get(name)) {
                        Ok(v) => {
                            let _ = writeln!(out, "{name} = {v:?}");
                        }
                        Err(e) => {
                            let _ = writeln!(out, "mixer: {e}");
                        }
                    }
                }
                Some("set") => {
                    let name = it.next().unwrap_or("");
                    let values: Option<Vec<i32>> = it.next().map(|s| {
                        s.split(',').filter_map(|x| x.trim().parse().ok()).collect()
                    });
                    match values {
                        Some(v) if !name.is_empty() && !v.is_empty() => {
                            match nova_device::audio::Mixer::open_default()
                                .and_then(|m| m.set(name, &v))
                            {
                                Ok(()) => {
                                    let _ = writeln!(out, "set {name} = {v:?}");
                                }
                                Err(e) => {
                                    let _ = writeln!(out, "mixer: {e}");
                                }
                            }
                        }
                        _ => {
                            let _ = writeln!(out, "usage: mixer set <NAME> <VALUE[,VALUE]>");
                        }
                    }
                }
                _ => {
                    let _ = writeln!(out, "usage: mixer list | get <NAME> | set <NAME> <VALUE[,VALUE]>");
                }
            },
            "log" => {
                let n = it.next().and_then(|s| s.parse().ok()).unwrap_or(12);
                for line in tail(log_path(), n) {
                    let _ = writeln!(out, "{line}");
                }
            }
            "ls" => ls(it.next().unwrap_or("/"), &mut out),
            "cat" => match it.next() {
                Some(path) => {
                    let max = it.next().and_then(|s| s.parse().ok()).unwrap_or(4096);
                    cat(path, max, &mut out);
                }
                None => {
                    let _ = writeln!(out, "usage: cat <path> [max]");
                }
            },
            "tail" => match it.next() {
                Some(path) => {
                    let n = it.next().and_then(|s| s.parse().ok()).unwrap_or(40);
                    for l in tail(path, n) {
                        let _ = writeln!(out, "{l}");
                    }
                }
                None => {
                    let _ = writeln!(out, "usage: tail <path> [lines]");
                }
            },
            "mounts" => {
                for m in mountinfo().unwrap_or_default().iter().take(24) {
                    let _ = writeln!(out, "{} {} {}", m.mount_point, m.fs_type, m.source);
                }
            }
            "torch" => match it.next() {
                Some("on") => match nova_device::led::set_torch(true, None) {
                    Ok(p) => {
                        let _ = writeln!(out, "torch on -> {}", p.display());
                    }
                    Err(e) => {
                        let _ = writeln!(out, "torch: {e}");
                    }
                },
                Some("off") => match nova_device::led::set_torch(false, None) {
                    Ok(p) => {
                        let _ = writeln!(out, "torch off -> {}", p.display());
                    }
                    Err(e) => {
                        let _ = writeln!(out, "torch: {e}");
                    }
                },
                _ => {
                    let _ = writeln!(out, "usage: torch on|off");
                }
            },
            "vibrate" => {
                let ms: u32 = it.next().and_then(|s| s.parse().ok()).unwrap_or(120);
                match nova_device::led::vibrate(ms) {
                    Ok(()) => {
                        let _ = writeln!(out, "vibrated {ms} ms");
                    }
                    Err(e) => {
                        let _ = writeln!(out, "vibrate: {e}");
                    }
                }
            }
            "fm" => match it.next() {
                Some("status") => match nova_device::fm::FmRadio::open("/dev/radio0") {
                    Ok(r) => {
                        let _ = writeln!(
                            out,
                            "{} {} kHz signal={:?}",
                            r.card,
                            r.get_khz().unwrap_or(0),
                            r.status().ok()
                        );
                    }
                    Err(e) => {
                        let _ = writeln!(out, "fm: {e}");
                    }
                },
                Some(mhz) => match mhz.parse::<f32>() {
                    Ok(mhz) => match nova_device::fm::FmRadio::open("/dev/radio0") {
                        Ok(r) => match r.set_khz((mhz * 1000.0) as u32) {
                            Ok(()) => {
                                let _ = writeln!(out, "fm tuned {mhz:.1} MHz");
                            }
                            Err(e) => {
                                let _ = writeln!(out, "fm: {e}");
                            }
                        },
                        Err(e) => {
                            let _ = writeln!(out, "fm: {e}");
                        }
                    },
                    Err(_) => {
                        let _ = writeln!(out, "usage: fm <MHz|status>");
                    }
                },
                None => {
                    let _ = writeln!(out, "usage: fm <MHz|status>");
                }
            },
            "poweroff" => {
                power(libc::RB_POWER_OFF, &mut out);
            }
            "reboot" => {
                power(libc::RB_AUTOBOOT, &mut out);
            }
            "recovery" => match arm_recovery() {
                Ok(()) => {
                    let _ = writeln!(out, "BCB boot-recovery đã ghi, đang reboot...");
                    power(libc::RB_AUTOBOOT, &mut out);
                }
                Err(e) => {
                    let _ = writeln!(out, "không ghi được BCB: {e}");
                }
            },
            "flash" => match (it.next(), it.next(), it.next()) {
                (Some(file), Some(part), Some("--yes")) => match flash_partition(&file, &part) {
                    Ok(msg) => {
                        let _ = writeln!(out, "{msg}");
                    }
                    Err(e) => {
                        let _ = writeln!(out, "flash lỗi: {e}");
                    }
                },
                _ => {
                    let _ = writeln!(out, "usage: flash <image> <boot|recovery> --yes");
                }
            },
            "fastboot" => arm_bootloader(&mut out),
            "oobe" => match it.next() {
                Some("reset") => match std::fs::remove_file("/opt/state/oobe_done") {
                    Ok(()) => {
                        let _ = writeln!(out, "đã xoá marker OOBE - reboot để chạy lại");
                    }
                    Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                        let _ = writeln!(out, "OOBE chưa hoàn tất (không có marker)");
                    }
                    Err(e) => {
                        let _ = writeln!(out, "oobe: {e}");
                    }
                },
                _ => {
                    let done = std::path::Path::new("/opt/state/oobe_done").exists();
                    let _ = writeln!(
                        out,
                        "oobe: {} (dùng 'oobe reset' để chạy lại)",
                        if done {
                            "đã hoàn tất"
                        } else {
                            "chưa hoàn tất"
                        }
                    );
                }
            },
            "write" => match (it.next(), it.next()) {
                (Some(path), Some(value))
                    if path.starts_with("/opt/state/")
                        || path.starts_with("/tmp/")
                        || path.starts_with("/run/") =>
                {
                    match std::fs::write(path, format!("{value}\n")) {
                        Ok(()) => {
                            let _ = writeln!(out, "đã ghi {path} = {value}");
                        }
                        Err(e) => {
                            let _ = writeln!(out, "{path}: {e}");
                        }
                    }
                }
                _ => {
                    let _ = writeln!(
                        out,
                        "usage: write </opt/state|/tmp|/run path> <one-word-value>"
                    );
                }
            },
            "usbmode" => match it.next() {
                None => {
                    let cur = nova_device::usb::saved_mode();
                    let _ = writeln!(
                        out,
                        "usb mode: {} (cáp: {})",
                        cur.as_str(),
                        if nova_device::usb::cable_present() {
                            "có"
                        } else {
                            "không"
                        }
                    );
                }
                Some(name) => match nova_device::usb::UsbMode::parse(name) {
                    Some(mode) => {
                        let via_helper = std::process::Command::new("/usr/bin/usb-mode")
                            .arg(mode.as_str())
                            .status();
                        match via_helper {
                            Ok(st) if st.success() => {
                                let _ = writeln!(out, "usb mode: {}", mode.as_str());
                            }
                            Ok(_) => {
                                let _ = writeln!(out, "usb mode lỗi: usb-mode failed");
                            }
                            Err(_) => match nova_device::usb::apply(mode, false) {
                                Ok(m) => {
                                    let _ = writeln!(out, "usb mode: {}", m.as_str());
                                }
                                Err(e) => {
                                    let _ = writeln!(out, "usb mode lỗi: {e}");
                                }
                            },
                        }
                    }
                    None => {
                        let _ = writeln!(out, "usage: usbmode [charge|tether|debug|mtp|ptp]");
                    }
                },
            },
            "exit" | "quit" => break,
            other => {
                let _ = writeln!(out, "không rõ lệnh: {other} (help)");
            }
        }
        let _ = write!(out, "nova> ");
        let _ = out.flush();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tail_keeps_the_last_lines() {
        let path = std::env::temp_dir().join(format!("nova-tail-{}.log", std::process::id()));
        std::fs::write(&path, "a\nb\nc\nd\n").unwrap();
        assert_eq!(tail(path.to_str().unwrap(), 2), vec!["c", "d"]);
        assert_eq!(tail(path.to_str().unwrap(), 10), vec!["a", "b", "c", "d"]);
        assert!(tail("/definitely/not/here", 3).is_empty());
        let _ = std::fs::remove_file(path);
    }
}
