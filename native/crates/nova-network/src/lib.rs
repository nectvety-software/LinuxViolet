//! Network plumbing for the Nova Native userspace.
//!
//! Phase D implements the kernel-facing pieces in Rust: interface state via
//! ioctl, IPv4 address/default route via rtnetlink, and DNS configuration.
//! Wi-Fi association still goes through `wpa_supplicant` (LEGACY_DEPENDENCY)
//! because rewriting the Qualcomm/nl80211 path is its own milestone; DHCP is
//! not implemented here yet.
//!
//! Host tests only exercise pure builders and read-only queries: the tests
//! never change the network of the machine they run on.

use std::ffi::CString;
use std::io;

pub mod dhcp;
pub mod qrtr;
pub mod sntp;
pub mod wpa;

pub use nova_device::{net_devices, operstate};

/// Interface state as one word: `up`, `down`, `unknown`, ...
pub fn link_state(ifname: &str) -> io::Result<String> {
    operstate(ifname)
}

/// Returns the first USB/RNDIS interface, matching the gadget the current
/// init sets up (`usb0` or `rndis0`).
pub fn usb_interface() -> io::Result<Option<String>> {
    Ok(net_devices()?
        .into_iter()
        .find(|n| n.starts_with("usb") || n.starts_with("rndis")))
}

pub fn ifindex(ifname: &str) -> io::Result<u32> {
    let name = CString::new(ifname).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
    // SAFETY: valid C string.
    let index = unsafe { libc::if_nametoindex(name.as_ptr()) };
    if index == 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(index)
    }
}

/// Interface flags from `SIOCGIFFLAGS`.
pub fn link_flags(ifname: &str) -> io::Result<i16> {
    // SAFETY: ephemeral datagram socket used only for the ioctl.
    unsafe {
        let fd = libc::socket(libc::AF_INET, libc::SOCK_DGRAM, 0);
        if fd < 0 {
            return Err(io::Error::last_os_error());
        }
        let mut req: libc::ifreq = std::mem::zeroed();
        let bytes = ifname.as_bytes();
        if bytes.len() >= req.ifr_name.len() {
            libc::close(fd);
            return Err(io::Error::from(io::ErrorKind::InvalidInput));
        }
        for (i, b) in bytes.iter().enumerate() {
            req.ifr_name[i] = *b as libc::c_char;
        }
        let rc = libc::ioctl(fd, libc::SIOCGIFFLAGS as libc::Ioctl, &mut req);
        let err = io::Error::last_os_error();
        libc::close(fd);
        if rc != 0 {
            return Err(err);
        }
        Ok(req.ifr_ifru.ifru_flags)
    }
}

/// Brings an interface up or down with `SIOCSIFFLAGS`.
pub fn set_link(ifname: &str, up: bool) -> io::Result<()> {
    // SAFETY: same pattern as link_flags; the union field is read then
    // written back with one bit changed.
    unsafe {
        let fd = libc::socket(libc::AF_INET, libc::SOCK_DGRAM, 0);
        if fd < 0 {
            return Err(io::Error::last_os_error());
        }
        let mut req: libc::ifreq = std::mem::zeroed();
        let bytes = ifname.as_bytes();
        if bytes.len() >= req.ifr_name.len() {
            libc::close(fd);
            return Err(io::Error::from(io::ErrorKind::InvalidInput));
        }
        for (i, b) in bytes.iter().enumerate() {
            req.ifr_name[i] = *b as libc::c_char;
        }
        if libc::ioctl(fd, libc::SIOCGIFFLAGS as libc::Ioctl, &mut req) != 0 {
            let e = io::Error::last_os_error();
            libc::close(fd);
            return Err(e);
        }
        if up {
            req.ifr_ifru.ifru_flags |= libc::IFF_UP as libc::c_short;
        } else {
            req.ifr_ifru.ifru_flags &= !(libc::IFF_UP as libc::c_short);
        }
        let rc = libc::ioctl(fd, libc::SIOCSIFFLAGS as libc::Ioctl, &req);
        let e = io::Error::last_os_error();
        libc::close(fd);
        if rc != 0 {
            return Err(e);
        }
    }
    Ok(())
}

