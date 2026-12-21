//! `nova-mtp` - MTP/PTP responder for NovaLinux, written in Rust.
//!
//! USB FunctionFS transport (Android-style MTP interface class 6/1/1) or a
//! pair of FIFOs for host tests:
//!
//!   nova-mtp --ffs /dev/ffs-mtp [--root DIR]
//!   nova-mtp --pipe IN OUT [--root DIR]
//!
//! The object tree is the filesystem under `--root` (default `/opt`), exposed
//! to Windows as one read-write storage.  Replaces the legacy C
//! `tools/mtp/mtp-responder.c` helper without changing the MTP contract.

use std::ffi::CString;
use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::os::fd::{AsRawFd, FromRawFd, RawFd};
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{mpsc, Arc};
use std::thread::{self, JoinHandle};

const STORAGE_ID: u32 = 0x0001_0001;
const ROOT_HANDLE: u32 = 1;
const MAX_OBJ: usize = 512;
const BULK: usize = 512;
const CHUNK: usize = 262_144;

const CT_COMMAND: u16 = 1;
const CT_DATA: u16 = 2;
const CT_RESPONSE: u16 = 3;

const OP_GET_DEVICE_INFO: u16 = 0x1001;
const OP_OPEN_SESSION: u16 = 0x1002;
const OP_CLOSE_SESSION: u16 = 0x1003;
const OP_GET_STORAGE_IDS: u16 = 0x1004;
const OP_GET_STORAGE_INFO: u16 = 0x1005;
const OP_GET_NUM_OBJECTS: u16 = 0x1006;
const OP_GET_OBJECT_HANDLES: u16 = 0x1007;
const OP_GET_OBJECT_INFO: u16 = 0x1008;
const OP_GET_OBJECT: u16 = 0x1009;
const OP_DELETE_OBJECT: u16 = 0x100B;
const OP_SEND_OBJECT_INFO: u16 = 0x100C;
const OP_SEND_OBJECT: u16 = 0x100D;
const OP_RESET_DEVICE: u16 = 0x1010;
const OP_GET_DEVICE_PROP_DESC: u16 = 0x1014;
const OP_GET_DEVICE_PROP_VALUE: u16 = 0x1015;
const OP_SET_DEVICE_PROP_VALUE: u16 = 0x1016;
const OP_GET_PARTIAL_OBJECT: u16 = 0x101B;

const RC_OK: u16 = 0x2001;
const RC_GENERAL_ERROR: u16 = 0x2002;
const RC_OP_NOT_SUPPORTED: u16 = 0x2005;
const RC_INVALID_STORAGE: u16 = 0x2008;
const RC_INVALID_HANDLE: u16 = 0x2009;
const RC_DEVPROP_NOT_SUPPORTED: u16 = 0x200A;
const RC_ACCESS_DENIED: u16 = 0x200F;
const RC_INVALID_PARENT: u16 = 0x201A;
const RC_INVALID_PARAM: u16 = 0x201D;
const RC_SESSION_ALREADY: u16 = 0x201E;

const FMT_FOLDER: u16 = 0x3001;
const FMT_UNDEF: u16 = 0x3000;

const FFS_DESCRIPTORS_MAGIC: u32 = 1;
const FFS_STRINGS_MAGIC: u32 = 2;
const FFS_UNBIND: u8 = 1;
const FFS_ENABLE: u8 = 2;
const FFS_DISABLE: u8 = 3;
const FFS_SETUP: u8 = 4;

fn log(msg: &str) {
    eprintln!("{msg}");
}

fn log_ts(msg: &str) {
    // Monotonic seconds prefix like the legacy responder's transfer log.
    let mut ts: libc::timespec = unsafe { std::mem::zeroed() };
    // SAFETY: clock_gettime fills the timespec.
    unsafe {
        libc::clock_gettime(libc::CLOCK_MONOTONIC, &mut ts);
    }
    eprintln!("[{}.{:03}] {}", ts.tv_sec, ts.tv_nsec / 1_000_000, msg);
}

fn rd16(p: &[u8], off: usize) -> u16 {
    u16::from_le_bytes([p[off], p[off + 1]])
}

fn rd32(p: &[u8], off: usize) -> u32 {
    u32::from_le_bytes([p[off], p[off + 1], p[off + 2], p[off + 3]])
}

fn wr16(p: &mut [u8], off: usize, v: u16) {
    p[off..off + 2].copy_from_slice(&v.to_le_bytes());
}

fn wr32(p: &mut [u8], off: usize, v: u32) {
    p[off..off + 4].copy_from_slice(&v.to_le_bytes());
}

fn push_u16(v: &mut Vec<u8>, x: u16) {
    v.extend_from_slice(&x.to_le_bytes());
}

fn push_u32(v: &mut Vec<u8>, x: u32) {
    v.extend_from_slice(&x.to_le_bytes());
}

/* ---------------- MTP string helpers ---------------- */

/// MTP string: u8 length (UTF-16 code units + NUL), UTF-16LE + NUL.
fn push_mtp_str(out: &mut Vec<u8>, s: &str) {
    let start = out.len();
    out.push(0);
    let mut units: Vec<u16> = Vec::new();
    for ch in s.chars() {
        let mut buf = [0u16; 2];
        for u in ch.encode_utf16(&mut buf) {
            units.push(*u);
        }
    }
    if units.len() > 254 {
        units.truncate(254);
    }
    for u in &units {
        out.extend_from_slice(&u.to_le_bytes());
    }
    out.extend_from_slice(&[0, 0]);
    out[start] = (units.len() as u8) + 1;
}

/// Parses an MTP string at `p[off..]`, returning UTF-8 text.
fn get_mtp_str(p: &[u8], off: usize) -> String {
    if off >= p.len() {
        return String::new();
    }
    let n = p[off] as usize;
    let avail = p.len() - off - 1;
    let mut units = Vec::with_capacity(n);
    for i in 0..n {
        let o = off + 1 + 2 * i;
        if o + 2 > p.len() || 2 * i >= avail {
            break;
        }
        let u = rd16(p, o);
        if u == 0 {
            break;
        }
        units.push(u);
    }
    let mut out = String::new();
    let mut i = 0;
    while i < units.len() {
        let u = units[i];
        let cp = if (0xD800..0xDC00).contains(&u) && i + 1 < units.len() {
            let lo = units[i + 1];
            if (0xDC00..0xE000).contains(&lo) {
                i += 1;
                0x10000 + (((u as u32 - 0xD800) << 10) | (lo as u32 - 0xDC00))
            } else {
                0xFFFD
            }
        } else if (0xDC00..0xE000).contains(&u) {
            0xFFFD
        } else {
            u as u32
        };
        if let Some(ch) = char::from_u32(cp) {
            out.push(ch);
        }
        i += 1;
    }
    // Keep within the legacy 127-byte name buffer, on a char boundary.
    while out.len() > 127 {
        out.pop();
    }
    out
}

