//! Device discovery from sysfs. Read-only: nothing here writes to a device.
//!
//! Later phases add netlink uevent watching and configfs gadget setup; both
//! are kernel interfaces, not drivers.

use std::fs;
use std::io;
use std::path::Path;

pub fn read_attr(path: impl AsRef<Path>) -> io::Result<String> {
    Ok(fs::read_to_string(path)?.trim().to_string())
}

/// Names under /sys/block (`mmcblk0`, `mmcblk1`, ...).
pub fn block_devices() -> io::Result<Vec<String>> {
    let mut out = Vec::new();
    for entry in fs::read_dir("/sys/block")? {
        let entry = entry?;
        out.push(entry.file_name().to_string_lossy().into_owned());
    }
    out.sort();
    Ok(out)
}

/// Names under /sys/class/net (`lo`, `usb0`, `wlan0`, ...).
pub fn net_devices() -> io::Result<Vec<String>> {
    let mut out = Vec::new();
    for entry in fs::read_dir("/sys/class/net")? {
        let entry = entry?;
        out.push(entry.file_name().to_string_lossy().into_owned());
    }
    out.sort();
    Ok(out)
}

pub fn operstate(ifname: &str) -> io::Result<String> {
    read_attr(format!("/sys/class/net/{ifname}/operstate"))
}

/// Thermal zone temperatures in milli-degrees Celsius.
pub fn thermal_zones() -> io::Result<Vec<(String, i64)>> {
    let mut out = Vec::new();
    let mut zones: Vec<_> = fs::read_dir("/sys/class/thermal")?
        .filter_map(Result::ok)
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| n.starts_with("thermal_zone"))
        .collect();
    zones.sort();
    for z in zones {
        let base = format!("/sys/class/thermal/{z}");
        let temp = read_attr(format!("{base}/temp"))
            .ok()
            .and_then(|t| t.parse::<i64>().ok())
            .unwrap_or(0);
        let kind = read_attr(format!("{base}/type")).unwrap_or_default();
        out.push((kind, temp));
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sysfs_is_readable() {
        // In WSL and on the device both directories exist.
        assert!(block_devices().is_ok());
        let nets = net_devices().unwrap();
        assert!(nets.iter().any(|n| n == "lo"));
        assert!(!operstate("lo").unwrap().is_empty());
        assert!(thermal_zones().is_ok());
    }
}