pub fn parse_ipv4(s: &str) -> Option<[u8; 4]> {
    let mut out = [0u8; 4];
    let mut n = 0;
    for part in s.split('.') {
        if n == 4 {
            return None;
        }
        out[n] = part.parse().ok()?;
        n += 1;
    }
    if n == 4 {
        Some(out)
    } else {
        None
    }
}

/* ---------- rtnetlink message builders (pure, unit-tested) ---------- */

const NLMSG_HDR: usize = 16;
const RTM_NEWADDR: u16 = 20;
const RTM_NEWROUTE: u16 = 24;
const NLM_F_REQUEST: u16 = 1;
const NLM_F_ACK: u16 = 4;
const NLM_F_REPLACE: u16 = 0x100;
const NLM_F_CREATE: u16 = 0x400;

fn push_attr(out: &mut Vec<u8>, kind: u16, data: &[u8]) {
    let len = 4 + data.len();
    out.extend_from_slice(&(len as u16).to_le_bytes());
    out.extend_from_slice(&kind.to_le_bytes());
    out.extend_from_slice(data);
    while out.len() % 4 != 0 {
        out.push(0);
    }
}

fn nl_header(msg_type: u16, flags: u16, seq: u32) -> Vec<u8> {
    let mut out = Vec::with_capacity(64);
    out.extend_from_slice(&0u32.to_le_bytes()); // length patched at the end
    out.extend_from_slice(&msg_type.to_le_bytes());
    out.extend_from_slice(&flags.to_le_bytes());
    out.extend_from_slice(&seq.to_le_bytes());
    out.extend_from_slice(&0u32.to_le_bytes()); // pid: kernel fills
    out
}

fn finish(mut msg: Vec<u8>) -> Vec<u8> {
    let len = msg.len() as u32;
    msg[0..4].copy_from_slice(&len.to_le_bytes());
    msg
}

/// RTM_NEWADDR for `addr/prefix` on `index`.
pub fn build_addr_msg(index: u32, addr: [u8; 4], prefix: u8, seq: u32) -> Vec<u8> {
    let mut m = nl_header(
        RTM_NEWADDR,
        NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_REPLACE,
        seq,
    );
    m.push(libc::AF_INET as u8);
    m.push(prefix);
    m.push(0); // flags
    m.push(0); // scope: universe
    m.extend_from_slice(&index.to_le_bytes());
    push_attr(&mut m, libc::IFA_LOCAL as u16, &addr);
    push_attr(&mut m, libc::IFA_ADDRESS as u16, &addr);
    finish(m)
}

/// RTM_NEWROUTE default route through `gateway` on `index`.
pub fn build_default_route_msg(index: u32, gateway: [u8; 4], seq: u32) -> Vec<u8> {
    let mut m = nl_header(
        RTM_NEWROUTE,
        NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_REPLACE,
        seq,
    );
    m.push(libc::AF_INET as u8);
    m.push(0); // dst_len = default route
    m.push(0); // src_len
    m.push(0); // tos
    m.push(libc::RT_TABLE_MAIN as u8);
    m.push(libc::RTPROT_BOOT as u8);
    m.push(0); // scope universe
    m.push(libc::RTN_UNICAST as u8);
    // struct rtmsg: 8 trường 1 byte rồi tới `unsigned int rtm_flags` (4 byte).
    // Thiếu 4 byte này thì thuộc tính RTA_* lệch 3 byte, kernel trả EINVAL và
    // tuyến mặc định không bao giờ được thêm (Wi-Fi có IP nhưng không ra mạng).
    m.extend_from_slice(&0u32.to_le_bytes()); // rtm_flags
    push_attr(&mut m, libc::RTA_GATEWAY as u16, &gateway);
    push_attr(&mut m, libc::RTA_OIF as u16, &index.to_ne_bytes());
    finish(m)
}

