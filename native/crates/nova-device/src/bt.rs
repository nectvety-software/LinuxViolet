//! Bluetooth Management API (MGMT) client - no BlueZ.
//!
//! The kernel's Bluetooth stack exposes the MGMT protocol on an
//! `AF_BLUETOOTH`/`BTPROTO_HCI` socket with `HCI_CHANNEL_CONTROL`. This module
//! encodes commands and decodes events for the operations the native
//! userspace needs (controller info, power, discovery, and pairing later).
//!
//! Constants and event layouts were taken from this device's kernel header
//! `include/net/bluetooth/mgmt.h` (Linux 4.14, sm6150).

use std::fs::File;
use std::io;
use std::os::fd::RawFd;

pub const HCI_CHANNEL_CONTROL: u16 = 3;
pub const HCI_DEV_NONE: u16 = 0xffff;
pub const AF_BLUETOOTH: libc::c_int = 31;
pub const BTPROTO_HCI: libc::c_int = 1;

/* Operations (mgmt.h) */
pub const MGMT_OP_READ_VERSION: u16 = 0x0001;
pub const MGMT_OP_READ_INDEX_LIST: u16 = 0x0003;
pub const MGMT_OP_READ_INFO: u16 = 0x0004;
pub const MGMT_OP_SET_POWERED: u16 = 0x0005;
pub const MGMT_OP_SET_LE: u16 = 0x000D;
pub const MGMT_OP_PAIR_DEVICE: u16 = 0x0019;
pub const MGMT_OP_START_DISCOVERY: u16 = 0x0023;
pub const MGMT_OP_STOP_DISCOVERY: u16 = 0x0024;
pub const MGMT_OP_CONFIRM_REPLY: u16 = 0x000C;
pub const MGMT_OP_SET_DISCOVERABLE: u16 = 0x0006;
pub const MGMT_OP_SET_CONNECTABLE: u16 = 0x0007;
pub const MGMT_OP_SET_BONDABLE: u16 = 0x0009;
pub const MGMT_OP_DISCONNECT: u16 = 0x0014;
pub const MGMT_OP_UNPAIR_DEVICE: u16 = 0x001B;

/* Events (mgmt.h) */
pub const MGMT_EV_CMD_COMPLETE: u16 = 0x0001;
pub const MGMT_EV_CMD_STATUS: u16 = 0x0002;
pub const MGMT_EV_CONTROLLER_ERROR: u16 = 0x0003;
pub const MGMT_EV_INDEX_ADDED: u16 = 0x0004;
pub const MGMT_EV_INDEX_REMOVED: u16 = 0x0005;
pub const MGMT_EV_DEVICE_CONNECTED: u16 = 0x000B;
pub const MGMT_EV_DEVICE_DISCONNECTED: u16 = 0x000C;
pub const MGMT_EV_AUTH_FAILED: u16 = 0x0011;
pub const MGMT_EV_USER_CONFIRM_REQUEST: u16 = 0x000F;
pub const MGMT_EV_DEVICE_FOUND: u16 = 0x0012;
pub const MGMT_EV_DEVICE_UNPAIRED: u16 = 0x0016;
pub const MGMT_EV_DEVICE_ADDED: u16 = 0x001A;

/// Magic bitmask for discovery: BR/EDR | LE.
// Kernel DISCOV_TYPE_INTERLEAVED = BIT(BDADDR_BREDR=0) | BIT(BDADDR_LE_PUBLIC=1) |
// BIT(BDADDR_LE_RANDOM=2) = 0x07 (requires HCI_LE_ENABLED via MGMT_OP_SET_LE).
pub const DISCOVERY_BREDR_LE: u8 = 0x07;
pub const MGMT_SETTING_POWERED: u32 = 0x0000_0001;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Event {
    pub opcode: u16,
    pub index: u16,
    pub data: Vec<u8>,
}

pub fn encode_command(opcode: u16, index: u16, params: &[u8]) -> Vec<u8> {
    let mut v = Vec::with_capacity(6 + params.len());
    v.extend_from_slice(&opcode.to_le_bytes());
    v.extend_from_slice(&index.to_le_bytes());
    v.extend_from_slice(&(params.len() as u16).to_le_bytes());
    v.extend_from_slice(params);
    v
}

pub fn parse_event(buf: &[u8]) -> Option<Event> {
    if buf.len() < 6 {
        return None;
    }
    let opcode = u16::from_le_bytes([buf[0], buf[1]]);
    let index = u16::from_le_bytes([buf[2], buf[3]]);
    let len = u16::from_le_bytes([buf[4], buf[5]]) as usize;
    if buf.len() < 6 + len {
        return None;
    }
    Some(Event {
        opcode,
        index,
        data: buf[6..6 + len].to_vec(),
    })
}