fn format_of(name: &str, isdir: bool) -> u16 {
    if isdir {
        return FMT_FOLDER;
    }
    let Some(dot) = name.rfind('.') else {
        return FMT_UNDEF;
    };
    let ext = name[dot + 1..].to_ascii_lowercase();
    match ext.as_str() {
        "mp3" | "wav" | "ogg" => 0x3009,
        "jpg" | "jpeg" => 0x3801,
        "png" => 0x380B,
        "txt" | "md" | "log" => 0x3004,
        "mp4" => 0x300B,
        "pdf" => 0x3005,
        _ => FMT_UNDEF,
    }
}

fn fmt_date(secs: i64) -> String {
    // SAFETY: localtime_r writes into our zeroed tm and the pointer is valid.
    let mut tm: libc::tm = unsafe { std::mem::zeroed() };
    let t = secs as _;
    let ok = unsafe { !libc::localtime_r(&t, &mut tm).is_null() };
    if !ok {
        return "19700101T000000".to_string();
    }
    format!(
        "{:04}{:02}{:02}T{:02}{:02}{:02}",
        tm.tm_year + 1900,
        tm.tm_mon + 1,
        tm.tm_mday,
        tm.tm_hour,
        tm.tm_min,
        tm.tm_sec
    )
}

/* ---------------- IN writer worker (FunctionFS deadlock avoidance) ---------------- */

struct Writer {
    tx: mpsc::Sender<Vec<u8>>,
    stop: Arc<AtomicBool>,
    handle: Option<JoinHandle<()>>,
}

impl Writer {
    fn spawn(fd: RawFd) -> io::Result<Self> {
        let stop = Arc::new(AtomicBool::new(false));
        let stop2 = stop.clone();
        let (tx, rx) = mpsc::channel::<Vec<u8>>();
        let handle = thread::spawn(move || {
            // SAFETY: fd is the FunctionFS ep2 handle opened by the main thread;
            // ownership moves into this worker until it exits.
            let file = unsafe { File::from_raw_fd(fd) };
            let raw = file.as_raw_fd();
            while let Ok(buf) = rx.recv() {
                if stop2.load(Ordering::Relaxed) {
                    break;
                }
                if buf.is_empty() {
                    // Zero-length packet terminates IN transfers whose length
                    // is a multiple of the bulk packet size.
                    // SAFETY: valid (zero-length) write to our ep2 fd.
                    unsafe {
                        libc::write(raw, b"\0".as_ptr() as *const libc::c_void, 0);
                    }
                    continue;
                }
                let mut done = 0usize;
                let mut tries = 0u32;
                while done < buf.len() && !stop2.load(Ordering::Relaxed) {
                    let mut pfd = libc::pollfd {
                        fd: raw,
                        events: libc::POLLOUT,
                        revents: 0,
                    };
                    // SAFETY: one valid pollfd.
                    let pr = unsafe { libc::poll(&mut pfd, 1, 200) };
                    if pr < 0 {
                        let e = io::Error::last_os_error();
                        if e.kind() == io::ErrorKind::Interrupted {
                            continue;
                        }
                        tries += 1;
                        if tries > 50 {
                            break;
                        }
                        continue;
                    }
                    if pr == 0 {
                        tries += 1;
                        if tries > 50 {
                            break;
                        }
                        continue;
                    }
                    // SAFETY: buffer slice is valid for the remaining length.
                    let n = unsafe {
                        libc::write(
                            raw,
                            buf[done..].as_ptr() as *const libc::c_void,
                            buf.len() - done,
                        )
                    };
                    if n < 0 {
                        let e = io::Error::last_os_error();
                        if e.kind() == io::ErrorKind::Interrupted {
                            continue;
                        }
                        tries += 1;
                        if tries > 50 {
                            break;
                        }
                        continue;
                    }
                    if n == 0 {
                        tries += 1;
                        if tries > 50 {
                            break;
                        }
                        continue;
                    }
                    done += n as usize;
                }
            }
            // Dropping `file` closes ep2.
        });
        Ok(Writer {
            tx,
            stop,
            handle: Some(handle),
        })
    }

    fn send(&self, data: Vec<u8>) -> bool {
        self.tx.send(data).is_ok()
    }

    fn shutdown(mut self) {
        self.stop.store(true, Ordering::Relaxed);
        drop(self.tx);
        if let Some(h) = self.handle.take() {
            let _ = h.join();
        }
    }
}

/* ---------------- responder state ---------------- */

#[derive(Clone)]
struct Obj {
    handle: u32,
    path: PathBuf,
    isdir: bool,
}

struct Mtp {
    root: PathBuf,
    objs: Vec<Obj>,
    next_handle: u32,
    session_open: bool,
    pending_ok: bool,
    pending_path: PathBuf,
    pending_handle: u32,
    // transport
    mode_ffs: bool,
    pipe_in: Option<File>,
    pipe_out: Option<File>,
    ffs_ep0: RawFd,
    ffs_out: RawFd,
    ffs_evt: RawFd,
    writer: Option<Writer>,
    rxbuf: Vec<u8>,
    rxlen: usize,
    rxpos: usize,
    ep_gone: bool,
}

fn open_fd(path: &str, flags: i32) -> io::Result<RawFd> {
    let c = CString::new(path).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
    // SAFETY: valid NUL-terminated path; returns an owned descriptor.
    let fd = unsafe { libc::open(c.as_ptr(), flags | libc::O_CLOEXEC) };
    if fd < 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(fd)
    }
}

fn close_fd(fd: &mut RawFd) {
    if *fd >= 0 {
        // SAFETY: fd is owned by this transport.
        unsafe {
            libc::close(*fd);
        }
        *fd = -1;
    }
}

fn write_all_fd(fd: RawFd, mut buf: &[u8]) -> io::Result<()> {
    while !buf.is_empty() {
        // SAFETY: valid slice pointer/length for the owned fd.
        let n = unsafe { libc::write(fd, buf.as_ptr() as *const libc::c_void, buf.len()) };
        if n < 0 {
            let e = io::Error::last_os_error();
            if e.kind() == io::ErrorKind::Interrupted {
                continue;
            }
            return Err(e);
        }
        if n == 0 {
            return Err(io::Error::new(
                io::ErrorKind::WriteZero,
                "short FunctionFS write",
            ));
        }
        buf = &buf[n as usize..];
    }
    Ok(())
}

