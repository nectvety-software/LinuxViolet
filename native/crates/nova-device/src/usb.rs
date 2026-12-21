//! USB gadget modes for the native userspace (configfs, kernel interfaces
//! only). Mirrors the legacy `usb-mode` contract without any Alpine tooling:
//!
//! - `charge`: no data functions, UDC unbound (PC sees a charger);
//! - `tether`: RNDIS network + ACM serial console (default at boot);
//! - `debug`:  same gadget, gated by `/opt/state/usb_debug_trusted`;
//! - `mtp`:    MTP over FunctionFS with `mtp-responder --root /opt/storage`;
//! - `ptp`:    PTP variant of the same purpose-built responder.
//!
//! Nothing here implements a USB driver: it writes configfs attributes,
//! mounts FunctionFS and binds the existing UDC.  The MTP responder is the
//! Rust `nova-mtp` binary (native/crates/nova-storage/src/bin/nova-mtp.rs).

use std::fs;
use std::fs::OpenOptions;
use std::io;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::thread;
use std::time::{Duration, Instant};

pub const GADGET_DIR: &str = "/sys/kernel/config/usb_gadget/g1";
pub const MODE_FILE: &str = "/opt/state/usb_mode";
pub const DEBUG_TRUST_FILE: &str = "/opt/state/usb_debug_trusted";
pub const FFS_DIR: &str = "/dev/ffs-mtp";
pub const MTP_READY_FILE: &str = "/tmp/mtp-ready";
pub const MTP_PID_FILE: &str = "/run/mtp-responder.pid";
pub const MTP_STORAGE_ROOT: &str = "/opt/storage";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum UsbMode {
    Charge,
    Tether,
    Debug,
    Mtp,
    Ptp,
}

impl UsbMode {
    pub fn parse(s: &str) -> Option<Self> {
        match s {
            "charge" => Some(Self::Charge),
            "tether" => Some(Self::Tether),
            "debug" => Some(Self::Debug),
            "mtp" => Some(Self::Mtp),
            "ptp" => Some(Self::Ptp),
            _ => None,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            Self::Charge => "charge",
            Self::Tether => "tether",
            Self::Debug => "debug",
            Self::Mtp => "mtp",
            Self::Ptp => "ptp",
        }
    }

    /// Gadget functions for this mode, in bind order.
    pub fn functions(self) -> &'static [&'static str] {
        match self {
            Self::Charge => &[],
            Self::Tether | Self::Debug => &["rndis.usb0", "acm.usb0"],
            Self::Mtp | Self::Ptp => &["ffs.mtp"],
        }
    }

    /// True for the FunctionFS-backed MTP/PTP modes.
    pub fn is_ffs(self) -> bool {
        matches!(self, Self::Mtp | Self::Ptp)
    }

    pub fn product(self) -> &'static str {
        match self {
            Self::Charge => "NovaLinux charger",
            Self::Tether => "NovaLinux native",
            Self::Debug => "NovaLinux USB debugging",
            Self::Mtp => "NovaLinux MTP",
            Self::Ptp => "NovaLinux PTP",
        }
    }

    pub fn vid_pid(self) -> (&'static str, &'static str) {
        match self {
            Self::Charge => ("0x1d6b", "0x0104"),
            // Legacy usb-mode maps trusted `debug` to the same RNDIS+ACM
            // gadget as tether. Keep its Linux Foundation VID/PID; using an
            // Android ADB VID/PID here makes Windows bind the ADB driver and
            // hide the RNDIS/ACM interfaces.
            Self::Tether | Self::Debug => ("0x1d6b", "0x0104"),
            Self::Mtp => ("0x18d1", "0x4ee1"),
            Self::Ptp => ("0x18d1", "0x4ee2"),
        }
    }
}

fn put(path: &Path, value: &str) -> io::Result<()> {
    fs::write(path, value)
}

fn put_num(path: &Path, value: &str) -> io::Result<()> {
    fs::write(path, format!("{value}\n"))
}

fn is_mounted(target: &str) -> bool {
    std::fs::read_to_string("/proc/mounts")
        .map(|text| {
            text.lines()
                .any(|line| line.split_whitespace().nth(1) == Some(target))
        })
        .unwrap_or(false)
}