fn le16(b: &[u8], o: usize) -> u16 {
    u16::from_le_bytes([b[o], b[o + 1]])
}

fn le32(b: &[u8], o: usize) -> u32 {
    u32::from_le_bytes([b[o], b[o + 1], b[o + 2], b[o + 3]])
}

/// BlueZ-style address string (most significant byte first).
pub fn mac(b: &[u8]) -> String {
    format!(
        "{:02X}:{:02X}:{:02X}:{:02X}:{:02X}:{:02X}",
        b[5], b[4], b[3], b[2], b[1], b[0]
    )
}

/// Parses a `AA:BB:CC:DD:EE:FF` string into little-endian bdaddr bytes.
pub fn parse_mac(s: &str) -> Option<[u8; 6]> {
    let parts: Vec<&str> = s.split(':').collect();
    if parts.len() != 6 {
        return None;
    }
    let mut out = [0u8; 6];
    for (i, p) in parts.iter().enumerate() {
        out[5 - i] = u8::from_str_radix(p, 16).ok()?;
    }
    Some(out)
}

/// Controller indexes from a READ_INDEX_LIST command-complete payload
/// (`opcode u16, status u8, num u16, index[] u16`).
pub fn parse_index_list(data: &[u8]) -> Vec<u16> {
    if data.len() < 5 {
        return Vec::new();
    }
    let num = le16(data, 3) as usize;
    (0..num)
        .filter_map(|i| {
            let o = 5 + i * 2;
            data.get(o..o + 2).map(|b| u16::from_le_bytes([b[0], b[1]]))
        })
        .collect()
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ControllerInfo {
    pub address: String,
    pub version: u8,
    pub manufacturer: u16,
    pub supported_settings: u32,
    pub current_settings: u32,
}

/// READ_INFO / SET_POWERED reply (`opcode, status, bdaddr, version,
/// manufacturer, supported, current, class, name, short_name`).
pub fn parse_read_info(data: &[u8]) -> Option<ControllerInfo> {
    if data.len() < 3 + 6 + 1 + 2 + 4 + 4 {
        return None;
    }
    let rp = &data[3..];
    Some(ControllerInfo {
        address: mac(&rp[0..6]),
        version: rp[6],
        manufacturer: le16(rp, 7),
        supported_settings: le32(rp, 9),
        current_settings: le32(rp, 13),
    })
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DeviceFound {
    pub address: String,
    pub address_type: u8,
    pub rssi: i8,
    pub flags: u32,
}

/// MGMT_EV_DEVICE_FOUND parameters (`mgmt_addr_info, rssi, flags, eir_len`).
pub fn parse_device_found(data: &[u8]) -> Option<DeviceFound> {
    if data.len() < 7 + 1 + 4 + 2 {
        return None;
    }
    Some(DeviceFound {
        address: mac(&data[0..6]),
        address_type: data[6],
        rssi: data[7] as i8,
        flags: le32(data, 8),
    })
}

/// Name from the EIR data carried by MGMT_EV_DEVICE_FOUND.
pub fn parse_eir_name(eir: &[u8]) -> Option<String> {
    let mut i = 0usize;
    while i + 2 <= eir.len() {
        let len = eir[i] as usize;
        if len == 0 || i + 1 + len > eir.len() {
            break;
        }
        let kind = eir[i + 1];
        if kind == 0x09 || kind == 0x08 {
            let raw = &eir[i + 2..i + 1 + len];
            let s = String::from_utf8_lossy(raw)
                .trim_end_matches('\0')
                .to_string();
            if !s.is_empty() {
                return Some(s);
            }
        }
        i += 1 + len;
    }
    None
}

/// Device entry name from MGMT_EV_DEVICE_FOUND (address + optional EIR).
pub fn parse_device_found_named(data: &[u8]) -> Option<(String, Option<String>)> {
    let d = parse_device_found(data)?;
    let name = if data.len() >= 14 {
        let eir_len = le16(data, 12) as usize;
        data.get(14..14 + eir_len).and_then(parse_eir_name)
    } else {
        None
    };
    Some((d.address, name))
}

/// MGMT_EV_USER_CONFIRM_REQUEST (`addr, confirm_hint, value`).
pub fn parse_user_confirm(data: &[u8]) -> Option<(String, u8, u32)> {
    if data.len() < 7 + 1 + 4 {
        return None;
    }
    Some((mac(&data[0..6]), data[7], le32(data, 8)))
}

#[repr(C)]
struct SockaddrHci {
    hci_family: u16,
    hci_dev: u16,
    hci_channel: u16,
}

/// MGMT socket client.
pub struct Mgmt {
    _file: File,
    fd: RawFd,
}

impl Mgmt {
    pub fn open() -> io::Result<Self> {
        // SAFETY: standard socket setup; sockaddr_hci is a fixed POD struct.
        unsafe {
            let fd = libc::socket(
                AF_BLUETOOTH,
                libc::SOCK_RAW | libc::SOCK_CLOEXEC,
                BTPROTO_HCI,
            );
            if fd < 0 {
                return Err(io::Error::last_os_error());
            }
            let addr = SockaddrHci {
                hci_family: AF_BLUETOOTH as u16,
                hci_dev: HCI_DEV_NONE,
                hci_channel: HCI_CHANNEL_CONTROL,
            };
            if libc::bind(
                fd,
                &addr as *const SockaddrHci as *const libc::sockaddr,
                std::mem::size_of::<SockaddrHci>() as libc::socklen_t,
            ) != 0
            {
                let e = io::Error::last_os_error();
                libc::close(fd);
                return Err(e);
            }
            use std::os::unix::io::FromRawFd;
            let file = File::from_raw_fd(fd);
            Ok(Mgmt { _file: file, fd })
        }
    }

    pub fn send(&self, opcode: u16, index: u16, params: &[u8]) -> io::Result<()> {
        let msg = encode_command(opcode, index, params);
        // SAFETY: valid buffer, no destination address on a bound socket.
        let n = unsafe { libc::write(self.fd, msg.as_ptr() as *const libc::c_void, msg.len()) };
        if n < 0 {
            Err(io::Error::last_os_error())
        } else {
            Ok(())
        }
    }

    pub fn recv(&self, timeout_ms: i32) -> io::Result<Option<Event>> {
        let mut pfd = libc::pollfd {
            fd: self.fd,
            events: libc::POLLIN,
            revents: 0,
        };
        // SAFETY: one valid pollfd.
        let rc = unsafe { libc::poll(&mut pfd, 1, timeout_ms) };
        if rc < 0 {
            return Err(io::Error::last_os_error());
        }
        if rc == 0 {
            return Ok(None);
        }
        let mut buf = [0u8; 4096];
        // SAFETY: valid buffer.
        let n = unsafe { libc::read(self.fd, buf.as_mut_ptr() as *mut libc::c_void, buf.len()) };
        if n < 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(parse_event(&buf[..n as usize]))
    }

    /// Sends a command and waits for its command-complete/status event.
    pub fn command(&self, opcode: u16, index: u16, params: &[u8]) -> io::Result<Event> {
        self.send(opcode, index, params)?;
        loop {
            match self.recv(3000)? {
                Some(ev)
                    if (ev.opcode == MGMT_EV_CMD_COMPLETE || ev.opcode == MGMT_EV_CMD_STATUS)
                        && ev.data.len() >= 3
                        && le16(&ev.data, 0) == opcode =>
                {
                    if ev.data[2] != 0 {
                        return Err(io::Error::new(
                            io::ErrorKind::Other,
                            format!(
                                "mgmt command 0x{opcode:04x} failed with status 0x{:02x}",
                                ev.data[2]
                            ),
                        ));
                    }
                    return Ok(ev);
                }
                Some(_) => continue,
                None => {
                    return Err(io::Error::new(
                        io::ErrorKind::TimedOut,
                        "mgmt command timed out",
                    ))
                }
            }
        }
    }

    pub fn index_list(&self) -> io::Result<Vec<u16>> {
        // READ_INDEX_LIST is a global MGMT command and must use MGMT_INDEX_NONE
        // (0xffff); index 0 returns CMD_STATUS INVALID_INDEX (0x11).
        let ev = self.command(MGMT_OP_READ_INDEX_LIST, 0xffff, &[])?;
        Ok(parse_index_list(&ev.data))
    }

    pub fn info(&self, index: u16) -> io::Result<ControllerInfo> {
        let ev = self.command(MGMT_OP_READ_INFO, index, &[])?;
        parse_read_info(&ev.data)
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidData, "short READ_INFO reply"))
    }

    pub fn set_powered(&self, index: u16, on: bool) -> io::Result<ControllerInfo> {
        let ev = self.command(MGMT_OP_SET_POWERED, index, &[on as u8])?;
        parse_read_info(&ev.data)
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidData, "short SET_POWERED reply"))
    }

    pub fn set_le(&self, index: u16, on: bool) -> io::Result<()> {
        self.command(MGMT_OP_SET_LE, index, &[on as u8])?;
        Ok(())
    }

    pub fn start_discovery(&self, index: u16) -> io::Result<()> {
        // Set HCI_LE_ENABLED so interleaved BR/EDR+LE discovery (0x07) is accepted
        // by discovery_type_is_valid(); best-effort for controllers without LE.
        let _ = self.set_le(index, true);
        self.command(MGMT_OP_START_DISCOVERY, index, &[DISCOVERY_BREDR_LE])?;
        Ok(())
    }

    pub fn stop_discovery(&self, index: u16) -> io::Result<()> {
        self.command(MGMT_OP_STOP_DISCOVERY, index, &[DISCOVERY_BREDR_LE])?;
        Ok(())
    }

    pub fn confirm(&self, index: u16, addr: &[u8; 6], reply: bool) -> io::Result<()> {
        let mut params = Vec::with_capacity(8);
        params.extend_from_slice(addr);
        params.push(0); // address type: BR/EDR
        params.push(reply as u8);
        self.command(MGMT_OP_CONFIRM_REPLY, index, &params)?;
        Ok(())
    }

    pub fn set_discoverable(&self, index: u16, on: bool) -> io::Result<()> {
        // type=0 (BR/EDR), timeout 0 (until changed), value last in mgmt_cp_set_discoverable?
        // The kernel struct is { u8 val; le16 timeout } in mgmt.h.
        let params = [on as u8, 0, 0];
        self.command(MGMT_OP_SET_DISCOVERABLE, index, &params)?;
        Ok(())
    }

    pub fn set_connectable(&self, index: u16, on: bool) -> io::Result<()> {
        self.command(MGMT_OP_SET_CONNECTABLE, index, &[on as u8])?;
        Ok(())
    }

    pub fn set_bondable(&self, index: u16, on: bool) -> io::Result<()> {
        self.command(MGMT_OP_SET_BONDABLE, index, &[on as u8])?;
        Ok(())
    }

    pub fn disconnect(&self, index: u16, addr: &[u8; 6]) -> io::Result<()> {
        let mut params = Vec::with_capacity(7);
        params.extend_from_slice(addr);
        params.push(0); // BR/EDR
        self.command(MGMT_OP_DISCONNECT, index, &params)?;
        Ok(())
    }

    pub fn pair_device(
        &self,
        index: u16,
        addr: &[u8; 6],
        addr_type: u8,
        io_cap: u8,
    ) -> io::Result<()> {
        let mut params = Vec::with_capacity(8);
        params.extend_from_slice(addr);
        params.push(addr_type);
        params.push(io_cap);
        self.command(MGMT_OP_PAIR_DEVICE, index, &params)?;
        Ok(())
    }

    pub fn unpair_device(&self, index: u16, addr: &[u8; 6]) -> io::Result<()> {
        let mut params = Vec::with_capacity(8);
        params.extend_from_slice(addr);
        params.push(0); // BR/EDR
        params.push(1); // disconnect
        self.command(MGMT_OP_UNPAIR_DEVICE, index, &params)?;
        Ok(())
    }
}