fn ep_wait(fd: RawFd, for_write: bool) -> i32 {
    let mut pfd = libc::pollfd {
        fd,
        events: if for_write {
            libc::POLLOUT
        } else {
            libc::POLLIN
        },
        revents: 0,
    };
    // SAFETY: one valid pollfd, 10 s timeout like the legacy ep_wait().
    let r = unsafe { libc::poll(&mut pfd, 1, 10_000) };
    if r > 0 {
        1
    } else if r == 0 {
        0
    } else {
        -1
    }
}

impl Mtp {
    fn new(root: PathBuf) -> Self {
        Mtp {
            root,
            objs: Vec::new(),
            next_handle: 2,
            session_open: false,
            pending_ok: false,
            pending_path: PathBuf::new(),
            pending_handle: 0,
            mode_ffs: false,
            pipe_in: None,
            pipe_out: None,
            ffs_ep0: -1,
            ffs_out: -1,
            ffs_evt: -1,
            writer: None,
            rxbuf: vec![0u8; 262_144],
            rxlen: 0,
            rxpos: 0,
            ep_gone: false,
        }
    }

    /* ---------------- transport ---------------- */

    fn io_read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        if !self.mode_ffs {
            let inp = self
                .pipe_in
                .as_mut()
                .ok_or_else(|| io::Error::from(io::ErrorKind::NotConnected))?;
            loop {
                match inp.read(buf) {
                    Ok(n) => return Ok(n),
                    Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                    Err(e) => return Err(e),
                }
            }
        }
        let mut done = 0usize;
        while done < buf.len() {
            if self.rxpos >= self.rxlen {
                let mut guard = 0u32;
                loop {
                    if ep_wait(self.ffs_out, false) <= 0 {
                        log("io_read: ep1 not readable (timeout/err)");
                        return if done > 0 {
                            Ok(done)
                        } else {
                            Err(io::Error::new(io::ErrorKind::TimedOut, "ep1 wait"))
                        };
                    }
                    // SAFETY: rxbuf is owned and large enough for one packet.
                    let r = unsafe {
                        libc::read(
                            self.ffs_out,
                            self.rxbuf.as_mut_ptr() as *mut libc::c_void,
                            self.rxbuf.len(),
                        )
                    };
                    if r < 0 {
                        let e = io::Error::last_os_error();
                        if e.kind() == io::ErrorKind::Interrupted {
                            continue;
                        }
                        log(&format!(
                            "io_read: read={r} errno={}",
                            e.raw_os_error().unwrap_or(0)
                        ));
                        if e.raw_os_error() == Some(libc::ENODEV)
                            || e.raw_os_error() == Some(libc::EIO)
                        {
                            self.ep_gone = true;
                        }
                        return if done > 0 { Ok(done) } else { Err(e) };
                    }
                    if r == 0 {
                        // ZLP: transfer boundary, not EOF.
                        guard += 1;
                        if guard > 1000 {
                            log("io_read: too many zero-length packets");
                            return Err(io::Error::new(io::ErrorKind::InvalidData, "too many ZLP"));
                        }
                        continue;
                    }
                    self.rxlen = r as usize;
                    self.rxpos = 0;
                    break;
                }
            }
            let take = (self.rxlen - self.rxpos).min(buf.len() - done);
            buf[done..done + take].copy_from_slice(&self.rxbuf[self.rxpos..self.rxpos + take]);
            self.rxpos += take;
            done += take;
        }
        Ok(done)
    }

    fn read_exact_bytes(&mut self, buf: &mut [u8]) -> io::Result<()> {
        let mut done = 0usize;
        while done < buf.len() {
            let r = self.io_read(&mut buf[done..])?;
            if r == 0 {
                return Err(io::Error::new(io::ErrorKind::UnexpectedEof, "mtp eof"));
            }
            done += r;
        }
        Ok(())
    }

    fn io_write(&mut self, buf: &[u8]) -> io::Result<()> {
        if self.mode_ffs {
            let w = self
                .writer
                .as_ref()
                .ok_or_else(|| io::Error::from(io::ErrorKind::NotConnected))?;
            if !w.send(buf.to_vec()) {
                return Err(io::Error::new(io::ErrorKind::BrokenPipe, "writer stopped"));
            }
            return Ok(());
        }
        let out = self
            .pipe_out
            .as_mut()
            .ok_or_else(|| io::Error::from(io::ErrorKind::NotConnected))?;
        out.write_all(buf)?;
        out.flush()
    }

    fn io_write_end(&mut self, total: usize) {
        if self.mode_ffs && total > 0 && total % BULK == 0 {
            if let Some(w) = self.writer.as_ref() {
                let _ = w.send(Vec::new());
            }
        }
    }

    fn respond(&mut self, code: u16, tid: u32, params: &[u32]) -> io::Result<()> {
        let mut h = [0u8; 12 + 5 * 4];
        let n = params.len().min(5);
        wr32(&mut h, 0, (12 + 4 * n) as u32);
        wr16(&mut h, 4, CT_RESPONSE);
        wr16(&mut h, 6, code);
        wr32(&mut h, 8, tid);
        for (i, p) in params.iter().take(n).enumerate() {
            wr32(&mut h, 12 + 4 * i, *p);
        }
        self.io_write(&h[..12 + 4 * n])?;
        self.io_write_end(12 + 4 * n);
        Ok(())
    }

    fn data_header(&mut self, len: u32, code: u16, tid: u32) -> io::Result<()> {
        let mut h = [0u8; 12];
        wr32(&mut h, 0, len + 12);
        wr16(&mut h, 4, CT_DATA);
        wr16(&mut h, 6, code);
        wr32(&mut h, 8, tid);
        self.io_write(&h)
    }

    fn data_all(&mut self, payload: &[u8], code: u16, tid: u32) -> io::Result<()> {
        self.data_header(payload.len() as u32, code, tid)?;
        if !payload.is_empty() {
            self.io_write(payload)?;
        }
        self.io_write_end(12 + payload.len());
        Ok(())
    }

    /* ---------------- object table ---------------- */

    fn handle_for(&mut self, path: &Path, isdir: bool) -> u32 {
        if let Some(o) = self.objs.iter().find(|o| o.path == path) {
            return o.handle;
        }
        if self.objs.len() >= MAX_OBJ {
            return 0;
        }
        let h = self.next_handle;
        self.next_handle += 1;
        self.objs.push(Obj {
            handle: h,
            path: path.to_path_buf(),
            isdir,
        });
        h
    }

    fn obj_by_handle(&self, h: u32) -> Option<Obj> {
        self.objs.iter().find(|o| o.handle == h).cloned()
    }

    fn drop_handle(&mut self, h: u32) {
        self.objs.retain(|o| o.handle != h);
    }

    fn parent_of(&mut self, path: &Path) -> u32 {
        let Some(parent) = path.parent() else {
            return ROOT_HANDLE;
        };
        if parent == self.root || parent.as_os_str().is_empty() {
            return ROOT_HANDLE;
        }
        self.handle_for(parent, true)
    }

    /* ---------------- datasets ---------------- */

    fn devinfo(&self) -> Vec<u8> {
        let mut p = Vec::with_capacity(256);
        push_u16(&mut p, 100);
        push_u32(&mut p, 6);
        push_u16(&mut p, 100);
        push_mtp_str(&mut p, "microsoft.com: 1.0;");
        push_u16(&mut p, 0);
        let ops: [u16; 17] = [
            OP_GET_DEVICE_INFO,
            OP_OPEN_SESSION,
            OP_CLOSE_SESSION,
            OP_GET_STORAGE_IDS,
            OP_GET_STORAGE_INFO,
            OP_GET_NUM_OBJECTS,
            OP_GET_OBJECT_HANDLES,
            OP_GET_OBJECT_INFO,
            OP_GET_OBJECT,
            OP_DELETE_OBJECT,
            OP_SEND_OBJECT_INFO,
            OP_SEND_OBJECT,
            OP_RESET_DEVICE,
            OP_GET_DEVICE_PROP_DESC,
            OP_GET_DEVICE_PROP_VALUE,
            OP_SET_DEVICE_PROP_VALUE,
            OP_GET_PARTIAL_OBJECT,
        ];
        push_u32(&mut p, ops.len() as u32);
        for op in ops {
            push_u16(&mut p, op);
        }
        push_u32(&mut p, 0); // events
        push_u32(&mut p, 1); // device props
        push_u16(&mut p, 0x5001);
        push_u32(&mut p, 2); // capture formats
        push_u16(&mut p, FMT_UNDEF);
        push_u16(&mut p, FMT_FOLDER);
        push_u32(&mut p, 2); // playback formats
        push_u16(&mut p, FMT_UNDEF);
        push_u16(&mut p, FMT_FOLDER);
        push_mtp_str(&mut p, "NovaLinux");
        push_mtp_str(&mut p, "NovaLinux violet");
        push_mtp_str(&mut p, "1.0");
        push_mtp_str(&mut p, "0123456789ABCDEF");
        p
    }

    fn storage_info(&self) -> Vec<u8> {
        let mut p = Vec::with_capacity(128);
        let mut cap = 0u64;
        let mut fre = 0u64;
        if let Ok(cpath) = CString::new(self.root.as_os_str().as_bytes()) {
            // SAFETY: valid path; zeroed statvfs is fully initialized on success.
            let mut sv: libc::statvfs = unsafe { std::mem::zeroed() };
            let rc = unsafe { libc::statvfs(cpath.as_ptr(), &mut sv) };
            if rc == 0 {
                cap = (sv.f_blocks as u64).saturating_mul(sv.f_frsize as u64);
                fre = (sv.f_bavail as u64).saturating_mul(sv.f_frsize as u64);
            }
        }
        push_u16(&mut p, 2);
        push_u16(&mut p, 2);
        push_u16(&mut p, 0);
        push_u32(&mut p, cap as u32);
        push_u32(&mut p, (cap >> 32) as u32);
        push_u32(&mut p, fre as u32);
        push_u32(&mut p, (fre >> 32) as u32);
        push_u32(&mut p, 0xFFFF_FFFF);
        push_mtp_str(&mut p, "Bộ nhớ trong");
        push_mtp_str(&mut p, "NovaLinux");
        p
    }

    fn object_info(&mut self, handle: u32, meta: &fs::Metadata, path: &Path) -> Vec<u8> {
        use std::os::unix::fs::MetadataExt;
        let name = path
            .file_name()
            .map(|s| s.to_string_lossy().into_owned())
            .unwrap_or_default();
        let isdir = meta.is_dir();
        let parent = if handle == ROOT_HANDLE {
            0
        } else {
            self.parent_of(path)
        };
        let mut p = Vec::with_capacity(256);
        push_u32(&mut p, STORAGE_ID);
        push_u16(&mut p, format_of(&name, isdir));
        push_u16(&mut p, 0); // protection
        push_u32(&mut p, if isdir { 0 } else { meta.size() as u32 });
        push_u16(&mut p, 0); // thumb format
        push_u32(&mut p, 0); // thumb size
        push_u32(&mut p, 0); // thumb w
        push_u32(&mut p, 0); // thumb h
        push_u32(&mut p, 0); // image w
        push_u32(&mut p, 0); // image h
        push_u32(&mut p, 0); // depth
        push_u32(&mut p, parent);
        push_u16(&mut p, if isdir { 1 } else { 0 });
        push_u32(&mut p, 0); // association desc
        push_u32(&mut p, 0); // sequence
        push_mtp_str(&mut p, &name);
        let d = fmt_date(meta.mtime());
        push_mtp_str(&mut p, &d);
        push_mtp_str(&mut p, &d);
        push_mtp_str(&mut p, "");
        p
    }

    /* ---------------- operations ---------------- */

    fn stream_file(
        &mut self,
        f: &mut File,
        len: u32,
        total: u32,
        code: u16,
        tid: u32,
    ) -> io::Result<()> {
        self.data_header(total, code, tid)?;
        let mut remaining = len as usize;
        while remaining > 0 {
            let want = remaining.min(CHUNK);
            let mut chunk = vec![0u8; want];
            let mut got = 0usize;
            while got < want {
                match f.read(&mut chunk[got..]) {
                    Ok(0) => break,
                    Ok(n) => got += n,
                    Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                    Err(e) => return Err(e),
                }
            }
            if got == 0 {
                break;
            }
            self.io_write(&chunk[..got])?;
            remaining -= got;
        }
        self.io_write_end(12 + total as usize);
        Ok(())
    }

    fn op_get_object(&mut self, handle: u32, tid: u32) -> io::Result<()> {
        let Some(o) = self.obj_by_handle(handle) else {
            return self.respond(RC_INVALID_HANDLE, tid, &[]);
        };
        if o.isdir {
            return self.respond(RC_INVALID_HANDLE, tid, &[]);
        }
        let Ok(mut f) = File::open(&o.path) else {
            return self.respond(RC_ACCESS_DENIED, tid, &[]);
        };
        let Ok(meta) = f.metadata() else {
            return self.respond(RC_ACCESS_DENIED, tid, &[]);
        };
        let size = meta.len() as u32;
        self.stream_file(&mut f, size, size, OP_GET_OBJECT, tid)?;
        self.respond(RC_OK, tid, &[])
    }

    fn op_get_partial(&mut self, handle: u32, off: u32, cnt: u32, tid: u32) -> io::Result<()> {
        let Some(o) = self.obj_by_handle(handle) else {
            return self.respond(RC_INVALID_HANDLE, tid, &[]);
        };
        if o.isdir {
            return self.respond(RC_INVALID_HANDLE, tid, &[]);
        }
        let Ok(mut f) = File::open(&o.path) else {
            return self.respond(RC_ACCESS_DENIED, tid, &[]);
        };
        let Ok(meta) = f.metadata() else {
            return self.respond(RC_ACCESS_DENIED, tid, &[]);
        };
        let size = meta.len() as u32;
        let avail = if off < size { size - off } else { 0 };
        let cnt = cnt.min(avail);
        let _ = f.seek(SeekFrom::Start(off as u64));
        self.stream_file(&mut f, cnt, cnt, OP_GET_PARTIAL_OBJECT, tid)?;
        self.respond(RC_OK, tid, &[])
    }

    fn op_object_handles(
        &mut self,
        storage: u32,
        _format: u16,
        parent: u32,
        tid: u32,
    ) -> io::Result<()> {
        if storage != STORAGE_ID {
            return self.respond(RC_INVALID_STORAGE, tid, &[]);
        }
        let dir = if parent != 0 && parent != 0xFFFF_FFFF && parent != ROOT_HANDLE {
            let Some(o) = self.obj_by_handle(parent) else {
                return self.respond(RC_INVALID_HANDLE, tid, &[]);
            };
            if !o.isdir {
                return self.respond(RC_INVALID_HANDLE, tid, &[]);
            }
            o.path
        } else {
            self.root.clone()
        };
        let rd = match fs::read_dir(&dir) {
            Ok(rd) => rd,
            Err(_) => return self.respond(RC_ACCESS_DENIED, tid, &[]),
        };
        let mut hs: Vec<u32> = Vec::new();
        for entry in rd.filter_map(Result::ok) {
            if hs.len() >= 256 {
                break;
            }
            let path = entry.path();
            let Ok(meta) = fs::metadata(&path) else {
                continue;
            };
            hs.push(self.handle_for(&path, meta.is_dir()));
        }
        let mut payload = Vec::with_capacity(4 + 4 * hs.len());
        push_u32(&mut payload, hs.len() as u32);
        for h in &hs {
            push_u32(&mut payload, *h);
        }
        self.data_all(&payload, OP_GET_OBJECT_HANDLES, tid)?;
        self.respond(RC_OK, tid, &[hs.len() as u32])
    }

    fn op_send_object_info(
        &mut self,
        storage: u32,
        parent: u32,
        tid: u32,
        d: &[u8],
    ) -> io::Result<()> {
        if storage != STORAGE_ID {
            return self.respond(RC_INVALID_STORAGE, tid, &[]);
        }
        let dir = if parent != 0 && parent != 0xFFFF_FFFF && parent != ROOT_HANDLE {
            let Some(o) = self.obj_by_handle(parent) else {
                return self.respond(RC_INVALID_PARENT, tid, &[]);
            };
            if !o.isdir {
                return self.respond(RC_INVALID_PARENT, tid, &[]);
            }
            o.path
        } else {
            self.root.clone()
        };
        if d.len() < 52 {
            return self.respond(RC_INVALID_PARAM, tid, &[]);
        }
        let name = get_mtp_str(d, 52);
        if name.is_empty() {
            return self.respond(RC_INVALID_PARAM, tid, &[]);
        }
        if name.contains('/') || name.contains('\\') || name == "." || name == ".." {
            return self.respond(RC_INVALID_PARAM, tid, &[]);
        }
        let path = dir.join(&name);
        self.pending_path = path.clone();
        let fmt = rd16(d, 4);
        if fmt == FMT_FOLDER {
            match fs::symlink_metadata(&path) {
                Ok(meta) => {
                    if !meta.is_dir() {
                        return self.respond(RC_INVALID_PARAM, tid, &[]);
                    }
                }
                Err(_) => {
                    let cpath = match CString::new(path.as_os_str().as_bytes()) {
                        Ok(c) => c,
                        Err(_) => return self.respond(RC_INVALID_PARAM, tid, &[]),
                    };
                    // SAFETY: valid NUL-terminated path.
                    if unsafe { libc::mkdir(cpath.as_ptr(), 0o755) } != 0 {
                        log(&format!(
                            "sendobj-info: mkdir failed path={} errno={}",
                            path.display(),
                            io::Error::last_os_error()
                        ));
                        return self.respond(RC_ACCESS_DENIED, tid, &[]);
                    }
                }
            }
            let fh = self.handle_for(&path, true);
            if fh == 0 {
                return self.respond(RC_GENERAL_ERROR, tid, &[]);
            }
            self.pending_ok = false;
            return self.respond(RC_OK, tid, &[storage, parent, fh]);
        }
        let ph = self.handle_for(&path, false);
        self.pending_handle = ph;
        self.pending_ok = true;
        self.respond(RC_OK, tid, &[storage, parent, ph])
    }

    fn op_send_object_data(&mut self, len: u32) -> io::Result<()> {
        let mut f = File::create(&self.pending_path).ok();
        let mut left = len as usize;
        let mut buf = vec![0u8; CHUNK.min(len.max(1) as usize)];
        if f.is_none() {
            // Response already sent; drain the host data phase to stay in sync.
            while left > 0 {
                let want = left.min(CHUNK);
                let Ok(r) = self.io_read(&mut buf[..want]) else {
                    break;
                };
                if r == 0 {
                    break;
                }
                left -= r;
            }
            self.pending_ok = false;
            return Ok(());
        }
        while left > 0 {
            let want = left.min(CHUNK);
            let r = match self.io_read(&mut buf[..want]) {
                Ok(0) | Err(_) => break,
                Ok(n) => n,
            };
            if let Some(file) = f.as_mut() {
                file.write_all(&buf[..r])?;
            }
            left -= r;
        }
        self.pending_ok = false;
        Ok(())
    }

    fn op_delete(&mut self, handle: u32, tid: u32) -> io::Result<()> {
        let Some(o) = self.obj_by_handle(handle) else {
            return self.respond(RC_INVALID_HANDLE, tid, &[]);
        };
        if handle == ROOT_HANDLE {
            return self.respond(RC_INVALID_HANDLE, tid, &[]);
        }
        let rc = if o.isdir {
            fs::remove_dir(&o.path)
        } else {
            fs::remove_file(&o.path)
        };
        if rc.is_err() {
            return self.respond(RC_ACCESS_DENIED, tid, &[]);
        }
        self.drop_handle(handle);
        self.respond(RC_OK, tid, &[])
    }

    fn op_get_object_info(&mut self, handle: u32, tid: u32) -> io::Result<()> {
        let Some(o) = self.obj_by_handle(handle) else {
            return self.respond(RC_INVALID_HANDLE, tid, &[]);
        };
        let Ok(meta) = fs::metadata(&o.path) else {
            return self.respond(RC_INVALID_HANDLE, tid, &[]);
        };
        let payload = self.object_info(handle, &meta, &o.path);
        self.data_all(&payload, OP_GET_OBJECT_INFO, tid)?;
        self.respond(RC_OK, tid, &[])
    }

    fn op_get_device_prop_desc(&mut self, prop: u16, tid: u32) -> io::Result<()> {
        if prop != 0x5001 {
            return self.respond(RC_DEVPROP_NOT_SUPPORTED, tid, &[]);
        }
        let cap = fs::read_to_string("/sys/class/power_supply/battery/capacity")
            .ok()
            .and_then(|s| s.trim().parse::<i32>().ok())
            .unwrap_or(0)
            .clamp(0, 100) as u8;
        let mut p = Vec::with_capacity(32);
        push_u16(&mut p, prop);
        push_u16(&mut p, 0x0001); // type u8
        p.push(0); // get only
        p.push(cap);
        push_u32(&mut p, 0); // factory default
        push_u32(&mut p, 100); // current
        p.push(0); // form: none
        self.data_all(&p, OP_GET_DEVICE_PROP_DESC, tid)?;
        self.respond(RC_OK, tid, &[])
    }

    fn dispatch(&mut self, op: u16, tid: u32, p: &[u32]) -> io::Result<()> {
        log(&format!("op {op:04x} tid {tid} np {}", p.len()));
        match op {
            OP_GET_DEVICE_INFO => {
                let payload = self.devinfo();
                self.data_all(&payload, OP_GET_DEVICE_INFO, tid)?;
                self.respond(RC_OK, tid, &[])
            }
            OP_OPEN_SESSION => {
                if self.session_open {
                    return self.respond(RC_SESSION_ALREADY, tid, &[]);
                }
                self.session_open = true;
                self.respond(RC_OK, tid, &[])
            }
            OP_CLOSE_SESSION => {
                self.session_open = false;
                self.respond(RC_OK, tid, &[])
            }
            OP_GET_STORAGE_IDS => {
                let ids: [u32; 2] = [1, STORAGE_ID];
                let mut payload = Vec::with_capacity(8);
                push_u32(&mut payload, ids[0]);
                push_u32(&mut payload, ids[1]);
                self.data_all(&payload, OP_GET_STORAGE_IDS, tid)?;
                self.respond(RC_OK, tid, &[])
            }
            OP_GET_STORAGE_INFO => {
                if p.first().copied() != Some(STORAGE_ID) {
                    return self.respond(RC_INVALID_STORAGE, tid, &[]);
                }
                let payload = self.storage_info();
                self.data_all(&payload, OP_GET_STORAGE_INFO, tid)?;
                self.respond(RC_OK, tid, &[])
            }
            OP_GET_NUM_OBJECTS => {
                if p.len() < 3 {
                    return self.respond(RC_INVALID_PARAM, tid, &[]);
                }
                if p[0] != STORAGE_ID {
                    return self.respond(RC_INVALID_STORAGE, tid, &[]);
                }
                let dir = if p[2] != 0 && p[2] != 0xFFFF_FFFF && p[2] != ROOT_HANDLE {
                    let Some(o) = self.obj_by_handle(p[2]) else {
                        return self.respond(RC_INVALID_HANDLE, tid, &[]);
                    };
                    if !o.isdir {
                        return self.respond(RC_INVALID_HANDLE, tid, &[]);
                    }
                    o.path
                } else {
                    self.root.clone()
                };
                let mut n = 0u32;
                if let Ok(rd) = fs::read_dir(&dir) {
                    for e in rd.filter_map(Result::ok) {
                        if fs::metadata(e.path()).is_ok() {
                            n += 1;
                        }
                    }
                }
                self.respond(RC_OK, tid, &[n])
            }
            OP_GET_OBJECT_HANDLES => {
                if p.len() < 3 {
                    return self.respond(RC_INVALID_PARAM, tid, &[]);
                }
                self.op_object_handles(p[0], p[1] as u16, p[2], tid)
            }
            OP_GET_OBJECT_INFO => {
                if p.is_empty() {
                    return self.respond(RC_INVALID_PARAM, tid, &[]);
                }
                self.op_get_object_info(p[0], tid)
            }
            OP_GET_OBJECT => {
                if p.is_empty() {
                    return self.respond(RC_INVALID_PARAM, tid, &[]);
                }
                self.op_get_object(p[0], tid)
            }
            OP_GET_PARTIAL_OBJECT => {
                if p.len() < 3 {
                    return self.respond(RC_INVALID_PARAM, tid, &[]);
                }
                self.op_get_partial(p[0], p[1], p[2], tid)
            }
            OP_DELETE_OBJECT => {
                if p.is_empty() {
                    return self.respond(RC_INVALID_PARAM, tid, &[]);
                }
                self.op_delete(p[0], tid)
            }
            OP_SEND_OBJECT_INFO => {
                if p.len() < 2 {
                    return self.respond(RC_INVALID_PARAM, tid, &[]);
                }
                let mut h = [0u8; 12];
                self.read_exact_bytes(&mut h)?;
                let mut len = rd32(&h, 0).wrapping_sub(12) as usize;
                if len > 4096 {
                    len = 4096;
                }
                let mut data = vec![0u8; len];
                self.read_exact_bytes(&mut data)?;
                self.op_send_object_info(p[0], p[1], tid, &data)
            }
            OP_SEND_OBJECT => {
                let handle = p.first().copied().unwrap_or(self.pending_handle);
                let target = self.obj_by_handle(handle);
                if !self.pending_ok || handle != self.pending_handle {
                    if let Some(t) = target {
                        if t.isdir {
                            log(&format!(
                                "sendobj: folder handle={handle} accepted without pending file"
                            ));
                            return self.respond(RC_OK, tid, &[]);
                        }
                    }
                    log(&format!(
                        "sendobj: invalid handle={handle} pending={} ok={}",
                        self.pending_handle, self.pending_ok
                    ));
                    return self.respond(RC_INVALID_HANDLE, tid, &[]);
                }
                self.respond(RC_OK, tid, &[])?;
                let mut h = [0u8; 12];
                self.read_exact_bytes(&mut h)?;
                let total = rd32(&h, 0);
                if total < 12 {
                    return Err(io::Error::new(
                        io::ErrorKind::InvalidData,
                        "short data header",
                    ));
                }
                log_ts(&format!("sendobj: data header len={}", total - 12));
                self.op_send_object_data(total - 12)?;
                log_ts("sendobj: data phase done");
                Ok(())
            }
            OP_RESET_DEVICE => {
                self.session_open = false;
                self.respond(RC_OK, tid, &[])
            }
            OP_GET_DEVICE_PROP_DESC => {
                if p.is_empty() {
                    return self.respond(RC_INVALID_PARAM, tid, &[]);
                }
                self.op_get_device_prop_desc(p[0] as u16, tid)
            }
            OP_GET_DEVICE_PROP_VALUE | OP_SET_DEVICE_PROP_VALUE => {
                self.respond(RC_DEVPROP_NOT_SUPPORTED, tid, &[])
            }
            _ => self.respond(RC_OP_NOT_SUPPORTED, tid, &[]),
        }
    }

    fn step(&mut self) -> io::Result<()> {
        let mut h = [0u8; 12];
        self.read_exact_bytes(&mut h)?;
        let len = rd32(&h, 0);
        let ctype = rd16(&h, 4);
        let code = rd16(&h, 6);
        let tid = rd32(&h, 8);
        if ctype != CT_COMMAND || len < 12 || len > 4096 {
            log(&format!("mtp: bad container type {ctype} len {len}"));
            return Err(io::Error::new(io::ErrorKind::InvalidData, "bad container"));
        }
        let plen = (len - 12) as usize;
        let mut cmdbuf = vec![0u8; plen];
        if plen > 0 {
            self.read_exact_bytes(&mut cmdbuf)?;
        }
        let np = (plen / 4).min(5);
        let mut params = [0u32; 5];
        for i in 0..np {
            params[i] = rd32(&cmdbuf, i * 4);
        }
        self.dispatch(code, tid, &params[..np])
    }

    fn pipe_loop(&mut self) {
        while self.step().is_ok() {}
    }

    /* ---------------- FunctionFS transport ---------------- */

    fn write_descriptors(&self, ep0: RawFd) -> io::Result<()> {
        let mut buf: Vec<u8> = Vec::with_capacity(128);
        push_u32(&mut buf, FFS_DESCRIPTORS_MAGIC);
        push_u32(&mut buf, 0); // length patched below
        push_u32(&mut buf, 4); // fs_count
        push_u32(&mut buf, 4); // hs_count
        for hs in 0..2 {
            let speed: u16 = if hs == 1 { 512 } else { 64 };
            buf.extend_from_slice(&[9, 4, 0, 0, 3, 6, 1, 1, 0]);
            for (ep, attr, mps, interval) in [
                (0x01u8, 2u8, speed, 0u8),
                (0x82u8, 2u8, speed, 0u8),
                (0x83u8, 3u8, 28u16, 9u8),
            ] {
                buf.extend_from_slice(&[7, 5, ep, attr]);
                buf.extend_from_slice(&mps.to_le_bytes());
                buf.push(interval);
            }
        }
        let len = buf.len() as u32;
        buf[4..8].copy_from_slice(&len.to_le_bytes());
        write_all_fd(ep0, &buf)?;

        let mut s: Vec<u8> = Vec::with_capacity(64);
        push_u32(&mut s, FFS_STRINGS_MAGIC);
        push_u32(&mut s, 0);
        push_u32(&mut s, 2); // str_count
        push_u32(&mut s, 1); // lang_count
        push_u16(&mut s, 0x0409);
        s.extend_from_slice(b"NovaLinux\0");
        s.extend_from_slice(b"NovaLinux violet\0");
        let len = s.len() as u32;
        s[4..8].copy_from_slice(&len.to_le_bytes());
        write_all_fd(ep0, &s)
    }

    fn handle_setup(&mut self, ev: &[u8; 12]) {
        let in_req = ev[0] & 0x80 != 0;
        let len = (ev[6] as usize) | ((ev[7] as usize) << 8);
        let mut buf = [0u8; 64];
        if in_req {
            let n = len.min(buf.len());
            let _ = write_all_fd(self.ffs_ep0, &buf[..n]);
        } else {
            if len > 0 {
                // SAFETY: valid buffer, bounded by len.
                unsafe {
                    libc::read(
                        self.ffs_ep0,
                        buf.as_mut_ptr() as *mut libc::c_void,
                        len.min(buf.len()),
                    );
                }
            }
            // SAFETY: zero-length status write on ep0.
            unsafe {
                libc::write(self.ffs_ep0, buf.as_ptr() as *const libc::c_void, 0);
            }
        }
    }

    fn ffs_enable(&mut self, dir: &str) {
        let ep1 = open_fd(&format!("{dir}/ep1"), libc::O_RDWR);
        let ep2 = open_fd(&format!("{dir}/ep2"), libc::O_RDWR);
        let ep3 = open_fd(&format!("{dir}/ep3"), libc::O_RDWR);
        match (ep1, ep2, ep3) {
            (Ok(out), Ok(inp), Ok(evt)) => {
                self.ffs_out = out;
                self.ffs_evt = evt;
                match Writer::spawn(inp) {
                    Ok(w) => {
                        self.writer = Some(w);
                        self.mode_ffs = true;
                        log("mtp: enabled");
                    }
                    Err(e) => {
                        log(&format!("mtp: writer thread failed: {e}"));
                        self.ffs_close_eps();
                    }
                }
            }
            (a, b, c) => {
                for r in [a, b, c] {
                    if let Ok(fd) = r {
                        if fd >= 0 {
                            // SAFETY: descriptor opened just above.
                            unsafe {
                                libc::close(fd);
                            }
                        }
                    }
                }
                log("mtp: cannot open endpoints");
                self.ffs_close_eps();
            }
        }
    }

    fn ffs_close_eps(&mut self) {
        if let Some(w) = self.writer.take() {
            w.shutdown();
        }
        close_fd(&mut self.ffs_out);
        close_fd(&mut self.ffs_evt);
        self.mode_ffs = false;
        self.rxlen = 0;
        self.rxpos = 0;
        self.session_open = false;
    }

    fn run_ffs(&mut self, dir: &str) -> i32 {
        let ep0_path = format!("{dir}/ep0");
        let ep0 = match open_fd(&ep0_path, libc::O_RDWR) {
            Ok(fd) => fd,
            Err(e) => {
                log(&format!("{ep0_path}: {e}"));
                return 1;
            }
        };
        self.ffs_ep0 = ep0;
        if let Err(e) = self.write_descriptors(ep0) {
            log(&format!("descriptors: {e}"));
            close_fd(&mut self.ffs_ep0);
            return 1;
        }
        if let Ok(mut f) = OpenOptions::new()
            .create(true)
            .truncate(true)
            .write(true)
            .open("/tmp/mtp-ready")
        {
            let _ = f.flush();
        }
        log("mtp: descriptors written, waiting for the host");

        loop {
            let mut pfds = [
                libc::pollfd {
                    fd: self.ffs_ep0,
                    events: libc::POLLIN,
                    revents: 0,
                },
                libc::pollfd {
                    fd: self.ffs_out,
                    events: libc::POLLIN,
                    revents: 0,
                },
            ];
            let nf = if self.ffs_out >= 0 { 2 } else { 1 };
            // SAFETY: nf pollfds are initialized.
            let rc = unsafe { libc::poll(pfds.as_mut_ptr(), nf, -1) };
            if rc < 0 {
                let e = io::Error::last_os_error();
                if e.kind() == io::ErrorKind::Interrupted {
                    continue;
                }
                close_fd(&mut self.ffs_ep0);
                return 1;
            }
            if pfds[0].revents & libc::POLLIN != 0 {
                let mut ev = [0u8; 12];
                // SAFETY: valid event buffer on owned ep0.
                let r =
                    unsafe { libc::read(self.ffs_ep0, ev.as_mut_ptr() as *mut libc::c_void, 12) };
                if r >= 12 {
                    match ev[8] {
                        FFS_ENABLE => self.ffs_enable(dir),
                        FFS_UNBIND | FFS_DISABLE => {
                            log("mtp: disabled");
                            self.ffs_close_eps();
                        }
                        FFS_SETUP => self.handle_setup(&ev),
                        _ => {}
                    }
                }
            }
            if nf == 2
                && self.ffs_out >= 0
                && (pfds[1].revents
                    & (libc::POLLIN | libc::POLLERR | libc::POLLHUP | libc::POLLNVAL))
                    != 0
            {
                if pfds[1].revents & (libc::POLLERR | libc::POLLHUP | libc::POLLNVAL) != 0 {
                    log(&format!(
                        "mtp: bulk endpoint gone (events={:04x})",
                        pfds[1].revents
                    ));
                    self.ffs_close_eps();
                } else if let Err(e) = self.step() {
                    if self.ep_gone {
                        log("mtp: endpoint died, closing");
                        self.ep_gone = false;
                        self.ffs_close_eps();
                    } else {
                        // Transient read failure (ZLP burst or raced packet
                        // boundary) must not tear down the session.
                        log(&format!("mtp: step error, keeping session: {e}"));
                    }
                }
            }
        }
    }
}