struct RouteSocket {
    fd: libc::c_int,
}

impl RouteSocket {
    fn open() -> io::Result<Self> {
        // SAFETY: standard netlink socket; address zeroed then family set.
        unsafe {
            let fd = libc::socket(
                libc::AF_NETLINK,
                libc::SOCK_RAW | libc::SOCK_CLOEXEC,
                libc::NETLINK_ROUTE,
            );
            if fd < 0 {
                return Err(io::Error::last_os_error());
            }
            let mut addr: libc::sockaddr_nl = std::mem::zeroed();
            addr.nl_family = libc::AF_NETLINK as u16;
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
            Ok(RouteSocket { fd })
        }
    }

    fn request(&self, msg: &[u8]) -> io::Result<()> {
        // SAFETY: valid message buffer; kernel address is zeroed with family.
        unsafe {
            let mut addr: libc::sockaddr_nl = std::mem::zeroed();
            addr.nl_family = libc::AF_NETLINK as u16;
            let sent = libc::sendto(
                self.fd,
                msg.as_ptr() as *const libc::c_void,
                msg.len(),
                0,
                &addr as *const libc::sockaddr_nl as *const libc::sockaddr,
                std::mem::size_of::<libc::sockaddr_nl>() as libc::socklen_t,
            );
            if sent < 0 {
                return Err(io::Error::last_os_error());
            }
            let mut buf = [0u8; 1024];
            let n = libc::recv(self.fd, buf.as_mut_ptr() as *mut libc::c_void, buf.len(), 0);
            if n < (NLMSG_HDR as isize) {
                return Err(io::Error::last_os_error());
            }
            let err = i32::from_le_bytes([buf[16], buf[17], buf[18], buf[19]]);
            if err == 0 {
                Ok(())
            } else {
                Err(io::Error::from_raw_os_error(-err))
            }
        }
    }
}

impl Drop for RouteSocket {
    fn drop(&mut self) {
        // SAFETY: fd owned by this socket.
        unsafe {
            libc::close(self.fd);
        }
    }
}

pub fn add_ipv4(ifname: &str, addr: &str, prefix: u8) -> io::Result<()> {
    let ip = parse_ipv4(addr)
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "bad IPv4 address"))?;
    let index = ifindex(ifname)?;
    let sock = RouteSocket::open()?;
    sock.request(&build_addr_msg(index, ip, prefix, 1))
}

pub fn set_default_route(ifname: &str, gateway: &str) -> io::Result<()> {
    let gw = parse_ipv4(gateway)
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "bad gateway"))?;
    let index = ifindex(ifname)?;
    let sock = RouteSocket::open()?;
    sock.request(&build_default_route_msg(index, gw, 2))
}

/// Writes resolv.conf content. The target path is a parameter so tests never
/// touch the machine's real resolver configuration.
pub fn write_resolv_conf_to(path: impl AsRef<std::path::Path>, servers: &[&str]) -> io::Result<()> {
    let mut text = String::from("# generated by nova-network\n");
    for s in servers {
        if parse_ipv4(s).is_none() {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                format!("bad nameserver: {s}"),
            ));
        }
        text.push_str(&format!("nameserver {s}\n"));
    }
    std::fs::write(path, text)
}

