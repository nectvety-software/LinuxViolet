//! QRTR (Qualcomm IPC Router) user-space transport.
//!
//! `msm-4.14` for violet builds QRTR into the kernel but without the in-kernel
//! name service, so service lookups are answered by the user-space `qrtr-ns`
//! daemon on the control port.  This module speaks that wire protocol
//! directly: it opens an `AF_QIPCRTR` datagram socket, asks the name service
//! for a service, and then carries opaque payloads to the port that answered.
//!
//! Everything here is the kernel UAPI plus the control-message layout from
//! `net/qrtr/qrtr.h`; the sensor protocol on top lives in `drv-sensors`.

use std::mem::{size_of, zeroed};
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd};
use std::time::{Duration, Instant};

use drv_core::Error;
use drv_sensors::ssc::SscTransport;

/// Address family of QRTR sockets (`include/uapi/linux/qrtr.h`).
pub const AF_QIPCRTR: i32 = 42;
/// The name service answers on this port of every node.
pub const QRTR_PORT_CTRL: u32 = 0xffff_fffe;
/// Lookups are broadcast to every node.
pub const QRTR_NODE_BCAST: u32 = 0xffff_ffff;
/// Node id the APPS endpoint binds to (`CONFIG_QRTR_NODE_ID`).
pub const QRTR_NODE_LOCAL: u32 = 1;

/// A local client announced itself.
pub const TYPE_HELLO: u32 = 2;
/// A service became available (also the lookup reply).
pub const TYPE_NEW_SERVER: u32 = 4;
/// A service went away.
pub const TYPE_DEL_SERVER: u32 = 5;
/// A client is looking for a service.
pub const TYPE_NEW_LOOKUP: u32 = 10;
/// A client gave up looking.
pub const TYPE_DEL_LOOKUP: u32 = 11;

/// Size of `struct qrtr_ctrl_pkt`: `cmd` plus a four-field union.
pub const CTRL_PKT_LEN: usize = 20;

#[repr(C)]
#[derive(Clone, Copy)]
struct SockaddrQrtr {
    sq_family: u16,
    sq_node: u32,
    sq_port: u32,
}

/// One service instance advertised by the name service.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Server {
    pub service: u32,
    pub instance: u32,
    pub node: u32,
    pub port: u32,
}

/// Encode a name-service control message.
pub fn encode_ctrl(cmd: u32, server: Server) -> [u8; CTRL_PKT_LEN] {
    let mut buf = [0u8; CTRL_PKT_LEN];
    buf[0..4].copy_from_slice(&cmd.to_le_bytes());
    buf[4..8].copy_from_slice(&server.service.to_le_bytes());
    buf[8..12].copy_from_slice(&server.instance.to_le_bytes());
    buf[12..16].copy_from_slice(&server.node.to_le_bytes());
    buf[16..20].copy_from_slice(&server.port.to_le_bytes());
    buf
}

/// Decode a name-service control message into its command and server tuple.
pub fn decode_ctrl(buf: &[u8]) -> Option<(u32, Server)> {
    if buf.len() < CTRL_PKT_LEN {
        return None;
    }
    let word = |o: usize| u32::from_le_bytes(buf[o..o + 4].try_into().unwrap());
    Some((
        word(0),
        Server {
            service: word(4),
            instance: word(8),
            node: word(12),
            port: word(16),
        },
    ))
}

fn last_error() -> Error {
    use std::io::ErrorKind;
    match std::io::Error::last_os_error().kind() {
        ErrorKind::PermissionDenied => Error::PermissionDenied,
        ErrorKind::NotFound => Error::NotFound,
        ErrorKind::WouldBlock | ErrorKind::TimedOut => Error::Timeout,
        ErrorKind::AddrNotAvailable | ErrorKind::NetworkUnreachable => Error::NotReady,
        _ => Error::Io,
    }
}

fn addr(server: Server) -> SockaddrQrtr {
    SockaddrQrtr {
        sq_family: AF_QIPCRTR as u16,
        sq_node: server.node,
        sq_port: server.port,
    }
}

/// An `AF_QIPCRTR` datagram socket bound to a local port.
pub struct Qrtr {
    fd: OwnedFd,
}

impl Qrtr {
    /// Open a socket and bind it to an ephemeral local port.
    pub fn open() -> Result<Self, Error> {
        unsafe {
            let raw = libc::socket(AF_QIPCRTR, libc::SOCK_DGRAM | libc::SOCK_CLOEXEC, 0);
            if raw < 0 {
                return Err(last_error());
            }
            let fd = OwnedFd::from_raw_fd(raw);
            /* msm-4.14 rejects node 0 and the broadcast id with EINVAL; the
             * local node id is fixed by CONFIG_QRTR_NODE_ID. */
            let local = SockaddrQrtr {
                sq_family: AF_QIPCRTR as u16,
                sq_node: QRTR_NODE_LOCAL,
                sq_port: 0,
            };
            let rc = libc::bind(
                fd.as_raw_fd(),
                &local as *const SockaddrQrtr as *const libc::sockaddr,
                size_of::<SockaddrQrtr>() as libc::socklen_t,
            );
            if rc < 0 {
                return Err(last_error());
            }
            Ok(Self { fd })
        }
    }

    /// Bound local port, useful for logs and for the name-service reply.
    pub fn local_port(&self) -> Result<u32, Error> {
        unsafe {
            let mut local: SockaddrQrtr = zeroed();
            let mut len = size_of::<SockaddrQrtr>() as libc::socklen_t;
            let rc = libc::getsockname(
                self.fd.as_raw_fd(),
                &mut local as *mut SockaddrQrtr as *mut libc::sockaddr,
                &mut len,
            );
            if rc < 0 {
                return Err(last_error());
            }
            Ok(local.sq_port)
        }
    }

