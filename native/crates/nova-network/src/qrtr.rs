//! QRTR (Qualcomm IPC Router) userspace pieces for Wi-Fi bring-up.
//!
//! - A Rust name service (`nova-qrtr-ns`) replacing the C `qrtr-ns` helper:
//!   the downstream 4.14 kernel exposes AF_QIPCRTR sockets but not the
//!   in-kernel name server, so this daemon tracks local/remote server
//!   announcements and relays lookups (exact wire contract of
//!   tools/qrtr-ns/qrtr-ns.c).
//! - A Rust WLFW QMI client (`nova-wlfwprobe` / `wlfw_download_bdf`): opens a
//!   QRTR socket to the modem's WLFW service (svc 69), registers
//!   indications, uploads the WCN3990 board-data file (`bdwlan.bin`) in QMI
//!   TLVs and requests the calibration report.
//!
//! No Alpine libraries: only AF_QIPCRTR/AF_NETLINK sockets and libc syscalls.

use std::io;
use std::mem::size_of;
use std::os::fd::RawFd;

const AF_QIPCRTR: libc::c_int = 42;
const QRTR_PORT_CTRL: u32 = 0xffff_fffe;
const QRTR_NODE_BCAST: u32 = 0xffff_ffff;

const QMI_REQUEST: u8 = 0;
const QMI_RESPONSE: u8 = 2;
const QMI_INDICATION: u8 = 4;

const QRTR_TYPE_HELLO: u32 = 2;
const QRTR_TYPE_BYE: u32 = 3;
const QRTR_TYPE_NEW_SERVER: u32 = 4;
const QRTR_TYPE_DEL_SERVER: u32 = 5;
const QRTR_TYPE_DEL_CLIENT: u32 = 6;
const QRTR_TYPE_NEW_LOOKUP: u32 = 10;
const QRTR_TYPE_DEL_LOOKUP: u32 = 11;
const QRTR_TYPE_DEL_PROC: u32 = 13;

#[repr(C)]
#[derive(Clone, Copy, Default, Debug)]
struct SockaddrQrtr {
    sq_family: u16,
    sq_node: u32,
    sq_port: u32,
}

fn rd16(p: &[u8], off: usize) -> u16 {
    u16::from_le_bytes([p[off], p[off + 1]])
}

fn rd32(p: &[u8], off: usize) -> u32 {
    u32::from_le_bytes([p[off], p[off + 1], p[off + 2], p[off + 3]])
}

fn wr32(p: &mut [u8], off: usize, v: u32) {
    p[off..off + 4].copy_from_slice(&v.to_le_bytes());
}

fn qrtr_socket() -> io::Result<RawFd> {
    // SAFETY: standard socket(2); QIPCRTR is 42 on Linux.
    let fd = unsafe { libc::socket(AF_QIPCRTR, libc::SOCK_DGRAM | libc::SOCK_CLOEXEC, 0) };
    if fd < 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(fd)
    }
}