fn usage(prog: &str) -> ! {
    eprintln!("usage: {prog} --ffs DIR | --pipe IN OUT [--root DIR]");
    std::process::exit(2);
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-mtp {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    let mut root = PathBuf::from("/opt");
    let mut ffs: Option<String> = None;
    let mut pin: Option<String> = None;
    let mut pout: Option<String> = None;
    let mut i = 1;
    while i < args.len() {
        match args[i].as_str() {
            "--root" if i + 1 < args.len() => {
                i += 1;
                root = PathBuf::from(&args[i]);
            }
            "--ffs" if i + 1 < args.len() => {
                i += 1;
                ffs = Some(args[i].clone());
            }
            "--pipe" if i + 2 < args.len() => {
                pin = Some(args[i + 1].clone());
                pout = Some(args[i + 2].clone());
                i += 2;
            }
            _ => usage(&args[0]),
        }
        i += 1;
    }
    let mut mtp = Mtp::new(root);
    if let Some(dir) = ffs {
        let code = mtp.run_ffs(&dir);
        std::process::exit(code);
    }
    if let (Some(pi), Some(po)) = (pin, pout) {
        let inp = match File::open(&pi) {
            Ok(f) => f,
            Err(e) => {
                eprintln!("open {pi}: {e}");
                std::process::exit(1);
            }
        };
        let outp = match OpenOptions::new()
            .create(true)
            .truncate(true)
            .write(true)
            .open(&po)
        {
            Ok(f) => f,
            Err(e) => {
                eprintln!("open {po}: {e}");
                std::process::exit(1);
            }
        };
        mtp.pipe_in = Some(inp);
        mtp.pipe_out = Some(outp);
        mtp.pipe_loop();
        if let Some(f) = mtp.pipe_out.as_mut() {
            let _ = f.flush();
        }
        return;
    }
    usage(&args[0]);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mtp_string_roundtrip() {
        let mut buf = Vec::new();
        push_mtp_str(&mut buf, "NovaLinux");
        assert_eq!(buf[0], 10); // 9 chars + terminating NUL
        assert_eq!(get_mtp_str(&buf, 0), "NovaLinux");
        let mut b2 = Vec::new();
        push_mtp_str(&mut b2, "Bộ nhớ trong");
        assert_eq!(get_mtp_str(&b2, 0), "Bộ nhớ trong");
    }

    #[test]
    fn format_and_date_are_stable() {
        assert_eq!(format_of("Song.mp3", false), 0x3009);
        assert_eq!(format_of("PIC.JPG", false), 0x3801);
        assert_eq!(format_of("folder", true), FMT_FOLDER);
        assert_eq!(format_of("unknown.bin", false), FMT_UNDEF);
        assert_eq!(fmt_date(0).len(), 15);
        assert_eq!(fmt_date(0).as_bytes()[8], b'T');
    }

    #[test]
    fn get_mtp_str_truncates_and_rejects_bad() {
        assert_eq!(get_mtp_str(&[], 0), "");
        assert_eq!(get_mtp_str(&[0], 0), "");
        let mut b = vec![2, b'A', 0, 0, 0]; // 2 chars, second UTF-16 unit is NUL
        assert_eq!(get_mtp_str(&b, 0), "A");
        b[0] = 200; // truncated input must not panic
        let _ = get_mtp_str(&b, 0);
    }
}