pub fn write_resolv_conf(servers: &[&str]) -> io::Result<()> {
    write_resolv_conf_to("/etc/resolv.conf", servers)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn loopback_exists_and_flags_are_readable() {
        let devs = net_devices().unwrap();
        assert!(devs.iter().any(|d| d == "lo"));
        let flags = link_flags("lo").unwrap();
        assert!(flags & libc::IFF_LOOPBACK as i16 != 0);
        assert_eq!(ifindex("lo").unwrap(), 1);
        assert!(ifindex("definitely-not-an-if").is_err());
    }

    #[test]
    fn ipv4_parsing() {
        assert_eq!(parse_ipv4("192.168.42.1"), Some([192, 168, 42, 1]));
        assert_eq!(parse_ipv4("0.0.0.0"), Some([0, 0, 0, 0]));
        assert_eq!(parse_ipv4("1.2.3"), None);
        assert_eq!(parse_ipv4("1.2.3.4.5"), None);
        assert_eq!(parse_ipv4("1.2.3.999"), None);
    }

    #[test]
    fn addr_message_layout() {
        let m = build_addr_msg(7, [10, 0, 0, 5], 24, 9);
        assert_eq!(
            u32::from_le_bytes([m[0], m[1], m[2], m[3]]) as usize,
            m.len()
        );
        assert_eq!(u16::from_le_bytes([m[4], m[5]]), RTM_NEWADDR);
        assert_eq!(
            u16::from_le_bytes([m[6], m[7]]),
            NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_REPLACE
        );
        assert_eq!(m[NLMSG_HDR], libc::AF_INET as u8);
        assert_eq!(m[NLMSG_HDR + 1], 24);
        assert_eq!(
            u32::from_le_bytes([
                m[NLMSG_HDR + 4],
                m[NLMSG_HDR + 5],
                m[NLMSG_HDR + 6],
                m[NLMSG_HDR + 7]
            ]),
            7
        );
    }

    #[test]
    fn route_message_layout() {
        let m = build_default_route_msg(7, [192, 168, 42, 2], 3);
        assert_eq!(
            u32::from_le_bytes([m[0], m[1], m[2], m[3]]) as usize,
            m.len()
        );
        assert_eq!(u16::from_le_bytes([m[4], m[5]]), RTM_NEWROUTE);
        assert_eq!(m[NLMSG_HDR], libc::AF_INET as u8);
        assert_eq!(m[NLMSG_HDR + 1], 0); // default route
        assert_eq!(m[NLMSG_HDR + 4], libc::RT_TABLE_MAIN as u8);
        assert_eq!(m[NLMSG_HDR + 7], libc::RTN_UNICAST as u8);
        // struct rtmsg dài 12 byte (8 trường 1 byte + rtm_flags 4 byte):
        // 4 byte cờ phải bằng 0 rồi mới tới thuộc tính đầu tiên.
        let attr = NLMSG_HDR + 12;
        assert_eq!(&m[NLMSG_HDR + 8..attr], &[0, 0, 0, 0]);
        let rta_len = u16::from_le_bytes([m[attr], m[attr + 1]]) as usize;
        let rta_type = u16::from_le_bytes([m[attr + 2], m[attr + 3]]);
        assert_eq!(rta_len, 8);
        assert_eq!(rta_type, libc::RTA_GATEWAY as u16);
        assert_eq!(&m[attr + 4..attr + 8], &[192, 168, 42, 2]);
        let attr2 = attr + 8;
        assert_eq!(u16::from_le_bytes([m[attr2 + 2], m[attr2 + 3]]), libc::RTA_OIF as u16);
        assert_eq!(
            u32::from_ne_bytes([m[attr2 + 4], m[attr2 + 5], m[attr2 + 6], m[attr2 + 7]]),
            7
        );
        assert_eq!(m.len(), attr2 + 8);
    }

    #[test]
    fn resolv_conf_is_validated() {
        let path = std::env::temp_dir().join(format!(
            "nova-resolv-{}-{}.conf",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        write_resolv_conf_to(&path, &["1.1.1.1", "8.8.8.8"]).unwrap();
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(text.contains("nameserver 1.1.1.1"));
        assert!(text.contains("nameserver 8.8.8.8"));
        assert!(write_resolv_conf_to(&path, &["not.an.ip"]).is_err());
        let _ = std::fs::remove_file(path);
    }
}
