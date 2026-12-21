//! QRTR transport: the IPC bus to the modem's QMI services.
//!
//! Uses the kernel's `AF_QIPCRTR` socket. Service discovery talks to the
//! name service at node 1, control port 0xfffffffe with a 20-byte control
//! packet (`cmd u32`, then `service/instance/node/port`), exactly like
//! tools/qrtr-ns. Replies are `NEW_SERVER` packets carrying the port to use.

use std::io;
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd, RawFd};

pub const AF_QIPCRTR: libc::c_int = 42;
pub const QRTR_PORT_CTRL: u32 = 0xffff_fffe;
pub const QRTR_NODE_BCAST: u32 = 0xffff_ffff;
pub const QRTR_TYPE_NEW_SERVER: u32 = 4;
pub const QRTR_TYPE_NEW_LOOKUP: u32 = 10;

#[repr(C)]
#[derive(Clone, Copy)]
struct SockaddrQrtr {
    family: u16,
    node: u32,
    port: u32,
}

pub struct Qrtr {
    fd: OwnedFd,
}

fn sockaddr(node: u32, port: u32) -> SockaddrQrtr {
    SockaddrQrtr { family: AF_QIPCRTR as u16, node, port }
}

impl Qrtr {
    pub fn open() -> io::Result<Self> {
        // SAFETY: standard datagram socket; the address is a fixed POD struct.
        unsafe {
            let fd = libc::socket(AF_QIPCRTR, libc::SOCK_DGRAM | libc::SOCK_CLOEXEC, 0);
            if fd < 0 {
                return Err(io::Error::last_os_error());
            }
            // The kernel assigns the local node id at socket creation; bind
            // must use it (binding with QRTR_NODE_BCAST returns EINVAL).
            let mut local: SockaddrQrtr = std::mem::zeroed();
            let mut len = std::mem::size_of::<SockaddrQrtr>() as libc::socklen_t;
            if libc::getsockname(
                fd,
                &mut local as *mut SockaddrQrtr as *mut libc::sockaddr,
                &mut len,
            ) != 0
            {
                let e = io::Error::last_os_error();
                libc::close(fd);
                return Err(e);
            }
            let addr = sockaddr(local.node, 0);
            if libc::bind(
                fd,
                &addr as *const SockaddrQrtr as *const libc::sockaddr,
                std::mem::size_of::<SockaddrQrtr>() as libc::socklen_t,
            ) != 0
            {
                let e = io::Error::last_os_error();
                libc::close(fd);
                return Err(e);
            }
            Ok(Qrtr { fd: OwnedFd::from_raw_fd(fd) })
        }
    }

    fn send(&self, node: u32, port: u32, data: &[u8]) -> io::Result<()> {
        let addr = sockaddr(node, port);
        // SAFETY: valid buffer and address for the duration of the call.
        let n = unsafe {
            libc::sendto(
                self.fd.as_raw_fd(),
                data.as_ptr() as *const libc::c_void,
                data.len(),
                0,
                &addr as *const SockaddrQrtr as *const libc::sockaddr,
                std::mem::size_of::<SockaddrQrtr>() as libc::socklen_t,
            )
        };
        if n < 0 {
            Err(io::Error::last_os_error())
        } else {
            Ok(())
        }
    }

    /// Receives one datagram within `timeout_ms`; returns (data, node, port).
    pub fn recv(&self, timeout_ms: i32) -> io::Result<Option<(Vec<u8>, u32, u32)>> {
        let fd: RawFd = self.fd.as_raw_fd();
        let mut pfd = libc::pollfd { fd, events: libc::POLLIN, revents: 0 };
        // SAFETY: one valid pollfd.
        let rc = unsafe { libc::poll(&mut pfd, 1, timeout_ms) };
        if rc < 0 {
            return Err(io::Error::last_os_error());
        }
        if rc == 0 {
            return Ok(None);
        }
        let mut buf = [0u8; 8192];
        let mut addr = sockaddr(0, 0);
        let mut alen = std::mem::size_of::<SockaddrQrtr>() as libc::socklen_t;
        // SAFETY: buffers are valid for their lengths.
        let n = unsafe {
            libc::recvfrom(
                fd,
                buf.as_mut_ptr() as *mut libc::c_void,
                buf.len(),
                0,
                &mut addr as *mut SockaddrQrtr as *mut libc::sockaddr,
                &mut alen,
            )
        };
        if n < 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(Some((buf[..n as usize].to_vec(), addr.node, addr.port)))
    }

    /// Asks the name service for `service`/`instance` and returns (node, port).
    pub fn lookup(&self, service: u32, instance: u32) -> io::Result<Option<(u32, u32)>> {
        let mut pkt = [0u8; 20];
        pkt[0..4].copy_from_slice(&QRTR_TYPE_NEW_LOOKUP.to_le_bytes());
        pkt[4..8].copy_from_slice(&service.to_le_bytes());
        pkt[8..12].copy_from_slice(&instance.to_le_bytes());
        self.send(1, QRTR_PORT_CTRL, &pkt)?;
        let deadline = std::time::Instant::now() + std::time::Duration::from_millis(1500);
        while std::time::Instant::now() < deadline {
            let Some((data, _node, _port)) = self.recv(300)? else {
                continue;
            };
            if data.len() < 20 {
                continue;
            }
            let cmd = u32::from_le_bytes(data[0..4].try_into().unwrap());
            let svc = u32::from_le_bytes(data[4..8].try_into().unwrap());
            let inst = u32::from_le_bytes(data[8..12].try_into().unwrap());
            let node = u32::from_le_bytes(data[12..16].try_into().unwrap());
            let port = u32::from_le_bytes(data[16..20].try_into().unwrap());
            if cmd == QRTR_TYPE_NEW_SERVER && svc == service && inst == instance {
                return Ok(Some((node, port)));
            }
        }
        Ok(None)
    }

    pub fn send_to(&self, node: u32, port: u32, data: &[u8]) -> io::Result<()> {
        self.send(node, port, data)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sockaddr_layout_is_packed() {
        // u16 + u32 + u32 with natural alignment: 12 bytes on Linux.
        assert_eq!(std::mem::size_of::<SockaddrQrtr>(), 12);
    }

    #[test]
    fn open_works_in_the_host_or_fails_cleanly() {
        // WSL has AF_QIPCRTR support; on kernels without it the error must be
        // a clean io::Error, never a panic.
        match Qrtr::open() {
            Ok(sock) => {
                let _ = sock.lookup(0x7FFF_FFFE, 1);
            }
            Err(e) => assert!(e.raw_os_error().is_some()),
        }
    }
}