fn qrtr_bind(fd: RawFd, node: u32, port: u32) -> io::Result<()> {
    let sa = SockaddrQrtr {
        sq_family: AF_QIPCRTR as u16,
        sq_node: node,
        sq_port: port,
    };
    // SAFETY: valid sockaddr_qrtr buffer.
    let rc = unsafe {
        libc::bind(
            fd,
            &sa as *const SockaddrQrtr as *const libc::sockaddr,
            size_of::<SockaddrQrtr>() as libc::socklen_t,
        )
    };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

fn qrtr_name(fd: RawFd) -> io::Result<SockaddrQrtr> {
    let mut sa = SockaddrQrtr::default();
    let mut len = size_of::<SockaddrQrtr>() as libc::socklen_t;
    // SAFETY: getsockname fills the sockaddr_qrtr buffer.
    let rc = unsafe {
        libc::getsockname(
            fd,
            &mut sa as *mut SockaddrQrtr as *mut libc::sockaddr,
            &mut len,
        )
    };
    if rc == 0 {
        Ok(sa)
    } else {
        Err(io::Error::last_os_error())
    }
}

fn qrtr_connect(fd: RawFd, node: u32, port: u32) -> io::Result<()> {
    let sa = SockaddrQrtr {
        sq_family: AF_QIPCRTR as u16,
        sq_node: node,
        sq_port: port,
    };
    // SAFETY: valid sockaddr_qrtr buffer.
    let rc = unsafe {
        libc::connect(
            fd,
            &sa as *const SockaddrQrtr as *const libc::sockaddr,
            size_of::<SockaddrQrtr>() as libc::socklen_t,
        )
    };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

fn qrtr_sendto(fd: RawFd, node: u32, port: u32, data: &[u8]) -> io::Result<usize> {
    let sa = SockaddrQrtr {
        sq_family: AF_QIPCRTR as u16,
        sq_node: node,
        sq_port: port,
    };
    // SAFETY: valid sockaddr and data slice.
    let n = unsafe {
        libc::sendto(
            fd,
            data.as_ptr() as *const libc::c_void,
            data.len(),
            0,
            &sa as *const SockaddrQrtr as *const libc::sockaddr,
            size_of::<SockaddrQrtr>() as libc::socklen_t,
        )
    };
    if n < 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(n as usize)
    }
}

fn qrtr_recvfrom(fd: RawFd, buf: &mut [u8]) -> io::Result<(usize, SockaddrQrtr)> {
    let mut src = SockaddrQrtr::default();
    let mut srclen = size_of::<SockaddrQrtr>() as libc::socklen_t;
    // SAFETY: valid buffer and address storage.
    let n = unsafe {
        libc::recvfrom(
            fd,
            buf.as_mut_ptr() as *mut libc::c_void,
            buf.len(),
            0,
            &mut src as *mut SockaddrQrtr as *mut libc::sockaddr,
            &mut srclen,
        )
    };
    if n < 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok((n as usize, src))
    }
}

fn set_timeout(fd: RawFd, secs: u64) -> io::Result<()> {
    let tv = libc::timeval {
        tv_sec: secs
            .try_into()
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "timeout exceeds time_t"))?,
        tv_usec: 0,
    };
    // SAFETY: valid timeval for SO_RCVTIMEO.
    let rc = unsafe {
        libc::setsockopt(
            fd,
            libc::SOL_SOCKET,
            libc::SO_RCVTIMEO,
            &tv as *const libc::timeval as *const libc::c_void,
            size_of::<libc::timeval>() as libc::socklen_t,
        )
    };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

/* ---------------- QRTR name service (Rust port of qrtr-ns) ---------------- */

#[derive(Clone, Copy)]
struct Server {
    service: u32,
    instance: u32,
    node: u32,
    port: u32,
}

#[derive(Clone, Copy)]
struct Lookup {
    service: u32,
    instance: u32,
    node: u32,
    port: u32,
}

struct Nameserver {
    fd: RawFd,
    local_nid: u32,
    servers: Vec<Server>,
    lookups: Vec<Lookup>,
    remotes: Vec<u32>,
}

fn type_name(t: u32) -> &'static str {
    match t {
        QRTR_TYPE_HELLO => "HELLO",
        QRTR_TYPE_BYE => "BYE",
        QRTR_TYPE_NEW_SERVER => "NEW_SERVER",
        QRTR_TYPE_DEL_SERVER => "DEL_SERVER",
        QRTR_TYPE_DEL_CLIENT => "DEL_CLIENT",
        QRTR_TYPE_NEW_LOOKUP => "NEW_LOOKUP",
        QRTR_TYPE_DEL_LOOKUP => "DEL_LOOKUP",
        QRTR_TYPE_DEL_PROC => "DEL_PROC",
        _ => "?",
    }
}