    /// Ask the name service for a service instance and collect the replies.
    ///
    /// The lookup stays registered (so later announcements reach this socket),
    /// but only the servers that answer within `wait` are returned.
    pub fn lookup(&self, service: u32, instance: u32, wait: Duration) -> Result<Vec<Server>, Error> {
        self.lookup_at(QRTR_NODE_BCAST, service, instance, wait)
    }

    /// Look a service up through one node's name service (`node` may be the
    /// broadcast id).  Asking the remote node directly avoids a relay that can
    /// answer with a stale port.
    pub fn lookup_at(
        &self,
        node: u32,
        service: u32,
        instance: u32,
        wait: Duration,
    ) -> Result<Vec<Server>, Error> {
        let query = Server {
            service,
            instance,
            node: 0,
            port: 0,
        };
        let ctrl = Server {
            service: 0,
            instance: 0,
            node,
            port: QRTR_PORT_CTRL,
        };
        self.send_to(&ctrl, &encode_ctrl(TYPE_NEW_LOOKUP, query))?;
        self.collect(service, wait)
    }

    /// Read name-service replies until `wait` elapses.
    pub fn collect(&self, service: u32, wait: Duration) -> Result<Vec<Server>, Error> {
        let mut servers: Vec<Server> = Vec::new();
        let deadline = Instant::now() + wait;
        let mut buf = [0u8; 256];
        while Instant::now() < deadline {
            let left = deadline.saturating_duration_since(Instant::now());
            match self.recv_timeout(&mut buf, left) {
                Ok(n) => {
                    let Some((cmd, server)) = decode_ctrl(&buf[..n]) else { continue };
                    if cmd != TYPE_NEW_SERVER || server.service != service || server.port == 0 {
                        continue;
                    }
                    if !servers.iter().any(|s| s.node == server.node && s.port == server.port) {
                        servers.push(server);
                    }
                }
                Err(Error::Timeout) => break,
                Err(Error::Busy) => continue,
                Err(e) => return Err(e),
            }
        }
        Ok(servers)
    }

    /// Point the socket at one server port; payloads then use `send`/`recv`.
    pub fn connect(&self, server: Server) -> Result<(), Error> {
        let dst = addr(server);
        unsafe {
            let rc = libc::connect(
                self.fd.as_raw_fd(),
                &dst as *const SockaddrQrtr as *const libc::sockaddr,
                size_of::<SockaddrQrtr>() as libc::socklen_t,
            );
            if rc < 0 {
                return Err(last_error());
            }
        }
        Ok(())
    }

    fn send_to(&self, server: &Server, payload: &[u8]) -> Result<(), Error> {
        let dst = addr(*server);
        unsafe {
            let n = libc::sendto(
                self.fd.as_raw_fd(),
                payload.as_ptr() as *const libc::c_void,
                payload.len(),
                0,
                &dst as *const SockaddrQrtr as *const libc::sockaddr,
                size_of::<SockaddrQrtr>() as libc::socklen_t,
            );
            if n < 0 {
                return Err(last_error());
            }
            if n as usize != payload.len() {
                return Err(Error::Io);
            }
        }
        Ok(())
    }

    fn recv_timeout(&self, out: &mut [u8], wait: Duration) -> Result<usize, Error> {
        let tv = libc::timeval {
            tv_sec: wait.as_secs() as libc::time_t,
            tv_usec: wait.subsec_micros() as libc::suseconds_t,
        };
        unsafe {
            libc::setsockopt(
                self.fd.as_raw_fd(),
                libc::SOL_SOCKET,
                libc::SO_RCVTIMEO,
                &tv as *const libc::timeval as *const libc::c_void,
                size_of::<libc::timeval>() as libc::socklen_t,
            );
            let n = libc::recv(self.fd.as_raw_fd(), out.as_mut_ptr() as *mut libc::c_void, out.len(), 0);
            if n < 0 {
                let err = std::io::Error::last_os_error();
                return Err(match err.kind() {
                    std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut => Error::Timeout,
                    std::io::ErrorKind::Interrupted => Error::Busy,
                    _ => last_error(),
                });
            }
            Ok(n as usize)
        }
    }
}

impl SscTransport for Qrtr {
    fn send(&mut self, message: &[u8]) -> Result<(), Error> {
        unsafe {
            let n = libc::send(
                self.fd.as_raw_fd(),
                message.as_ptr() as *const libc::c_void,
                message.len(),
                0,
            );
            if n < 0 {
                return Err(last_error());
            }
            Ok(())
        }
    }

    fn recv(&mut self, out: &mut [u8]) -> Result<usize, Error> {
        self.recv_timeout(out, Duration::from_millis(500))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ctrl_roundtrip() {
        let server = Server {
            service: 0x0100,
            instance: 0x0000,
            node: 7,
            port: 0x1234,
        };
        let buf = encode_ctrl(TYPE_NEW_SERVER, server);
        assert_eq!(buf.len(), CTRL_PKT_LEN);
        let (cmd, decoded) = decode_ctrl(&buf).expect("decode");
        assert_eq!(cmd, TYPE_NEW_SERVER);
        assert_eq!(decoded, server);
    }

    #[test]
    fn short_packet_is_rejected() {
        assert!(decode_ctrl(&[2, 0, 0, 0]).is_none());
    }
}
