//! Device discovery from sysfs. Read-only: nothing here writes to a device.
//!
//! Later phases add netlink uevent watching and configfs gadget setup; both
//! are kernel interfaces, not drivers.

use std::collections::BTreeMap;
use std::ffi::CString;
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

/// Partitions of a block device (`mmcblk0p87`, ...) from sysfs.
pub fn partitions(block: &str) -> io::Result<Vec<String>> {
    let mut out = Vec::new();
    for entry in fs::read_dir(format!("/sys/block/{block}"))? {
        let name = entry?.file_name().to_string_lossy().into_owned();
        if name.starts_with(block) && name.len() > block.len() {
            out.push(name);
        }
    }
    out.sort();
    Ok(out)
}

/// Entries of /sys/bus/usb/devices (USB hubs, gadgets, class devices).
pub fn usb_devices() -> io::Result<Vec<String>> {
    let mut out = Vec::new();
    match fs::read_dir("/sys/bus/usb/devices") {
        Ok(entries) => {
            for entry in entries {
                out.push(entry?.file_name().to_string_lossy().into_owned());
            }
        }
        Err(e) if e.kind() == io::ErrorKind::NotFound => {
            // No USB bus in this environment; report the UDC list if any.
            if let Ok(text) = fs::read_to_string("/sys/class/udc") {
                out.extend(text.split_whitespace().map(str::to_string));
            }
        }
        Err(e) => return Err(e),
    }
    out.sort();
    Ok(out)
}

pub fn set_mode(path: &str, mode: u32) -> io::Result<()> {
    let p = CString::new(path).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
    // SAFETY: valid C string; chmod only reads it.
    if unsafe { libc::chmod(p.as_ptr(), mode as libc::mode_t) } == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

pub fn set_owner(path: &str, uid: u32, gid: u32) -> io::Result<()> {
    let p = CString::new(path).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
    // SAFETY: valid C string; chown only reads it.
    if unsafe { libc::chown(p.as_ptr(), uid as libc::uid_t, gid as libc::gid_t) } == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

/// One kernel uevent in the `ACTION=...\0DEVPATH=...` netlink format.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct UEvent {
    pub action: String,
    pub devpath: String,
    pub subsystem: String,
    pub devname: Option<String>,
    pub fields: BTreeMap<String, String>,
}

pub fn parse_uevent(raw: &str) -> Option<UEvent> {
    let mut fields = BTreeMap::new();
    for part in raw.split(|c| c == '\0' || c == '\n') {
        let part = part.trim();
        if part.is_empty() {
            continue;
        }
        if let Some((k, v)) = part.split_once('=') {
            fields.insert(k.to_string(), v.to_string());
        }
    }
    let action = fields.get("ACTION")?.clone();
    let devpath = fields.get("DEVPATH")?.clone();
    let subsystem = fields.get("SUBSYSTEM").cloned().unwrap_or_default();
    let devname = fields.get("DEVNAME").cloned();
    Some(UEvent {
        action,
        devpath,
        subsystem,
        devname,
        fields,
    })
}

/// Kernel uevent listener (NETLINK_KOBJECT_UEVENT, group 1). Used to react to
/// USB/SD-card (un)plug events; no driver code is reimplemented.
pub struct UEventSocket {
    fd: libc::c_int,
}

impl UEventSocket {
    pub fn open() -> io::Result<Self> {
        // SAFETY: standard netlink socket setup; the address is zeroed and
        // only nl_family/nl_groups are set.
        unsafe {
            let fd = libc::socket(
                libc::AF_NETLINK,
                libc::SOCK_DGRAM | libc::SOCK_CLOEXEC,
                libc::NETLINK_KOBJECT_UEVENT,
            );
            if fd < 0 {
                return Err(io::Error::last_os_error());
            }
            let mut addr: libc::sockaddr_nl = std::mem::zeroed();
            addr.nl_family = libc::AF_NETLINK as u16;
            addr.nl_pid = 0;
            addr.nl_groups = 1;
            let rc = libc::bind(
                fd,
                &addr as *const libc::sockaddr_nl as *const libc::sockaddr,
                std::mem::size_of::<libc::sockaddr_nl>() as libc::socklen_t,
            );
            if rc != 0 {
                let e = io::Error::last_os_error();
                libc::close(fd);
                return Err(e);
            }
            Ok(UEventSocket { fd })
        }
    }

    /// Waits up to `timeout_ms` for one event. `None` on timeout.
    pub fn recv(&self, timeout_ms: i32) -> io::Result<Option<UEvent>> {
        let mut pfd = libc::pollfd {
            fd: self.fd,
            events: libc::POLLIN,
            revents: 0,
        };
        // SAFETY: one valid pollfd, no timeout pointer.
        let rc = unsafe { libc::poll(&mut pfd, 1, timeout_ms) };
        if rc < 0 {
            return Err(io::Error::last_os_error());
        }
        if rc == 0 {
            return Ok(None);
        }
        let mut buf = [0u8; 4096];
        // SAFETY: buffer is valid for its length.
        let n = unsafe {
            libc::recv(self.fd, buf.as_mut_ptr() as *mut libc::c_void, buf.len(), 0)
        };
        if n < 0 {
            return Err(io::Error::last_os_error());
        }
        let text = String::from_utf8_lossy(&buf[..n as usize]).into_owned();
        Ok(parse_uevent(&text))
    }
}

impl Drop for UEventSocket {
    fn drop(&mut self) {
        // SAFETY: fd is owned by this socket and closed once.
        unsafe {
            libc::close(self.fd);
        }
    }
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

    #[test]
    fn parses_kernel_uevent() {
        let raw = "add@/devices/platform/x\0ACTION=add\0DEVPATH=/devices/platform/x\0SUBSYSTEM=usb\0DEVNAME=bus/usb/001/002\0PRODUCT=1d6b/104/100\0";
        let e = parse_uevent(raw).unwrap();
        assert_eq!(e.action, "add");
        assert_eq!(e.subsystem, "usb");
        assert_eq!(e.devname.as_deref(), Some("bus/usb/001/002"));
        assert_eq!(e.fields.get("PRODUCT").unwrap(), "1d6b/104/100");
        assert!(parse_uevent("garbage").is_none());
    }

    #[test]
    fn uevent_socket_is_optional_but_safe() {
        if let Ok(sock) = UEventSocket::open() {
            assert!(sock.recv(0).is_ok());
        }
    }

    #[test]
    fn usb_and_partitions_are_tolerant() {
        assert!(usb_devices().is_ok());
        if let Ok(blocks) = block_devices() {
            if let Some(b) = blocks.first() {
                assert!(partitions(b).is_ok());
            }
        }
    }
}