impl Nameserver {
    fn send_ctrl(
        &self,
        typ: u32,
        dnode: u32,
        dport: u32,
        service: u32,
        instance: u32,
        snode: u32,
        sport: u32,
    ) {
        let mut pkt = [0u8; 20];
        wr32(&mut pkt, 0, typ);
        wr32(&mut pkt, 4, service);
        wr32(&mut pkt, 8, instance);
        wr32(&mut pkt, 12, snode);
        wr32(&mut pkt, 16, sport);
        let _ = qrtr_sendto(self.fd, dnode, dport, &pkt);
    }

    fn note_remote(&mut self, node: u32) {
        if node == self.local_nid || node == QRTR_NODE_BCAST {
            return;
        }
        if !self.remotes.contains(&node) && self.remotes.len() < 16 {
            self.remotes.push(node);
        }
    }

    fn forget_remote(&mut self, node: u32) {
        self.remotes.retain(|n| *n != node);
    }

    fn relay(&self, typ: u32, service: u32, instance: u32, node: u32, port: u32) {
        for r in &self.remotes {
            eprintln!(
                "  relay {} svc={} node={} port={} -> node {}",
                type_name(typ),
                service,
                node,
                port,
                r
            );
            self.send_ctrl(typ, *r, QRTR_PORT_CTRL, service, instance, node, port);
        }
    }

    fn svc_matches(s_service: u32, s_instance: u32, l_service: u32, l_instance: u32) -> bool {
        if s_service != l_service {
            return false;
        }
        let l_ver = l_instance & 0xff;
        let l_ins = (l_instance >> 8) & 0xff;
        if (s_instance & 0xff) != l_ver {
            return false;
        }
        if l_ins != 0xff && ((s_instance >> 8) & 0xff) != l_ins {
            return false;
        }
        true
    }

    fn notify_lookups(&self, service: u32, instance: u32, node: u32, port: u32) {
        for l in &self.lookups {
            if !Self::svc_matches(service, instance, l.service, l.instance) {
                continue;
            }
            eprintln!("  notify lookup node={} port={}", l.node, l.port);
            self.send_ctrl(
                QRTR_TYPE_NEW_SERVER,
                l.node,
                l.port,
                service,
                instance,
                node,
                port,
            );
        }
    }

    fn handle_new_lookup(&mut self, pkt: &[u8], src: SockaddrQrtr) {
        let service = rd32(pkt, 4);
        let instance = rd32(pkt, 8);
        let pos = self
            .lookups
            .iter()
            .position(|l| l.node == src.sq_node && l.port == src.sq_port && l.service == service);
        let idx = match pos {
            Some(i) => i,
            None => {
                if self.lookups.len() >= 256 {
                    return;
                }
                self.lookups.push(Lookup {
                    service,
                    instance,
                    node: src.sq_node,
                    port: src.sq_port,
                });
                self.lookups.len() - 1
            }
        };
        self.lookups[idx].instance = instance;
        eprintln!(
            "lookup svc={} inst={} from node={} port={}",
            service, instance, src.sq_node, src.sq_port
        );
        for s in self.servers.clone() {
            if !Self::svc_matches(s.service, s.instance, service, instance) {
                continue;
            }
            eprintln!(
                "  -> reply server svc={} inst={} node={} port={}",
                s.service, s.instance, s.node, s.port
            );
            self.send_ctrl(
                QRTR_TYPE_NEW_SERVER,
                src.sq_node,
                src.sq_port,
                s.service,
                s.instance,
                s.node,
                s.port,
            );
        }
        if src.sq_node == self.local_nid {
            self.relay(QRTR_TYPE_NEW_LOOKUP, service, instance, 0, 0);
        }
    }

    fn handle_del_lookup(&mut self, pkt: &[u8], src: SockaddrQrtr) {
        let service = rd32(pkt, 4);
        let instance = rd32(pkt, 8);
        self.lookups
            .retain(|l| !(l.node == src.sq_node && l.port == src.sq_port && l.service == service));
        if src.sq_node == self.local_nid {
            self.relay(QRTR_TYPE_DEL_LOOKUP, service, instance, 0, 0);
        }
    }

