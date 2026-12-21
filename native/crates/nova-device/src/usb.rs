//! USB gadget modes for the native userspace (configfs, kernel interfaces
//! only). Mirrors the legacy `usb-mode` contract without any Alpine tooling:
//!
//! - `charge`: no data functions, UDC unbound (PC sees a charger);
//! - `tether`: RNDIS network + ACM serial console (default at boot);
//! - `debug`:  same gadget, gated by `/opt/state/usb_debug_trusted`.
//!
//! MTP/PTP need FunctionFS plus a responder and are a later milestone.
//! Nothing here implements a USB driver: it writes configfs attributes and
//! binds the existing UDC.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};

pub const GADGET_DIR: &str = "/sys/kernel/config/usb_gadget/g1";
pub const MODE_FILE: &str = "/opt/state/usb_mode";
pub const DEBUG_TRUST_FILE: &str = "/opt/state/usb_debug_trusted";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum UsbMode {
    Charge,
    Tether,
    Debug,
}

impl UsbMode {
    pub fn parse(s: &str) -> Option<Self> {
        match s {
            "charge" => Some(Self::Charge),
            "tether" => Some(Self::Tether),
            "debug" => Some(Self::Debug),
            _ => None,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            Self::Charge => "charge",
            Self::Tether => "tether",
            Self::Debug => "debug",
        }
    }

    /// Gadget functions for this mode, in bind order.
    pub fn functions(self) -> &'static [&'static str] {
        match self {
            Self::Charge => &[],
            Self::Tether | Self::Debug => &["rndis.usb0", "acm.usb0"],
        }
    }

    pub fn product(self) -> &'static str {
        match self {
            Self::Charge => "NovaLinux charger",
            Self::Tether => "NovaLinux native",
            Self::Debug => "NovaLinux USB debugging",
        }
    }

    pub fn vid_pid(self) -> (&'static str, &'static str) {
        match self {
            Self::Charge => ("0x1d6b", "0x0104"),
            Self::Tether => ("0x1d6b", "0x0104"),
            Self::Debug => ("0x18d1", "0x4ee7"),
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

fn teardown(path: &Path) {
    let _ = fs::write(path.join("UDC"), "");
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

/// Applies a USB mode now. `at_boot` mirrors the legacy rule: an untrusted
/// saved debug mode falls back to charge-only instead of erroring.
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
    let g = PathBuf::from(GADGET_DIR);
    teardown(&g);
    if mode == UsbMode::Charge {
        save_mode(mode);
        return Ok(mode);
    }
    fs::create_dir_all(&g)?;
    let (vid, pid) = mode.vid_pid();
    put_num(&g.join("idVendor"), vid)?;
    put_num(&g.join("idProduct"), pid)?;
    put_num(&g.join("bcdDevice"), "0x0100")?;
    put_num(&g.join("bcdUSB"), "0x0200")?;
    let s = g.join("strings/0x409");
    fs::create_dir_all(&s)?;
    put(&s.join("serialnumber"), "NovaLinux-native")?;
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
        let link = c.join(func);
        if !link.exists() {
            std::os::unix::fs::symlink(&f, &link)?;
        }
    }
    match udc() {
        Some(name) => put_num(&g.join("UDC"), &name)?,
        None => {
            return Err(io::Error::new(
                io::ErrorKind::NotFound,
                "no UDC available",
            ))
        }
    }
    save_mode(mode);
    Ok(mode)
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
        for m in [UsbMode::Charge, UsbMode::Tether, UsbMode::Debug] {
            assert_eq!(UsbMode::parse(m.as_str()), Some(m));
        }
        assert_eq!(UsbMode::parse("mtp"), None);
        assert!(UsbMode::Charge.functions().is_empty());
        assert_eq!(UsbMode::Tether.functions(), &["rndis.usb0", "acm.usb0"]);
        assert_eq!(UsbMode::Debug.functions(), UsbMode::Tether.functions());
        assert_ne!(UsbMode::Debug.product(), UsbMode::Tether.product());
    }

    #[test]
    fn cable_probe_never_panics() {
        let _ = cable_present();
    }
}
