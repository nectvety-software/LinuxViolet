//! Minimal DHCPv4 server for the USB RNDIS link.
//!
//! The PC side gets an address on 192.168.42.0/24 so it can reach the phone
//! (192.168.42.1) for SSH or other services. The packet format is implemented
//! here (BOOTP + magic cookie + options); no external DHCP daemon is used.

use std::collections::BTreeMap;
use std::io;
use std::net::Ipv4Addr;
use std::os::fd::RawFd;

pub const MAGIC: [u8; 4] = [0x63, 0x82, 0x53, 0x63];
pub const DISCOVER: u8 = 1;
pub const OFFER: u8 = 2;
pub const REQUEST: u8 = 3;
pub const ACK: u8 = 5;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DhcpPacket {
    pub xid: u32,
    pub flags: u16,
    pub chaddr: [u8; 16],
    pub options: BTreeMap<u8, Vec<u8>>,
}

fn push_opt(out: &mut Vec<u8>, code: u8, data: &[u8]) {
    out.push(code);
    out.push(data.len() as u8);
    out.extend_from_slice(data);
}

impl DhcpPacket {
    /// Parses a client DHCP message (op = BOOTREQUEST).
    pub fn parse(buf: &[u8]) -> Option<Self> {
        if buf.len() < 240 || buf[0] != 1 || buf[236..240] != MAGIC {
            return None;
        }
        let xid = u32::from_be_bytes([buf[4], buf[5], buf[6], buf[7]]);
        let flags = u16::from_be_bytes([buf[10], buf[11]]);
        let mut chaddr = [0u8; 16];
        chaddr.copy_from_slice(&buf[28..44]);
        let mut options = BTreeMap::new();
        let mut i = 240;
        while i < buf.len() {
            match buf[i] {
                0 => i += 1,
                255 => break,
                code => {
                    if i + 1 >= buf.len() {
                        break;
                    }
                    let len = buf[i + 1] as usize;
                    if i + 2 + len > buf.len() {
                        break;
                    }
                    options.insert(code, buf[i + 2..i + 2 + len].to_vec());
                    i += 2 + len;
                }
            }
        }
        Some(DhcpPacket { xid, flags, chaddr, options })
    }

    pub fn msg_type(&self) -> Option<u8> {
        self.options.get(&53).and_then(|v| v.first().copied())
    }

    pub fn requested_ip(&self) -> Option<Ipv4Addr> {
        self.options.get(&50).and_then(|v| {
            (v.len() == 4).then(|| Ipv4Addr::new(v[0], v[1], v[2], v[3]))
        })
    }

    pub fn hostname(&self) -> Option<String> {
        self.options
            .get(&12)
            .map(|v| String::from_utf8_lossy(v).into_owned())
    }

    pub fn client_mac(&self) -> String {
        self.chaddr[..6]
            .iter()
            .map(|b| format!("{b:02x}"))
            .collect::<Vec<_>>()
            .join(":")
    }

    /// Builds a BOOTREPLY for this request.
    pub fn build_reply(
        &self,
        yiaddr: Ipv4Addr,
        server: Ipv4Addr,
        msg_type: u8,
        lease_s: u32,
    ) -> Vec<u8> {
        let mut out = vec![0u8; 240];
        out[0] = 2; // BOOTREPLY
        out[1] = 1; // ethernet
        out[2] = 6; // hw addr len
        out[4..8].copy_from_slice(&self.xid.to_be_bytes());
        out[10..12].copy_from_slice(&self.flags.to_be_bytes());
        out[16..20].copy_from_slice(&yiaddr.octets());
        out[20..24].copy_from_slice(&server.octets());
        out[28..44].copy_from_slice(&self.chaddr);
        out[236..240].copy_from_slice(&MAGIC);

        push_opt(&mut out, 53, &[msg_type]);
        push_opt(&mut out, 54, &server.octets());
        push_opt(&mut out, 51, &lease_s.to_be_bytes());
        push_opt(&mut out, 1, &[255, 255, 255, 0]); // subnet mask
        push_opt(&mut out, 3, &server.octets()); // router
        push_opt(&mut out, 6, &server.octets()); // DNS
        out.push(255);
        out
    }
}