    fn handle_new_server(&mut self, pkt: &[u8], src: SockaddrQrtr) {
        let service = rd32(pkt, 4);
        let instance = rd32(pkt, 8);
        let mut node = rd32(pkt, 12);
        let mut port = rd32(pkt, 16);
        let local = src.sq_node == self.local_nid;
        if local || (node == 0 && port == 0) {
            node = src.sq_node;
            port = src.sq_port;
        }
        eprintln!(
            "server svc={} inst={} node={} port={}",
            service, instance, node, port
        );
        if self.servers.iter().any(|s| {
            s.service == service && s.instance == instance && s.node == node && s.port == port
        }) {
            return;
        }
        if self.servers.len() < 256 {
            self.servers.push(Server {
                service,
                instance,
                node,
                port,
            });
        }
        self.notify_lookups(service, instance, node, port);
        if local {
            self.relay(QRTR_TYPE_NEW_SERVER, service, instance, node, port);
        }
    }

    fn handle_del_server(&mut self, pkt: &[u8], src: SockaddrQrtr) {
        let mut node = rd32(pkt, 12);
        let mut port = rd32(pkt, 16);
        let local = src.sq_node == self.local_nid;
        if local || (node == 0 && port == 0) {
            node = src.sq_node;
            port = src.sq_port;
        }
        self.servers.retain(|s| !(s.node == node && s.port == port));
        for l in self.lookups.clone() {
            self.send_ctrl(QRTR_TYPE_DEL_SERVER, l.node, l.port, 0, 0, node, port);
        }
        if local {
            self.relay(QRTR_TYPE_DEL_SERVER, 0, 0, node, port);
        }
    }

    fn handle_bye(&mut self, node: u32) {
        eprintln!("node {} said bye", node);
        self.forget_remote(node);
        self.servers.retain(|s| s.node != node);
        self.lookups.retain(|l| l.node != node);
    }

    fn handle_hello(&mut self, src: SockaddrQrtr) {
        self.note_remote(src.sq_node);
        eprintln!(
            "hello from node {}, announcing {} servers",
            src.sq_node,
            self.servers.len()
        );
        for s in self.servers.clone() {
            self.send_ctrl(
                QRTR_TYPE_NEW_SERVER,
                src.sq_node,
                QRTR_PORT_CTRL,
                s.service,
                s.instance,
                s.node,
                s.port,
            );
        }
    }
}

/// Runs the QRTR name-service daemon until the socket fails.
pub fn run_nameserver() -> io::Result<()> {
    let fd = qrtr_socket()?;
    let local = qrtr_name(fd)?;
    let local_nid = local.sq_node;
    if let Err(e) = qrtr_bind(fd, local_nid, QRTR_PORT_CTRL) {
        // SAFETY: fd owned here.
        unsafe {
            libc::close(fd);
        }
        return Err(e);
    }
    eprintln!(
        "qrtr-ns up on node {} port 0x{:x}",
        local_nid, QRTR_PORT_CTRL
    );
    let mut ns = Nameserver {
        fd,
        local_nid,
        servers: Vec::new(),
        lookups: Vec::new(),
        remotes: Vec::new(),
    };
    let mut buf = [0u8; 512];
    loop {
        match qrtr_recvfrom(ns.fd, &mut buf) {
            Ok((n, src)) => {
                if n < 4 {
                    continue;
                }
                // Copy packet so we can mutate ns state while parsing.
                let pkt = buf[..n].to_vec();
                if src.sq_node != ns.local_nid {
                    ns.note_remote(src.sq_node);
                }
                let cmd = rd32(&pkt, 0);
                match cmd {
                    QRTR_TYPE_NEW_LOOKUP => ns.handle_new_lookup(&pkt, src),
                    QRTR_TYPE_DEL_LOOKUP => ns.handle_del_lookup(&pkt, src),
                    QRTR_TYPE_NEW_SERVER => ns.handle_new_server(&pkt, src),
                    QRTR_TYPE_DEL_SERVER => ns.handle_del_server(&pkt, src),
                    QRTR_TYPE_HELLO => ns.handle_hello(src),
                    QRTR_TYPE_BYE => {
                        if pkt.len() >= 8 {
                            let node = rd32(&pkt, 4);
                            ns.handle_bye(node);
                        }
                    }
                    QRTR_TYPE_DEL_PROC => {
                        if pkt.len() >= 12 {
                            let node = rd32(&pkt, 8);
                            ns.handle_bye(node);
                        }
                    }
                    QRTR_TYPE_DEL_CLIENT => {
                        if pkt.len() >= 12 {
                            let node = rd32(&pkt, 4);
                            let port = rd32(&pkt, 8);
                            ns.lookups.retain(|l| !(l.node == node && l.port == port));
                        }
                    }
                    _ => {
                        eprintln!(
                            "ctrl {}({}) from node={} port={}",
                            type_name(cmd),
                            cmd,
                            src.sq_node,
                            src.sq_port
                        );
                    }
                }
            }
            Err(e) => {
                if e.kind() == io::ErrorKind::Interrupted {
                    continue;
                }
                eprintln!("qrtr-ns recvfrom: {e}");
            }
        }
    }
}