fn ensure_configfs() -> io::Result<()> {
    if is_mounted("/sys/kernel/config") {
        return Ok(());
    }
    std::fs::create_dir_all("/sys/kernel/config")?;
    // SAFETY: static C string; the kernel copies it.
    let rc = unsafe {
        libc::mount(
            b"none\0".as_ptr() as *const libc::c_char,
            b"/sys/kernel/config\0".as_ptr() as *const libc::c_char,
            b"configfs\0".as_ptr() as *const libc::c_char,
            0,
            std::ptr::null(),
        )
    };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

fn udc() -> Option<String> {
    fs::read_dir("/sys/class/udc")
        .ok()?
        .filter_map(Result::ok)
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .next()
}

/// True when the gadget currently has a UDC bound (used to keep tethering up
/// when `usb-mode boot` runs again after resume).
pub fn gadget_bound() -> bool {
    fs::read_to_string(Path::new(GADGET_DIR).join("UDC"))
        .map(|s| !s.trim().is_empty())
        .unwrap_or(false)
}

fn teardown(path: &Path) {
    // configfs UDC unbind needs a non-empty write; a zero-byte write is a
    // no-op (the legacy bug that left the gadget bound across mode changes).
    let _ = fs::write(path.join("UDC"), "\n");
    if let Ok(configs) = fs::read_dir(path.join("configs")) {
        for cfg in configs.filter_map(Result::ok) {
            if let Ok(links) = fs::read_dir(cfg.path()) {
                for link in links.filter_map(Result::ok) {
                    let _ = fs::remove_file(link.path());
                }
            }
            let _ = fs::remove_dir_all(cfg.path().join("strings/0x409"));
            let _ = fs::remove_dir(cfg.path());
        }
    }
    if let Ok(funcs) = fs::read_dir(path.join("functions")) {
        for f in funcs.filter_map(Result::ok) {
            let _ = fs::remove_dir(f.path());
        }
    }
    let _ = fs::remove_dir_all(path.join("strings/0x409"));
    let _ = fs::remove_dir(path);
}

fn pids_by_comm(comm: &str) -> Vec<i32> {
    let mut out = Vec::new();
    if let Ok(rd) = fs::read_dir("/proc") {
        for e in rd.filter_map(Result::ok) {
            let name = e.file_name();
            let Some(pid) = name.to_str().and_then(|s| s.parse::<i32>().ok()) else {
                continue;
            };
            if pid == std::process::id() as i32 {
                continue;
            }
            if let Ok(c) = fs::read_to_string(format!("/proc/{pid}/comm")) {
                if c.trim() == comm {
                    out.push(pid);
                }
            }
        }
    }
    out
}

fn signal_pid(pid: i32, sig: i32) {
    // SAFETY: kill(2) on a pid read from /proc or the responder pidfile.
    unsafe {
        libc::kill(pid, sig);
    }
}

/// Stops any previous mtp-responder and detaches the FunctionFS mount.
fn stop_mtp() {
    // Also clean up a legacy C mtp-responder if an older image left one.
    let mut pids = Vec::new();
    if let Ok(text) = fs::read_to_string(MTP_PID_FILE) {
        if let Ok(pid) = text.trim().parse::<i32>() {
            pids.push(pid);
        }
    }
    for comm in ["nova-mtp", "mtp-responder"] {
        for pid in pids_by_comm(comm) {
            if !pids.contains(&pid) {
                pids.push(pid);
            }
        }
    }
    for pid in &pids {
        signal_pid(*pid, libc::SIGTERM);
    }
    if !pids.is_empty() {
        // Give the responder a moment to close ep0; zombies may linger until
        // PID 1 reaps them, so do not wait for ESRCH.
        thread::sleep(Duration::from_millis(80));
    }
    if is_mounted(FFS_DIR) {
        // SAFETY: static C string; MNT_DETACH makes cleanup safe even if an
        // endpoint fd is still closing.
        unsafe {
            libc::umount2(
                b"/dev/ffs-mtp\0".as_ptr() as *const libc::c_char,
                libc::MNT_DETACH,
            );
        }
    }
    let _ = fs::remove_file(MTP_READY_FILE);
    let _ = fs::remove_file(MTP_PID_FILE);
}

fn prepare_storage() -> io::Result<()> {
    if !Path::new("/opt").is_dir() {
        return Err(io::Error::new(
            io::ErrorKind::NotFound,
            "userdata /opt is not mounted",
        ));
    }
    for dir in [
        "/opt/storage/Documents",
        "/opt/storage/Downloads",
        "/opt/storage/Videos",
        "/opt/state/DCIM",
        "/opt/music",
    ] {
        fs::create_dir_all(dir)?;
    }
    let music_link = Path::new("/opt/storage/Music");
    if fs::symlink_metadata(music_link).is_err() {
        let _ = std::os::unix::fs::symlink("/opt/music", music_link);
    }
    let pictures_link = Path::new("/opt/storage/Pictures");
    if fs::symlink_metadata(pictures_link).is_err() {
        let _ = std::os::unix::fs::symlink("/opt/state/DCIM", pictures_link);
    }
    Ok(())
}

fn mount_functionfs() -> io::Result<()> {
    fs::create_dir_all(FFS_DIR)?;
    if is_mounted(FFS_DIR) {
        return Ok(());
    }
    // SAFETY: all strings are static NUL-terminated buffers.
    let rc = unsafe {
        libc::mount(
            b"mtp\0".as_ptr() as *const libc::c_char,
            b"/dev/ffs-mtp\0".as_ptr() as *const libc::c_char,
            b"functionfs\0".as_ptr() as *const libc::c_char,
            0,
            std::ptr::null(),
        )
    };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

fn log_stdio() -> (Stdio, Stdio) {
    let file = OpenOptions::new()
        .create(true)
        .append(true)
        .open("/tmp/mtp.log");
    match file {
        Ok(f) => match f.try_clone() {
            Ok(f2) => (Stdio::from(f), Stdio::from(f2)),
            Err(_) => (Stdio::null(), Stdio::null()),
        },
        Err(_) => (Stdio::null(), Stdio::null()),
    }
}

fn start_responder() -> io::Result<()> {
    let _ = fs::remove_file(MTP_READY_FILE);
    let (out, err) = log_stdio();
    let mut child = Command::new("/usr/bin/nova-mtp")
        .args(["--ffs", FFS_DIR, "--root", MTP_STORAGE_ROOT])
        .stdin(Stdio::null())
        .stdout(out)
        .stderr(err)
        .spawn()?;
    if let Some(parent) = Path::new(MTP_PID_FILE).parent() {
        let _ = fs::create_dir_all(parent);
    }
    let _ = fs::write(MTP_PID_FILE, format!("{}\n", child.id()));
    let deadline = Instant::now() + Duration::from_secs(5);
    while Instant::now() < deadline {
        if Path::new(MTP_READY_FILE).exists() {
            drop(child);
            return Ok(());
        }
        if let Ok(Some(status)) = child.try_wait() {
            return Err(io::Error::new(
                io::ErrorKind::Other,
                format!("mtp-responder exited before ready: {status}"),
            ));
        }
        thread::sleep(Duration::from_millis(100));
    }
    let _ = child.kill();
    let _ = child.wait();
    Err(io::Error::new(
        io::ErrorKind::TimedOut,
        "mtp-responder did not become ready",
    ))
}

fn apply_gadget(g: &Path, mode: UsbMode) -> io::Result<()> {
    fs::create_dir_all(g)?;
    let (vid, pid) = mode.vid_pid();
    put_num(&g.join("idVendor"), vid)?;
    put_num(&g.join("idProduct"), pid)?;
    put_num(&g.join("bcdDevice"), "0x0100")?;
    put_num(&g.join("bcdUSB"), "0x0200")?;
    let s = g.join("strings/0x409");
    fs::create_dir_all(&s)?;
    put(&s.join("serialnumber"), "NovaLinux-violet")?;
    put(&s.join("manufacturer"), "NovaLinux")?;
    put(&s.join("product"), mode.product())?;
    let c = g.join("configs/c.1");
    fs::create_dir_all(&c)?;
    let cs = c.join("strings/0x409");
    fs::create_dir_all(&cs)?;
    put(&cs.join("configuration"), "NovaLinux")?;
    put_num(&c.join("MaxPower"), "250")?;
    for func in mode.functions() {
        let f = g.join("functions").join(func);
        fs::create_dir_all(&f)?;
        if mode.is_ffs() {
            prepare_storage()?;
            mount_functionfs()?;
            start_responder()?;
        }
        let link = c.join(func);
        if fs::symlink_metadata(&link).is_err() {
            std::os::unix::fs::symlink(&f, &link)?;
        }
    }
    match udc() {
        Some(name) => put_num(&g.join("UDC"), &name)?,
        None => return Err(io::Error::new(io::ErrorKind::NotFound, "no UDC available")),
    }
    Ok(())
}

/// Applies a USB mode now. `at_boot` mirrors the legacy rule: an untrusted
/// saved debug mode falls back to charge-only instead of erroring, and an
/// already-bound tether gadget is left untouched.
pub fn apply(mode: UsbMode, at_boot: bool) -> io::Result<UsbMode> {
    let mode = if mode == UsbMode::Debug && !Path::new(DEBUG_TRUST_FILE).exists() {
        if at_boot {
            UsbMode::Charge
        } else {
            return Err(io::Error::new(
                io::ErrorKind::PermissionDenied,
                "USB debugging not trusted from this PC yet",
            ));
        }
    } else {
        mode
    };

    ensure_configfs()?;
    if at_boot && mode == UsbMode::Tether && gadget_bound() {
        save_mode(mode);
        return Ok(mode);
    }
    let g = PathBuf::from(GADGET_DIR);
    stop_mtp();
    teardown(&g);
    if mode == UsbMode::Charge {
        save_mode(mode);
        return Ok(mode);
    }
    match apply_gadget(&g, mode) {
        Ok(()) => {
            save_mode(mode);
            Ok(mode)
        }
        Err(e) => {
            stop_mtp();
            teardown(&g);
            Err(e)
        }
    }
}

fn save_mode(mode: UsbMode) {
    if Path::new("/opt/state").is_dir() {
        let _ = fs::write(MODE_FILE, format!("{}\n", mode.as_str()));
    }
}

pub fn saved_mode() -> UsbMode {
    fs::read_to_string(MODE_FILE)
        .ok()
        .and_then(|s| UsbMode::parse(s.trim()))
        .unwrap_or(UsbMode::Tether)
}

/// Mode to enable during PID 1 boot: the saved choice on userdata wins over
/// the static config default, matching the legacy `usb-mode boot` call.
pub fn boot_mode(configured: UsbMode) -> UsbMode {
    if Path::new(MODE_FILE).exists() {
        saved_mode()
    } else {
        configured
    }
}

/// True when the port has VBUS (cable plugged into a charger or PC).
pub fn cable_present() -> bool {
    for p in [
        "/sys/class/power_supply/usb/present",
        "/sys/class/power_supply/usb/online",
    ] {
        if let Ok(text) = fs::read_to_string(p) {
            if text.trim() == "1" {
                return true;
            }
        }
    }
    false
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn modes_parse_and_roundtrip() {
        for m in [
            UsbMode::Charge,
            UsbMode::Tether,
            UsbMode::Debug,
            UsbMode::Mtp,
            UsbMode::Ptp,
        ] {
            assert_eq!(UsbMode::parse(m.as_str()), Some(m));
        }
        assert_eq!(UsbMode::parse("bogus"), None);
        assert!(UsbMode::Charge.functions().is_empty());
        assert_eq!(UsbMode::Tether.functions(), &["rndis.usb0", "acm.usb0"]);
        assert_eq!(UsbMode::Debug.functions(), UsbMode::Tether.functions());
        assert_eq!(UsbMode::Debug.vid_pid(), UsbMode::Tether.vid_pid());
        assert_ne!(UsbMode::Debug.product(), UsbMode::Tether.product());
    }

    #[test]
    fn mtp_modes_match_the_legacy_gadget_identity() {
        assert_eq!(UsbMode::Mtp.functions(), &["ffs.mtp"]);
        assert_eq!(UsbMode::Ptp.functions(), &["ffs.mtp"]);
        assert!(UsbMode::Mtp.is_ffs());
        assert!(UsbMode::Ptp.is_ffs());
        assert_eq!(UsbMode::Mtp.vid_pid(), ("0x18d1", "0x4ee1"));
        assert_eq!(UsbMode::Ptp.vid_pid(), ("0x18d1", "0x4ee2"));
        assert_eq!(UsbMode::Mtp.product(), "NovaLinux MTP");
        assert_eq!(UsbMode::Ptp.product(), "NovaLinux PTP");
    }

    #[test]
    fn cable_probe_never_panics() {
        let _ = cable_present();
    }
}