/// Deterministic lease assignment: the same MAC always gets the same
/// 192.168.42.x, no lease file needed.
pub struct LeasePool;

impl LeasePool {
    pub fn new() -> Self {
        LeasePool
    }

    pub fn lease_for(&self, chaddr: &[u8]) -> Ipv4Addr {
        let hash = chaddr
            .iter()
            .fold(2166136261u32, |a, b| (a ^ *b as u32).wrapping_mul(16777619));
        Ipv4Addr::new(192, 168, 42, 10 + (hash % 240) as u8)
    }
}

impl Default for LeasePool {
    fn default() -> Self {
        Self::new()
    }
}

/// UDP/67 server. Binding needs root (the daemon runs as PID 1's child).
pub struct DhcpServer {
    fd: RawFd,
    pub server_ip: Ipv4Addr,
}

impl DhcpServer {
    pub fn bind() -> io::Result<Self> {
        // SAFETY: standard socket setup; sockaddr_in is zeroed then filled.
        unsafe {
            let fd = libc::socket(libc::AF_INET, libc::SOCK_DGRAM, 0);
            if fd < 0 {
                return Err(io::Error::last_os_error());
            }
            let one: libc::c_int = 1;
            libc::setsockopt(
                fd,
                libc::SOL_SOCKET,
                libc::SO_REUSEADDR,
                &one as *const _ as *const libc::c_void,
                std::mem::size_of::<libc::c_int>() as libc::socklen_t,
            );
            libc::setsockopt(
                fd,
                libc::SOL_SOCKET,
                libc::SO_BROADCAST,
                &one as *const _ as *const libc::c_void,
                std::mem::size_of::<libc::c_int>() as libc::socklen_t,
            );
            let mut addr: libc::sockaddr_in = std::mem::zeroed();
            addr.sin_family = libc::AF_INET as libc::sa_family_t;
            addr.sin_port = 67u16.to_be();
            addr.sin_addr.s_addr = libc::INADDR_ANY;
            if libc::bind(
                fd,
                &addr as *const libc::sockaddr_in as *const libc::sockaddr,
                std::mem::size_of::<libc::sockaddr_in>() as libc::socklen_t,
            ) != 0
            {
                let e = io::Error::last_os_error();
                libc::close(fd);
                return Err(e);
            }
            Ok(DhcpServer { fd, server_ip: Ipv4Addr::new(192, 168, 42, 1) })
        }
    }

    /// Handles one datagram; returns the reply and the offered address.
    pub fn handle(&self, buf: &[u8], pool: &LeasePool) -> Option<(Vec<u8>, Ipv4Addr)> {
        let p = DhcpPacket::parse(buf)?;
        match p.msg_type()? {
            DISCOVER => {
                let ip = pool.lease_for(&p.chaddr);
                Some((p.build_reply(ip, self.server_ip, OFFER, 3600), ip))
            }
            REQUEST => {
                let ip = p.requested_ip().unwrap_or_else(|| pool.lease_for(&p.chaddr));
                Some((p.build_reply(ip, self.server_ip, ACK, 3600), ip))
            }
            _ => None,
        }
    }

    /// Blocks for one request and answers it. Returns the leased address.
    pub fn serve_once(&self, pool: &LeasePool) -> io::Result<Option<Ipv4Addr>> {
        let mut buf = [0u8; 1500];
        // SAFETY: valid buffer; source address is not needed.
        let n = unsafe {
            libc::recv(
                self.fd,
                buf.as_mut_ptr() as *mut libc::c_void,
                buf.len(),
                0,
            )
        };
        if n < 0 {
            return Err(io::Error::last_os_error());
        }
        let Some((reply, ip)) = self.handle(&buf[..n as usize], pool) else {
            return Ok(None);
        };
        // SAFETY: broadcast reply to the not-yet-configured client.
        unsafe {
            let mut dst: libc::sockaddr_in = std::mem::zeroed();
            dst.sin_family = libc::AF_INET as libc::sa_family_t;
            dst.sin_port = 68u16.to_be();
            dst.sin_addr.s_addr = libc::INADDR_BROADCAST;
            libc::sendto(
                self.fd,
                reply.as_ptr() as *const libc::c_void,
                reply.len(),
                0,
                &dst as *const libc::sockaddr_in as *const libc::sockaddr,
                std::mem::size_of::<libc::sockaddr_in>() as libc::socklen_t,
            );
        }
        Ok(Some(ip))
    }
}