/* ---------------- WLFW QMI client (Rust port of wlfwprobe) ---------------- */

fn put_tlv(buf: &mut Vec<u8>, typ: u8, data: &[u8]) {
    buf.push(typ);
    buf.extend_from_slice(&(data.len() as u16).to_le_bytes());
    buf.extend_from_slice(data);
}

fn dump_tlvs(p: &[u8]) {
    let mut i = 0usize;
    while i + 3 <= p.len() {
        let t = p[i];
        let l = rd16(p, i + 1) as usize;
        if i + 3 + l > p.len() {
            println!("  tlv 0x{:02x} truncated (len {})", t, l);
            break;
        }
        print!("  tlv 0x{:02x} len {}", t, l);
        let body = &p[i + 3..i + 3 + l];
        if t == 0x02 && l >= 4 {
            print!(" result={} error={}", rd16(body, 0), rd16(body, 2));
        } else if t == 0x10 && l == 8 {
            let mut v = 0u64;
            for k in (0..8).rev() {
                v = (v << 8) | body[k] as u64;
            }
            print!(" fw_status=0x{v:x}");
        } else if t == 0x11 && l == 4 {
            print!(" board_id=0x{:x}", rd32(body, 0));
        }
        print!(" data:");
        for b in body.iter().take(24) {
            print!(" {b:02x}");
        }
        println!();
        i += 3 + l;
    }
}

struct Wlfw {
    fd: RawFd,
    txn_next: u16,
    pending_fw_ready: bool,
}

impl Wlfw {
    fn open(node: u32, port: u32) -> io::Result<Self> {
        let fd = qrtr_socket()?;
        set_timeout(fd, 5)?;
        if let Err(e) = qrtr_connect(fd, node, port) {
            // SAFETY: fd owned here.
            unsafe {
                libc::close(fd);
            }
            return Err(e);
        }
        Ok(Wlfw {
            fd,
            txn_next: 1,
            pending_fw_ready: false,
        })
    }

    fn recv_msg(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        loop {
            // SAFETY: valid buffer on connected QRTR socket.
            let n =
                unsafe { libc::recv(self.fd, buf.as_mut_ptr() as *mut libc::c_void, buf.len(), 0) };
            if n < 0 {
                let e = io::Error::last_os_error();
                if e.kind() == io::ErrorKind::Interrupted {
                    continue;
                }
                return Err(e);
            }
            let len = n as usize;
            if len < 7 {
                continue;
            }
            let mid = rd16(buf, 3);
            if buf[0] == QMI_INDICATION {
                println!("IND msg_id=0x{mid:04x} len={len}");
                dump_tlvs(&buf[7..len]);
                if mid == 0x21 {
                    self.pending_fw_ready = true;
                }
                continue;
            }
            return Ok(len);
        }
    }