impl Drop for Mgmt {
    fn drop(&mut self) {
        // The File field owns the fd; nothing else to release.
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn command_encoding() {
        let msg = encode_command(MGMT_OP_SET_POWERED, 0, &[1]);
        assert_eq!(msg, vec![0x05, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01]);
        let msg = encode_command(MGMT_OP_READ_INFO, 2, &[]);
        assert_eq!(msg, vec![0x04, 0x00, 0x02, 0x00, 0x00, 0x00]);
    }

    #[test]
    fn event_parsing() {
        let ev = parse_event(&[0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0xaa, 0xbb]).unwrap();
        assert_eq!(ev.opcode, MGMT_EV_CMD_COMPLETE);
        assert_eq!(ev.index, 0);
        assert_eq!(ev.data, vec![0xaa, 0xbb]);
        assert!(parse_event(&[0x01]).is_none());
        assert!(parse_event(&[0x01, 0, 0, 0, 5, 0, 1]).is_none());
    }

    #[test]
    fn real_wcn3990_index_list_and_info() {
        // Captured live from WCN3990 hci0 MGMT command-complete payload
        // (opcode u16, status u8, num u16, index[0] u16).
        let raw = [0x03, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00];
        assert_eq!(parse_index_list(&raw), vec![0]);
        // Captured READ_INFO payload prefix for BD_ADDR 00:02:5B:A6:37:7A.
        let mut info = vec![0x04, 0x00, 0x00, 0x7a, 0x37, 0xa6, 0x5b, 0x02, 0x00, 0x09, 0x1d, 0x00];
        info.extend_from_slice(&0xffffu32.to_le_bytes());
        info.extend_from_slice(&0x81u32.to_le_bytes());
        let ci = parse_read_info(&info).expect("valid READ_INFO");
        assert_eq!(ci.address, "00:02:5B:A6:37:7A");
        assert_eq!(ci.version, 9);
        assert_eq!(ci.manufacturer, 29);
        assert_eq!(ci.supported_settings, 0xffff);
        assert_eq!(ci.current_settings, 0x81);
        assert_eq!(ci.current_settings & MGMT_SETTING_POWERED, MGMT_SETTING_POWERED);
    }

    #[test]
    fn mac_roundtrip() {
        let b = [0xde, 0xad, 0xbe, 0xef, 0x00, 0x01];
        assert_eq!(mac(&b), "01:00:EF:BE:AD:DE");
        assert_eq!(parse_mac("01:00:EF:BE:AD:DE"), Some(b));
        assert_eq!(parse_mac("nope"), None);
    }

    #[test]
    fn index_list_decoding() {
        let data = [0x03, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00];
        assert_eq!(parse_index_list(&data), vec![0, 1]);
        assert!(parse_index_list(&[]).is_empty());
    }

    #[test]
    fn read_info_decoding() {
        let mut data = vec![0x04, 0x00, 0x00];
        data.extend_from_slice(&[0xde, 0xad, 0xbe, 0xef, 0x00, 0x01]);
        data.push(9); // version
        data.extend_from_slice(&15u16.to_le_bytes()); // manufacturer
        data.extend_from_slice(&0x1FFu32.to_le_bytes()); // supported
        data.extend_from_slice(&0x1u32.to_le_bytes()); // current
        let info = parse_read_info(&data).unwrap();
        assert_eq!(info.address, "01:00:EF:BE:AD:DE");
        assert_eq!(info.version, 9);
        assert_eq!(info.manufacturer, 15);
        assert_eq!(info.current_settings & MGMT_SETTING_POWERED, 1);
        assert!(parse_read_info(&data[..8]).is_none());
    }

    #[test]
    fn device_found_decoding() {
        let mut data = vec![0xde, 0xad, 0xbe, 0xef, 0x00, 0x01, 0x01];
        data.push((-42i8) as u8);
        data.extend_from_slice(&3u32.to_le_bytes());
        data.extend_from_slice(&0u16.to_le_bytes());
        let d = parse_device_found(&data).unwrap();
        assert_eq!(d.address, "01:00:EF:BE:AD:DE");
        assert_eq!(d.address_type, 1);
        assert_eq!(d.rssi, -42);
        assert_eq!(d.flags, 3);
    }

    #[test]
    fn eir_name_decoding() {
        // EIR: one 3-byte item (flags) then complete local name "Phone".
        let mut eir = vec![2, 0x01, 0x06];
        eir.push(1 + 5);
        eir.push(0x09);
        eir.extend_from_slice(b"Phone");
        assert_eq!(parse_eir_name(&eir).as_deref(), Some("Phone"));
        assert_eq!(parse_eir_name(&[]), None);
        assert_eq!(parse_eir_name(&[0, 1]), None);
        assert!(parse_eir_name(&[50, 0x09, 0x41]).is_none());

        // MGMT_EV_DEVICE_FOUND layout incl. eir_len and EIR name.
        let mut data = vec![0xde, 0xad, 0xbe, 0xef, 0x00, 0x01, 0x00];
        data.push((-40i8) as u8);
        data.extend_from_slice(&0u32.to_le_bytes());
        let name_eir = {
            let mut v = vec![1 + 3, 0x09];
            v.extend_from_slice(b"Pix");
            v
        };
        data.extend_from_slice(&(name_eir.len() as u16).to_le_bytes());
        data.extend_from_slice(&name_eir);
        let (addr, name) = parse_device_found_named(&data).unwrap();
        assert_eq!(addr, "01:00:EF:BE:AD:DE");
        assert_eq!(name.as_deref(), Some("Pix"));
    }

    #[test]
    fn user_confirm_decoding() {
        let mut data = vec![0xde, 0xad, 0xbe, 0xef, 0x00, 0x01, 0x00];
        data.push(1);
        data.extend_from_slice(&123456u32.to_le_bytes());
        assert_eq!(
            parse_user_confirm(&data),
            Some(("01:00:EF:BE:AD:DE".into(), 1, 123456))
        );
    }
}