impl Drop for DhcpServer {
    fn drop(&mut self) {
        // SAFETY: fd owned by this server.
        unsafe {
            libc::close(self.fd);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn client(msg_type: u8, requested: Option<[u8; 4]>) -> Vec<u8> {
        let mut p = vec![0u8; 240];
        p[0] = 1;
        p[1] = 1;
        p[2] = 6;
        p[4..8].copy_from_slice(&0x1234_5678u32.to_be_bytes());
        p[10] = 0x80; // broadcast flag
        for (i, b) in [0xde, 0xad, 0xbe, 0xef, 0x00, 0x01].iter().enumerate() {
            p[28 + i] = *b;
        }
        p[236..240].copy_from_slice(&MAGIC);
        push_opt(&mut p, 53, &[msg_type]);
        if let Some(ip) = requested {
            push_opt(&mut p, 50, &ip);
        }
        push_opt(&mut p, 12, b"phone-pc");
        p.push(255);
        p
    }

    #[test]
    fn parses_a_discover() {
        let raw = client(DISCOVER, None);
        let p = DhcpPacket::parse(&raw).unwrap();
        assert_eq!(p.msg_type(), Some(DISCOVER));
        assert_eq!(p.xid, 0x1234_5678);
        assert_eq!(p.client_mac(), "de:ad:be:ef:00:01");
        assert_eq!(p.hostname().as_deref(), Some("phone-pc"));
        assert!(p.requested_ip().is_none());
    }

    #[test]
    fn rejects_garbage() {
        assert!(DhcpPacket::parse(&[]).is_none());
        assert!(DhcpPacket::parse(&[0u8; 240]).is_none());
        let mut raw = client(DISCOVER, None);
        raw[0] = 2;
        assert!(DhcpPacket::parse(&raw).is_none());
    }

    #[test]
    fn builds_offer_and_ack() {
        let raw = client(REQUEST, Some([192, 168, 42, 77]));
        let p = DhcpPacket::parse(&raw).unwrap();
        assert_eq!(p.requested_ip(), Some(Ipv4Addr::new(192, 168, 42, 77)));
        let reply = p.build_reply(
            Ipv4Addr::new(192, 168, 42, 77),
            Ipv4Addr::new(192, 168, 42, 1),
            ACK,
            3600,
        );
        assert_eq!(reply[0], 2);
        assert_eq!(&reply[16..20], &[192, 168, 42, 77]);
        assert_eq!(&reply[236..240], &MAGIC);
        let back = DhcpPacket::parse(&reply);
        // Server replies have op=2, which parse() rejects by design.
        assert!(back.is_none());
        assert!(reply.windows(3).any(|w| w == [53, 1, ACK]));
        assert!(reply.windows(6).any(|w| w == [1, 4, 255, 255, 255, 0]));
    }

    #[test]
    fn leases_are_stable() {
        let pool = LeasePool::new();
        let a = pool.lease_for(&[1, 2, 3, 4, 5, 6]);
        let b = pool.lease_for(&[1, 2, 3, 4, 5, 6]);
        let c = pool.lease_for(&[9, 8, 7, 6, 5, 4]);
        assert_eq!(a, b);
        assert_ne!(a, c);
        assert_eq!(a.octets()[..3], [192, 168, 42]);
        assert!(a.octets()[3] >= 10);
    }

    #[test]
    fn server_handles_discover_and_request() {
        let server = DhcpServer { fd: -1, server_ip: Ipv4Addr::new(192, 168, 42, 1) };
        let pool = LeasePool::new();
        let (offer, ip) = server.handle(&client(DISCOVER, None), &pool).unwrap();
        assert_eq!(offer[0], 2);
        assert_eq!(&offer[16..20], &ip.octets());
        let (ack, _) = server
            .handle(&client(REQUEST, Some(ip.octets())), &pool)
            .unwrap();
        assert!(ack.windows(3).any(|w| w == [53, 1, ACK]));
        assert!(server.handle(&client(9, None), &pool).is_none());
    }
}