    fn transact(&mut self, msg_id: u16, payload: &[u8], print_resp: bool) -> io::Result<()> {
        let txn = self.txn_next;
        self.txn_next = self.txn_next.wrapping_add(1);
        let mut msg = Vec::with_capacity(7 + payload.len());
        msg.push(QMI_REQUEST);
        msg.extend_from_slice(&txn.to_le_bytes());
        msg.extend_from_slice(&msg_id.to_le_bytes());
        msg.extend_from_slice(&(payload.len() as u16).to_le_bytes());
        msg.extend_from_slice(payload);
        // SAFETY: valid buffer on connected socket.
        let rc = unsafe { libc::send(self.fd, msg.as_ptr() as *const libc::c_void, msg.len(), 0) };
        if rc < 0 {
            let e = io::Error::last_os_error();
            return Err(io::Error::new(
                e.kind(),
                format!("send msg 0x{msg_id:04x}: {e}"),
            ));
        }
        let mut buf = [0u8; 16384];
        loop {
            let len = self
                .recv_msg(&mut buf)
                .map_err(|e| io::Error::new(e.kind(), format!("recv msg 0x{msg_id:04x}: {e}")))?;
            let rmid = rd16(&buf, 3);
            if rmid != msg_id {
                continue;
            }
            if print_resp {
                println!("RESP msg_id=0x{rmid:04x} len={len}");
                dump_tlvs(&buf[7..len]);
            }
            if buf[0] == QMI_RESPONSE {
                let mut res = -1i32;
                let mut err = -1i32;
                let p = &buf[7..len];
                let mut i = 0usize;
                while i + 3 <= p.len() {
                    let t = p[i];
                    let l = rd16(p, i + 1) as usize;
                    if i + 3 + l > p.len() {
                        break;
                    }
                    if t == 0x02 && l >= 4 {
                        res = rd16(p, i + 3) as i32;
                        err = rd16(p, i + 5) as i32;
                    }
                    i += 3 + l;
                }
                if res != 0 {
                    eprintln!("  msg 0x{msg_id:04x} rejected result={res} error={err}");
                    return Err(io::Error::new(
                        io::ErrorKind::Other,
                        format!("QMI result {res} error {err}"),
                    ));
                }
                return Ok(());
            }
        }
    }

    fn ind_register(&mut self, cid: u32) -> io::Result<()> {
        let mut tlvs = Vec::new();
        put_tlv(&mut tlvs, 0x10, &[1]); // fw_ready_enable
        put_tlv(&mut tlvs, 0x13, &[1]); // msa_ready_enable
        put_tlv(&mut tlvs, 0x14, &[1]); // pin_connect_result_enable
        put_tlv(&mut tlvs, 0x15, &cid.to_le_bytes()); // client_id
        println!("IND_REGISTER");
        self.transact(0x20, &tlvs, true)
    }

    fn do_bdf(&mut self, path: &str) -> io::Result<()> {
        let data = std::fs::read(path)?;
        let size = data.len() as u32;
        println!("BDF {path}: {} bytes", data.len());
        let mut off = 0usize;
        let mut seg = 0u32;
        while off < data.len() {
            let chunk = (data.len() - off).min(6144);
            let endflag: u8 = if off + chunk >= data.len() { 1 } else { 0 };
            let mut tlvs = Vec::with_capacity(chunk + 64);
            put_tlv(&mut tlvs, 0x01, &[1]);
            put_tlv(&mut tlvs, 0x10, &0i32.to_le_bytes());
            put_tlv(&mut tlvs, 0x11, &size.to_le_bytes());
            put_tlv(&mut tlvs, 0x12, &seg.to_le_bytes());
            let mut chunkbuf = Vec::with_capacity(2 + chunk);
            chunkbuf.extend_from_slice(&(chunk as u16).to_le_bytes());
            chunkbuf.extend_from_slice(&data[off..off + chunk]);
            put_tlv(&mut tlvs, 0x13, &chunkbuf);
            put_tlv(&mut tlvs, 0x14, &[endflag]);
            if let Err(e) = self.transact(0x25, &tlvs, false) {
                eprintln!("BDF seg {seg} failed: {e}");
                return Err(e);
            }
            println!(
                "  seg {seg} sent ({chunk} bytes{})",
                if endflag != 0 { ", end" } else { "" }
            );
            off += chunk;
            seg += 1;
        }
        println!("CAL_REPORT");
        let mut tlvs = Vec::new();
        put_tlv(&mut tlvs, 0x01, &[0]);
        if let Err(e) = self.transact(0x26, &tlvs, true) {
            eprintln!("cal report failed: {e}");
            return Err(e);
        }
        Ok(())
    }

    fn wait_indications(&mut self, wait_secs: u64) {
        println!("waiting {wait_secs}s for indications...");
        let _ = set_timeout(self.fd, wait_secs.max(1));
        let mut buf = [0u8; 4096];
        loop {
            match self.recv_msg(&mut buf) {
                Ok(_) => {}
                Err(_) => break,
            }
        }
        println!("done pending_fw_ready={}", self.pending_fw_ready as u8);
    }
}

impl Drop for Wlfw {
    fn drop(&mut self) {
        // SAFETY: fd owned by this client.
        unsafe {
            libc::close(self.fd);
        }
    }
}

/// QMI WLFW modes supported by the diagnostic CLI.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WlfwMode {
    None,
    Cap,
    HostCap,
    Bdf,
}

/// Diagnostic CLI entry point matching the legacy wlfwprobe arguments:
/// `<node> <port> <none|cap|hostcap|bdf> <wait_s> [file] [cid]`.
pub fn wlfwprobe_cli(args: &[String]) -> io::Result<()> {
    if args.len() < 4 {
        eprintln!(
            "usage: nova-wlfwprobe <node> <port> <none|cap|hostcap|bdf> <wait_s> [file] [cid]"
        );
        return Err(io::Error::new(io::ErrorKind::InvalidInput, "args"));
    }
    let node: u32 = args[0]
        .parse()
        .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "node"))?;
    let port: u32 = args[1]
        .parse()
        .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "port"))?;
    let mode = match args[2].as_str() {
        "none" => WlfwMode::None,
        "cap" => WlfwMode::Cap,
        "hostcap" => WlfwMode::HostCap,
        "bdf" => WlfwMode::Bdf,
        _ => return Err(io::Error::new(io::ErrorKind::InvalidInput, "mode")),
    };
    let wait_s: u64 = args[3].parse().unwrap_or(15);
    let cid: u32 = args
        .get(5)
        .and_then(|s| {
            if let Some(h) = s.strip_prefix("0x") {
                u32::from_str_radix(h, 16).ok()
            } else {
                s.parse().ok()
            }
        })
        .unwrap_or(0x4b4e_454c);
    let mut c = Wlfw::open(node, port)?;
    c.ind_register(cid)?;
    match mode {
        WlfwMode::None => {}
        WlfwMode::Cap => {
            println!("CAP_REQ");
            c.transact(0x24, &[], true)?;
        }
        WlfwMode::HostCap => {
            println!("HOST_CAP_REQ");
            c.transact(0x34, &[], true)?;
        }
        WlfwMode::Bdf => {
            let path = args
                .get(4)
                .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "bdf needs file"))?;
            c.do_bdf(path)?;
        }
    }
    c.wait_indications(wait_s);
    Ok(())
}

/// Bring-up path called by `nova-wifid`: register indications, upload the
/// board-data file to WLFW and wait for the firmware-ready indication.
pub fn wlfw_download_bdf(
    node: u32,
    port: u32,
    path: &str,
    wait_secs: u64,
    cid: u32,
) -> io::Result<bool> {
    let mut c = Wlfw::open(node, port)?;
    c.ind_register(cid)?;
    c.do_bdf(path)?;
    c.wait_indications(wait_secs);
    Ok(c.pending_fw_ready)
}

/// Pure helper used by tests: build the QMI BDF segment TLVs for one chunk.
pub fn build_bdf_tlvs(data: &[u8], size: u32, seg: u32, endflag: u8) -> Vec<u8> {
    let mut tlvs = Vec::with_capacity(data.len() + 64);
    put_tlv(&mut tlvs, 0x01, &[1]);
    put_tlv(&mut tlvs, 0x10, &0i32.to_le_bytes());
    put_tlv(&mut tlvs, 0x11, &size.to_le_bytes());
    put_tlv(&mut tlvs, 0x12, &seg.to_le_bytes());
    let mut chunkbuf = Vec::with_capacity(2 + data.len());
    chunkbuf.extend_from_slice(&(data.len() as u16).to_le_bytes());
    chunkbuf.extend_from_slice(data);
    put_tlv(&mut tlvs, 0x13, &chunkbuf);
    put_tlv(&mut tlvs, 0x14, &[endflag]);
    tlvs
}

/// Pure helper: QMI message frame.
pub fn build_qmi(msg_type: u8, txn: u16, msg_id: u16, payload: &[u8]) -> Vec<u8> {
    let mut msg = Vec::with_capacity(7 + payload.len());
    msg.push(msg_type);
    msg.extend_from_slice(&txn.to_le_bytes());
    msg.extend_from_slice(&msg_id.to_le_bytes());
    msg.extend_from_slice(&(payload.len() as u16).to_le_bytes());
    msg.extend_from_slice(payload);
    msg
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sockaddr_qrtr_layout_matches_uapi() {
        assert_eq!(std::mem::size_of::<SockaddrQrtr>(), 12);
        let sa = SockaddrQrtr {
            sq_family: 42,
            sq_node: 1,
            sq_port: 0xffff_fffe,
        };
        assert_eq!(sa.sq_family, 42);
        assert_eq!(sa.sq_node, 1);
    }

    #[test]
    fn svc_instance_versions() {
        assert!(Nameserver::svc_matches(69, 0x0101, 69, 0x0101));
        assert!(!Nameserver::svc_matches(69, 0x0201, 69, 0x0101));
        assert!(Nameserver::svc_matches(69, 0x0201, 69, 0xff01));
        assert!(!Nameserver::svc_matches(69, 0x0202, 69, 0x0200));
        assert!(!Nameserver::svc_matches(70, 0x0101, 69, 0x0101));
    }

    #[test]
    fn qmi_frame_and_bdf_tlvs() {
        let f = build_qmi(QMI_REQUEST, 7, 0x20, &[1, 2, 3]);
        assert_eq!(f[0], 0);
        assert_eq!(rd16(&f, 1), 7);
        assert_eq!(rd16(&f, 3), 0x20);
        assert_eq!(rd16(&f, 5), 3);
        let tlvs = build_bdf_tlvs(&[0xaa, 0xbb, 0xcc], 3, 0, 1);
        // first TLV: type 0x01 len 1 data 1
        assert_eq!(&tlvs[..4], &[0x01, 0x01, 0x00, 0x01]);
        // contains the 0x13 TLV with length 2 + 3 = 5
        let pos = tlvs
            .windows(3)
            .position(|w| w == [0x13, 0x05, 0x00])
            .unwrap();
        assert_eq!(&tlvs[pos + 3..pos + 5], &[0x03, 0x00]);
        assert_eq!(&tlvs[pos + 5..pos + 8], &[0xaa, 0xbb, 0xcc]);
    }

    #[test]
    fn type_names_cover_ctrl_packets() {
        assert_eq!(type_name(QRTR_TYPE_NEW_SERVER), "NEW_SERVER");
        assert_eq!(type_name(QRTR_TYPE_HELLO), "HELLO");
        assert_eq!(type_name(999), "?");
        assert_eq!(size_of::<SockaddrQrtr>(), 12);
    }
}
