//! Bare-metal VFS for QEAF's EL0 userspace (`nova-shell`):
//! RAMFS (`BTreeMap<path, Node>` with `Rc<RefCell<...>>` shared file contents),
//! `newc` CPIO unpacking, `/dev/fb0`, `/dev/input/event*`, pipes, and live
//! sysfs/procfs virtual files backed by `SysBackend` driver callbacks.
//!
//! Pure `no_std` and unit-tested on host.

extern crate alloc;
use alloc::collections::{BTreeMap, VecDeque};
use alloc::rc::Rc;
use alloc::string::{String, ToString};
use alloc::vec::Vec;
use core::cell::RefCell;

use crate::cpio::CpioIter;

pub const S_IFSOCK: u32 = 0o140000;
pub const S_IFLNK: u32 = 0o120000;
pub const S_IFREG: u32 = 0o100000;
pub const S_IFBLK: u32 = 0o060000;
pub const S_IFDIR: u32 = 0o040000;
pub const S_IFCHR: u32 = 0o020000;
pub const S_IFIFO: u32 = 0o010000;

// Linux errno values used by VFS.
pub const E2BIG: i32 = 7;
pub const EACCES: i32 = 13;
pub const EAGAIN: i32 = 11;
pub const EBADF: i32 = 9;
pub const EBUSY: i32 = 16;
pub const EINVAL: i32 = 22;
pub const EIO: i32 = 5;
pub const EISDIR: i32 = 21;
pub const ELOOP: i32 = 40;
pub const ENAMETOOLONG: i32 = 36;
pub const ENODEV: i32 = 19;
pub const ENOENT: i32 = 2;
pub const ENOSYS: i32 = 38;
pub const ENOSPC: i32 = 28;
pub const ENOTDIR: i32 = 20;
pub const ENOTEMPTY: i32 = 39;
pub const EEXIST: i32 = 17;
pub const EXDEV: i32 = 18;
pub const ENOTSUP: i32 = 95;

// Open flags (AArch64 asm-generic).
pub const O_ACCMODE: u32 = 3;
pub const O_RDONLY: u32 = 0;
pub const O_WRONLY: u32 = 1;
pub const O_RDWR: u32 = 2;
pub const O_CREAT: u32 = 0o100;       // 0x40
pub const O_EXCL: u32 = 0o200;        // 0x80
pub const O_TRUNC: u32 = 0o1000;      // 0x200
pub const O_APPEND: u32 = 0o2000;     // 0x400
pub const O_NONBLOCK: u32 = 0x800;
pub const O_DIRECTORY: u32 = 0x4000;
pub const O_NOFOLLOW: u32 = 0x8000;
pub const O_CLOEXEC: u32 = 0x80000;

pub const AT_FDCWD: i64 = -100;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DevKind {
    Fb0,
    Input(usize),
    Null,
    Zero,
    Random,
    Tty,
}

#[derive(Debug)]
pub struct FileData {
    pub data: Vec<u8>,
    pub mode: u32,
}

#[derive(Clone, Debug)]
pub enum Node {
    Dir { mode: u32 },
    File(Rc<RefCell<FileData>>),
    Symlink { target: String, mode: u32 },
    Dev { kind: DevKind, mode: u32 },
    Sys { path: String, mode: u32 },
}

impl Node {
    pub fn mode(&self) -> u32 {
        match self {
            Node::Dir { mode } => S_IFDIR | mode,
            Node::File(f) => S_IFREG | (f.borrow().mode & 0o7777),
            Node::Symlink { mode, .. } => S_IFLNK | mode,
            Node::Dev { mode, .. } => S_IFCHR | mode,
            Node::Sys { mode, .. } => S_IFREG | mode,
        }
    }
}

/// Live hardware-backed virtual files (`/sys`, `/proc`).
pub trait SysBackend {
    /// Return file contents, or `None` if the virtual path does not exist.
    fn read(&self, path: &str) -> Option<Vec<u8>>;
    /// Handle a write; return number of bytes accepted or negative errno.
    fn write(&mut self, path: &str, data: &[u8]) -> i64;
    /// Return extra children names (excluding `.`/`..`) for a virtual directory.
    fn dir_children(&self, path: &str) -> Vec<String> { let _ = path; Vec::new() }
    fn is_dir(&self, path: &str) -> bool { self.dir_children(path).len() > 0 || self.read(path).is_some() }
}

pub struct EmptySys;
impl SysBackend for EmptySys {
    fn read(&self, _path: &str) -> Option<Vec<u8>> { None }
    fn write(&mut self, _path: &str, _data: &[u8]) -> i64 { -ENOENT as i64 }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AbsRange {
    pub value: i32,
    pub min: i32,
    pub max: i32,
    pub fuzz: i32,
    pub flat: i32,
    pub resolution: i32,
}

impl AbsRange {
    pub fn to_bytes(&self) -> [u8; 24] {
        let mut b = [0u8; 24];
        for (i, v) in [self.value, self.min, self.max, self.fuzz, self.flat, self.resolution].iter().enumerate() {
            b[i * 4..i * 4 + 4].copy_from_slice(&v.to_le_bytes());
        }
        b
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub struct InputEvent {
    pub tv_sec: i64,
    pub tv_usec: i64,
    pub type_: u16,
    pub code: u16,
    pub value: i32,
}

impl InputEvent {
    pub fn new(type_: u16, code: u16, value: i32) -> Self {
        Self { tv_sec: 0, tv_usec: 0, type_, code, value }
    }
    pub fn to_bytes(&self) -> [u8; 24] {
        let mut b = [0u8; 24];
        b[0..8].copy_from_slice(&self.tv_sec.to_le_bytes());
        b[8..16].copy_from_slice(&self.tv_usec.to_le_bytes());
        b[16..18].copy_from_slice(&self.type_.to_le_bytes());
        b[18..20].copy_from_slice(&self.code.to_le_bytes());
        b[20..24].copy_from_slice(&self.value.to_le_bytes());
        b
    }
}

pub struct InputDevice {
    pub name: String,
    pub events: VecDeque<InputEvent>,
    pub abs: BTreeMap<u16, AbsRange>,
    /// Bitset of EV types supported (`bit 1` = EV_KEY, `bit 3` = EV_ABS, etc.).
    pub ev_bits: u128,
    /// Bitset of key codes (0..=511) supported.
    pub key_bits: [u64; 8],
}

impl InputDevice {
    pub fn new_touch(name: &str, max_x: i32, max_y: i32) -> Self {
        let mut abs = BTreeMap::new();
        for code in [0x00u16, 0x35u16] { // ABS_X, ABS_MT_POSITION_X
            abs.insert(code, AbsRange { value: 0, min: 0, max: max_x - 1, fuzz: 0, flat: 0, resolution: 0 });
        }
        for code in [0x01u16, 0x36u16] { // ABS_Y, ABS_MT_POSITION_Y
            abs.insert(code, AbsRange { value: 0, min: 0, max: max_y - 1, fuzz: 0, flat: 0, resolution: 0 });
        }
        abs.insert(0x2f, AbsRange { value: 0, min: 0, max: 9, fuzz: 0, flat: 0, resolution: 0 }); // ABS_MT_SLOT
        abs.insert(0x39, AbsRange { value: 0, min: 0, max: 65535, fuzz: 0, flat: 0, resolution: 0 }); // TRACKING_ID
        abs.insert(0x3a, AbsRange { value: 0, min: 0, max: 255, fuzz: 0, flat: 0, resolution: 0 }); // TOUCH_MAJOR
        abs.insert(0x3b, AbsRange { value: 0, min: 0, max: 255, fuzz: 0, flat: 0, resolution: 0 }); // PRESSURE
        let mut dev = Self {
            name: String::from(name),
            events: VecDeque::with_capacity(512),
            abs,
            ev_bits: (1 << 0) | (1 << 1) | (1 << 3), // EV_SYN, EV_KEY, EV_ABS
            key_bits: [0; 8],
        };
        dev.set_key(0x14a); // BTN_TOUCH = 330
        dev
    }

    pub fn new_keys(name: &str) -> Self {
        let mut dev = Self {
            name: String::from(name),
            events: VecDeque::with_capacity(256),
            abs: BTreeMap::new(),
            ev_bits: (1 << 0) | (1 << 1),
            key_bits: [0; 8],
        };
        for k in [114u16, 115, 116, 158] { // VOLDOWN, VOLUP, POWER, BACK
            dev.set_key(k);
        }
        dev
    }

    pub fn set_key(&mut self, code: u16) {
        let c = code as usize;
        if c < 512 { self.key_bits[c / 64] |= 1u64 << (c % 64); }
    }

    pub fn push(&mut self, ev: InputEvent) {
        if self.events.len() >= 1024 {
            self.events.pop_front();
        }
        self.events.push_back(ev);
    }

    pub fn push_ts(&mut self, ev: InputEvent, sec: i64, usec: i64) {
        self.push(InputEvent { tv_sec: sec, tv_usec: usec, ..ev });
    }

    pub fn pop_bytes(&mut self) -> Option<[u8; 24]> {
        self.events.pop_front().map(|e| e.to_bytes())
    }
}

#[derive(Clone, Debug)]
pub enum HandleTarget {
    File(Rc<RefCell<FileData>>),
    Dir(String),
    Dev(DevKind),
    Sys(String),
    Pipe { buf: Rc<RefCell<VecDeque<u8>>>, write_end: bool },
    Socket { rx: Rc<RefCell<VecDeque<u8>>>, tx: Rc<RefCell<VecDeque<u8>>> },
    Event, // inotify/timerfd/eventfd/epoll placeholder: poll never ready
}

#[derive(Clone, Debug)]
pub struct OpenFile {
    pub target: HandleTarget,
    pub off: u64,
    pub flags: u32,
}

/// Normalize `path` relative to `cwd` (POSIX lexical normalization).
pub fn normalize(cwd: &str, path: &str) -> String {
    let mut parts: Vec<&str> = Vec::new();
    if !path.starts_with('/') && cwd.starts_with('/') {
        for seg in cwd.split('/') {
            if !seg.is_empty() && seg != "." { parts.push(seg); }
        }
    }
    for seg in path.split('/') {
        if seg.is_empty() || seg == "." { continue; }
        if seg == ".." { parts.pop(); continue; }
        if seg.len() > 255 { continue; }
        parts.push(seg);
    }
    if parts.is_empty() { return String::from("/"); }
    let mut out = String::new();
    for p in parts { out.push('/'); out.push_str(p); }
    out
}

pub fn parent_of(path: &str) -> String {
    if path == "/" { return String::from("/"); }
    match path.rfind('/') {
        Some(0) | None => String::from("/"),
        Some(i) => String::from(&path[..i]),
    }
}

pub fn basename(path: &str) -> &str {
    match path.rfind('/') {
        Some(i) => &path[i + 1..],
        None => path,
    }
}

pub struct Vfs {
    pub nodes: BTreeMap<String, Node>,
    pub inputs: Vec<InputDevice>,
    pub fb_width: u32,
    pub fb_height: u32,
    pub fb_stride: u32,
    pub fb_addr: u64,
    pub fb_size: u32,
}

impl Vfs {
    pub fn new(fb_addr: u64, w: u32, h: u32, stride_px: u32, input_width: u32, input_height: u32) -> Self {
        let mut v = Self {
            nodes: BTreeMap::new(),
            inputs: Vec::new(),
            fb_width: w,
            fb_height: h,
            fb_stride: stride_px * 4,
            fb_addr,
            fb_size: stride_px * h * 4,
        };
        for d in [
            "/", "/dev", "/dev/input", "/dev/pts", "/tmp", "/run", "/var", "/var/tmp", "/var/run",
            "/opt", "/opt/state", "/opt/apps", "/opt/state/folders", "/opt/state/notif", "/opt/state/media",
            "/proc", "/proc/self", "/proc/self/fd", "/sys", "/sys/class", "/etc", "/etc/ld.so",
            "/usr", "/usr/bin", "/usr/share", "/usr/share/fonts", "/usr/share/wallpapers",
            "/usr/lib", "/lib",
        ] {
            v.nodes.insert(String::from(d), Node::Dir { mode: 0o755 });
        }
        // Sticky tmp
        if let Some(Node::Dir { mode }) = v.nodes.get_mut("/tmp") { *mode = 0o1777; }

        for (p, kind) in [
            ("/dev/fb0", DevKind::Fb0),
            ("/dev/null", DevKind::Null),
            ("/dev/zero", DevKind::Zero),
            ("/dev/urandom", DevKind::Random),
            ("/dev/random", DevKind::Random),
            ("/dev/tty", DevKind::Tty),
            ("/dev/console", DevKind::Tty),
        ] {
            v.nodes.insert(String::from(p), Node::Dev { kind, mode: 0o666 });
        }

        // event0 = touch, event1 = keys, event2 = extra key/touch aux node.
        v.inputs.push(InputDevice::new_touch("NovaTouch", input_width as i32, input_height as i32));
        v.inputs.push(InputDevice::new_keys("NovaKeys"));
        for (i, idx) in [0usize, 1usize].iter().enumerate() {
            let _ = i;
            v.nodes.insert(alloc::format!("/dev/input/event{}", idx), Node::Dev { kind: DevKind::Input(*idx), mode: 0o666 });
        }
        v.nodes.insert(String::from("/dev/input/event2"), Node::Dev { kind: DevKind::Input(2), mode: 0o666 });
        v.inputs.push(InputDevice::new_keys("NovaShellKeys"));

        // Default state matching a configured old-Linux install.
        for (p, data) in [
            ("/opt/state/oobe_done", b"1\n".as_slice()),
            ("/opt/state/time24", b"1\n".as_slice()),
            ("/opt/state/tz", b"ICT-7\n".as_slice()),
            ("/opt/state/rotation", b"0\n".as_slice()),
            ("/opt/state/screentimeout", b"60000\n".as_slice()),
            ("/etc/hostname", b"nova-qeaf\n".as_slice()),
            ("/etc/os-release", b"NAME=\"NovaLinux QEAF\"\nID=novalinux\nVERSION_ID=\"1.0\"\n".as_slice()),
        ] {
            v.write_file_bytes(p, data, 0o644);
        }

        v.link_sys("/proc/self/exe", "/usr/bin/nova-shell");
        v
    }

    pub fn link_sys(&mut self, path: &str, _target: &str) {
        self.nodes.insert(String::from(path), Node::Symlink {
            target: String::from(_target),
            mode: 0o777,
        });
    }

    pub fn unpack_cpio(&mut self, archive: &[u8]) -> Result<usize, &'static str> {
        let mut count = 0usize;
        for entry in CpioIter::new(archive) {
            let e = entry.map_err(|_| "cpio parse error")?;
            let norm_rel = e.normalized_name();
            if norm_rel.is_empty() || norm_rel == "." || norm_rel.starts_with("..") { continue; }
            let full = alloc::format!("/{}", norm_rel);
            let kind = e.mode & 0o170000;
            if kind == S_IFDIR || (kind == 0 && e.data.is_empty() && !e.name.ends_with('/')) {
                if kind == S_IFDIR {
                    self.ensure_dir(&full, e.mode & 0o777);
                    continue;
                }
            }
            self.ensure_parent_dirs(&full);
            match kind {
                S_IFDIR => { self.ensure_dir(&full, e.mode & 0o777); }
                S_IFLNK => {
                    let target = core::str::from_utf8(e.data).map_err(|_| "cpio symlink utf8")?.to_string();
                    self.nodes.insert(full, Node::Symlink { target, mode: 0o777 });
                }
                _ => {
                    let mode = (e.mode & 0o777) | 0o600;
                    self.nodes.insert(full, Node::File(Rc::new(RefCell::new(FileData {
                        data: e.data.to_vec(), mode,
                    }))));
                }
            }
            count += 1;
        }
        Ok(count)
    }

    pub fn ensure_dir(&mut self, path: &str, mode: u32) {
        if path.is_empty() || path == "/" { return; }
        let mut cur = String::new();
        for seg in path.trim_start_matches('/').split('/') {
            if seg.is_empty() { continue; }
            cur.push('/'); cur.push_str(seg);
            if !self.nodes.contains_key(&cur) {
                self.nodes.insert(cur.clone(), Node::Dir { mode: if cur == path { mode.max(0o700) } else { 0o755 } });
            }
        }
    }

    fn ensure_parent_dirs(&mut self, path: &str) {
        let p = parent_of(path);
        if p != "/" { self.ensure_dir(&p, 0o755); }
    }

    pub fn write_file_bytes(&mut self, path: &str, data: &[u8], mode: u32) {
        self.ensure_parent_dirs(path);
        self.nodes.insert(String::from(path), Node::File(Rc::new(RefCell::new(FileData {
            data: data.to_vec(), mode,
        }))));
    }

    /// Look up a node following symlinks (up to 16 hops). `sys` is consulted for
    /// unregistered `/sys` and `/proc` paths.
    pub fn lookup<S: SysBackend>(&self, path: &str, sys: &S) -> Result<Node, i32> {
        let mut p = normalize("/", path);
        for _ in 0..16 {
            if let Some(n) = self.nodes.get(&p) {
                match n {
                    Node::Symlink { target, .. } => {
                        let next = if target.starts_with('/') {
                            normalize("/", target)
                        } else {
                            normalize(&parent_of(&p), target)
                        };
                        p = next;
                        continue;
                    }
                    _ => return Ok(n.clone()),
                }
            }
            // Synthetic symlinks for process inspection.
            if p == "/proc/self/exe" {
                return Ok(Node::Symlink { target: String::from("/usr/bin/nova-shell"), mode: 0o777 });
            }
            if p.starts_with("/sys/") || p.starts_with("/proc/") || p == "/sys" || p == "/proc" {
                if sys.is_dir(&p) {
                    return Ok(Node::Dir { mode: 0o755 });
                }
                if sys.read(&p).is_some() {
                    return Ok(Node::Sys { path: p, mode: 0o444 });
                }
            }
            return Err(-ENOENT);
        }
        Err(-ELOOP)
    }

    /// Resolve final component without following a trailing symlink (for lstat/unlink).
    pub fn lstat_node<S: SysBackend>(&self, path: &str, sys: &S) -> Result<Node, i32> {
        let p = normalize("/", path);
        if let Some(n) = self.nodes.get(&p) { return Ok(n.clone()); }
        self.lookup(&p, sys)
    }

    pub fn open<S: SysBackend>(&mut self, path: &str, flags: u32, mode: u32, sys: &mut S) -> Result<OpenFile, i32> {
        let p = normalize("/", path);
        let node = match self.lstat_node(&p, sys) {
            Ok(n) => n,
            Err(e) => {
                if e == -ENOENT && (flags & O_CREAT) != 0 {
                    let parent = parent_of(&p);
                    if !matches!(self.lstat_node(&parent, sys), Ok(Node::Dir { .. })) {
                        return Err(-ENOTDIR);
                    }
                    self.write_file_bytes(&p, &[], mode & 0o777);
                    self.lstat_node(&p, sys).unwrap()
                } else {
                    return Err(e);
                }
            }
        };
        if flags & O_EXCL != 0 && (flags & O_CREAT) != 0 {
            if self.nodes.get(&p).map_or(false, |n| !matches!(n, Node::Symlink { .. })) {
                return Err(-EEXIST);
            }
        }
        let resolved = match &node {
            Node::Symlink { .. } => self.lookup(&p, sys)?,
            _ => node,
        };
        if flags & O_DIRECTORY != 0 && !matches!(resolved, Node::Dir { .. }) {
            return Err(-ENOTDIR);
        }
        match &resolved {
            Node::Dir { .. } => {
                let acc = flags & O_ACCMODE;
                if acc != O_RDONLY { return Err(-EISDIR); }
                Ok(OpenFile { target: HandleTarget::Dir(p), off: 0, flags })
            }
            Node::File(f) => {
                if flags & O_TRUNC != 0 && flags & O_ACCMODE != O_RDONLY {
                    f.borrow_mut().data.clear();
                }
                let off = if flags & O_APPEND != 0 { f.borrow().data.len() as u64 } else { 0 };
                Ok(OpenFile { target: HandleTarget::File(Rc::clone(f)), off, flags })
            }
            Node::Dev { kind, .. } => Ok(OpenFile { target: HandleTarget::Dev(*kind), off: 0, flags }),
            Node::Sys { path: sp, .. } => Ok(OpenFile { target: HandleTarget::Sys(sp.clone()), off: 0, flags }),
            Node::Symlink { .. } => Err(-ELOOP),
        }
    }

    pub fn mkdir<S: SysBackend>(&mut self, path: &str, _mode: u32, sys: &S) -> Result<(), i32> {
        let p = normalize("/", path);
        if self.lookup(&p, sys).is_ok() { return Err(-EEXIST); }
        if !matches!(self.lstat_node(&parent_of(&p), sys), Ok(Node::Dir { .. })) { return Err(-ENOENT); }
        self.nodes.insert(p, Node::Dir { mode: 0o755 });
        Ok(())
    }

    pub fn unlink<S: SysBackend>(&mut self, path: &str, remove_dir: bool, sys: &S) -> Result<(), i32> {
        let p = normalize("/", path);
        if p == "/" { return Err(-EBUSY); }
        let node = self.lstat_node(&p, sys)?;
        if matches!(node, Node::Dir { .. }) {
            if !remove_dir { return Err(-EISDIR); }
            let prefix = alloc::format!("{}/", p);
            if self.nodes.keys().any(|k| k.starts_with(&prefix)) { return Err(-ENOTEMPTY); }
            self.nodes.remove(&p);
            return Ok(());
        }
        if remove_dir { return Err(-ENOTDIR); }
        self.nodes.remove(&p);
        Ok(())
    }

    pub fn rename(&mut self, old: &str, new: &str) -> Result<(), i32> {
        let o = normalize("/", old);
        let n = normalize("/", new);
        if o == "/" || n == "/" { return Err(-EBUSY); }
        if !self.nodes.contains_key(&o) { return Err(-ENOENT); }
        let node = self.nodes[&o].clone();
        if matches!(node, Node::Dir { .. }) && n.starts_with(&alloc::format!("{}/", o)) {
            return Err(-EINVAL);
        }
        if self.nodes.contains_key(&n) {
            if matches!(self.nodes[&n], Node::Dir { .. }) {
                let prefix = alloc::format!("{}/", n);
                if self.nodes.keys().any(|k| k.starts_with(&prefix)) { return Err(-ENOTEMPTY); }
            }
            self.nodes.remove(&n);
        }
        self.ensure_parent_dirs(&n);
        let keys: Vec<String> = if matches!(node, Node::Dir { .. }) {
            let prefix = alloc::format!("{}/", o);
            self.nodes.keys().filter(|k| k.starts_with(&prefix)).cloned().collect()
        } else { Vec::new() };
        self.nodes.insert(n.clone(), node);
        for k in keys {
            if let Some(v) = self.nodes.remove(&k) {
                let suffix = &k[o.len()..];
                self.nodes.insert(alloc::format!("{}{}", n, suffix), v);
            }
        }
        Ok(())
    }

    pub fn read_target<S: SysBackend>(&self, of: &mut OpenFile, out: &mut [u8], sys: &S) -> Result<usize, i32> {
        match &of.target {
            HandleTarget::File(f) => {
                let fb = f.borrow();
                if of.off >= fb.data.len() as u64 { return Ok(0); }
                let n = (out.len() as u64).min(fb.data.len() as u64 - of.off) as usize;
                let start = of.off as usize;
                out[..n].copy_from_slice(&fb.data[start..start + n]);
                of.off += n as u64;
                Ok(n)
            }
            HandleTarget::Sys(path) => {
                let data = sys.read(path).unwrap_or_default();
                if of.off >= data.len() as u64 { return Ok(0); }
                let n = (out.len() as u64).min(data.len() as u64 - of.off) as usize;
                out[..n].copy_from_slice(&data[of.off as usize..of.off as usize + n]);
                of.off += n as u64;
                Ok(n)
            }
            HandleTarget::Dev(DevKind::Null) | HandleTarget::Dev(DevKind::Tty) => Ok(0),
            HandleTarget::Dev(DevKind::Zero) => { for b in out.iter_mut() { *b = 0; } Ok(out.len()) }
            HandleTarget::Dev(DevKind::Random) => {
                let mut x: u64 = (of.off as u64).wrapping_add(0x9e3779b97f4a7c15);
                for b in out.iter_mut() {
                    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
                    *b = (x >> 24) as u8;
                }
                of.off += out.len() as u64;
                Ok(out.len())
            }
            HandleTarget::Dev(DevKind::Input(idx)) => {
                let dev = self.inputs.get(*idx).ok_or(-ENODEV)?;
                if dev.events.is_empty() { return Err(-EAGAIN); }
                // Non-destructive peek: caller drains via pop_input.
                Ok(dev.events.len() * 24)
            }
            HandleTarget::Dev(DevKind::Fb0) => {
                // fbdev read: caller handles physical copy.
                Ok(0)
            }
            HandleTarget::Pipe { buf, write_end } => {
                if *write_end { return Err(-EBADF); }
                let mut q = buf.borrow_mut();
                if q.is_empty() { return Err(-EAGAIN); }
                let n = out.len().min(q.len());
                for slot in out.iter_mut().take(n) {
                    *slot = q.pop_front().unwrap();
                }
                Ok(n)
            }
            HandleTarget::Socket { rx, .. } => {
                let mut q = rx.borrow_mut();
                if q.is_empty() { return Err(-EAGAIN); }
                let n = out.len().min(q.len());
                for slot in out.iter_mut().take(n) {
                    *slot = q.pop_front().unwrap();
                }
                Ok(n)
            }
            HandleTarget::Event => Err(-EAGAIN),
            HandleTarget::Dir(_) => Err(-EISDIR),
        }
    }

    pub fn pop_input_event(&mut self, idx: usize) -> Option<InputEvent> {
        self.inputs.get_mut(idx).and_then(|d| d.events.pop_front())
    }

    pub fn input_ready(&self, idx: usize) -> bool {
        self.inputs.get(idx).map_or(false, |d| !d.events.is_empty())
    }

    pub fn write_target<S: SysBackend>(&self, of: &mut OpenFile, data: &[u8], sys: &mut S) -> Result<usize, i32> {
        match &of.target {
            HandleTarget::File(f) => {
                let mut fb = f.borrow_mut();
                if of.flags & O_APPEND != 0 { of.off = fb.data.len() as u64; }
                let end = (of.off as usize).saturating_add(data.len());
                if end > 64 * 1024 * 1024 { return Err(-ENOSPC); }
                if fb.data.len() < end { fb.data.resize(end, 0); }
                fb.data[of.off as usize..end].copy_from_slice(data);
                of.off = end as u64;
                Ok(data.len())
            }
            HandleTarget::Sys(path) => {
                let r = sys.write(path, data);
                if r < 0 { Err(r as i32) } else { Ok(r as usize) }
            }
            HandleTarget::Dev(DevKind::Null) | HandleTarget::Dev(DevKind::Random) | HandleTarget::Dev(DevKind::Tty) => Ok(data.len()),
            HandleTarget::Dev(DevKind::Zero) => Ok(data.len()),
            HandleTarget::Dev(DevKind::Fb0) => Ok(0),
            HandleTarget::Dev(DevKind::Input(_)) => Err(-EINVAL),
            HandleTarget::Pipe { buf, write_end } => {
                if !write_end { return Err(-EBADF); }
                let mut q = buf.borrow_mut();
                if q.len() + data.len() > 65536 { return Err(-EAGAIN); }
                for &b in data { q.push_back(b); }
                Ok(data.len())
            }
            HandleTarget::Socket { tx, .. } => {
                let mut q = tx.borrow_mut();
                if q.len() + data.len() > 65536 { return Err(-EAGAIN); }
                for &b in data { q.push_back(b); }
                Ok(data.len())
            }
            HandleTarget::Event => Ok(data.len().max(8)),
            HandleTarget::Dir(_) => Err(-EISDIR),
        }
    }

    pub fn make_pipe() -> (OpenFile, OpenFile) {
        let buf = Rc::new(RefCell::new(VecDeque::with_capacity(4096)));
        (
            OpenFile { target: HandleTarget::Pipe { buf: Rc::clone(&buf), write_end: false }, off: 0, flags: O_RDONLY },
            OpenFile { target: HandleTarget::Pipe { buf, write_end: true }, off: 0, flags: O_WRONLY },
        )
    }

    /// List directory entries (`d_name`, `d_type`, inode pseudo-number) for getdents64.
    pub fn list_dir<S: SysBackend>(&self, path: &str, sys: &S) -> Result<Vec<(String, u8)>, i32> {
        let p = normalize("/", path);
        match self.lookup(&p, sys)? {
            Node::Dir { .. } => {}
            _ => return Err(-ENOTDIR),
        }
        let mut names: BTreeMap<String, u8> = BTreeMap::new();
        names.insert(String::from("."), 4); // DT_DIR
        names.insert(String::from(".."), 4);
        let prefix = if p == "/" { String::from("/") } else { alloc::format!("{}/", p) };
        for (k, node) in &self.nodes {
            if let Some(rest) = k.strip_prefix(&prefix) {
                if !rest.is_empty() && !rest.contains('/') {
                    let dt = match node {
                        Node::Dir { .. } => 4u8,
                        Node::Symlink { .. } => 10u8,
                        Node::Dev { .. } => 2u8, // DT_CHR
                        _ => 8u8, // DT_REG
                    };
                    names.entry(String::from(rest)).or_insert(dt);
                }
            }
        }
        for c in sys.dir_children(&p) {
            let full = if p == "/" { alloc::format!("/{}", c) } else { alloc::format!("{}/{}", p, c) };
            let dt = if sys.is_dir(&full) { 4u8 } else { 8u8 };
            names.entry(c).or_insert(dt);
        }
        Ok(names.into_iter().collect())
    }
}

// ---------------- Exact AArch64 ABI encoders ----------------

pub fn put_u16(b: &mut [u8], off: usize, v: u16) { b[off..off + 2].copy_from_slice(&v.to_le_bytes()); }
pub fn put_u32(b: &mut [u8], off: usize, v: u32) { b[off..off + 4].copy_from_slice(&v.to_le_bytes()); }
pub fn put_u64(b: &mut [u8], off: usize, v: u64) { b[off..off + 8].copy_from_slice(&v.to_le_bytes()); }

/// Encode 128-byte AArch64 `struct stat` (verified offsets from DWARF).
pub fn encode_stat(mode: u32, size: u64, ino: u64) -> [u8; 128] {
    let mut b = [0u8; 128];
    put_u64(&mut b, 0, 0);               // st_dev
    put_u64(&mut b, 8, ino);             // st_ino
    put_u32(&mut b, 16, mode);           // st_mode
    put_u32(&mut b, 20, if mode & S_IFDIR != 0 { 2 } else { 1 }); // st_nlink
    put_u32(&mut b, 24, 0);              // st_uid (root)
    put_u32(&mut b, 28, 0);              // st_gid
    put_u64(&mut b, 32, 0);              // st_rdev
    put_u64(&mut b, 48, size);           // st_size
    put_u32(&mut b, 56, 4096);           // st_blksize
    let blocks = (size + 511) / 512;
    put_u64(&mut b, 64, blocks);         // st_blocks
    for t in [72usize, 88, 104] {
        put_u64(&mut b, t, 1_700_000_000); // st_atime/st_mtime/st_ctime seconds
        put_u64(&mut b, t + 8, 0);       // nanoseconds
    }
    b
}

/// Build `linux_dirent64` records into `buf`; returns bytes written or `-EINVAL`.
/// `start_index` skips already-returned entries.
pub fn encode_dirents64(entries: &[(String, u8)], start_index: usize, buf: &mut [u8]) -> Result<(usize, usize), i32> {
    let mut pos = 0usize;
    let mut consumed = 0usize;
    for (idx, (name, dt)) in entries.iter().enumerate().skip(start_index) {
        let reclen = (19 + name.len() + 1 + 7) & !7;
        if pos + reclen > buf.len() {
            if consumed == 0 { return Err(-EINVAL); }
            break;
        }
        for b in &mut buf[pos..pos + reclen] { *b = 0; }
        put_u64(buf, pos, (idx + 2) as u64); // d_ino
        put_u64(buf, pos + 8, (idx + 1) as u64); // d_off
        put_u16(buf, pos + 16, reclen as u16);
        buf[pos + 18] = *dt;
        buf[pos + 19..pos + 19 + name.len()].copy_from_slice(name.as_bytes());
        pos += reclen;
        consumed += 1;
    }
    Ok((pos, consumed))
}

/// 160-byte `struct fb_var_screeninfo` matching `nova-ui.c` expectations.
pub fn encode_fb_var(w: u32, h: u32, stride_bytes: u32) -> [u8; 160] {
    let _ = stride_bytes;
    let mut b = [0u8; 160];
    put_u32(&mut b, 0, w);   // xres
    put_u32(&mut b, 4, h);   // yres
    put_u32(&mut b, 8, w);   // xres_virtual
    put_u32(&mut b, 12, h);  // yres_virtual
    put_u32(&mut b, 16, 0);  // xoffset
    put_u32(&mut b, 20, 0);  // yoffset
    put_u32(&mut b, 24, 32); // bits_per_pixel
    put_u32(&mut b, 28, 0);  // grayscale = 0
    // red fb_bitfield @32: offset=16, length=8, msb_right=0
    put_u32(&mut b, 32, 16); put_u32(&mut b, 36, 8);
    // green @44: offset=8, length=8 (length field at 44+4=48)
    put_u32(&mut b, 44, 8); put_u32(&mut b, 48, 8);
    // blue @56: offset=0, length=8 (length field at 56+4=60)
    put_u32(&mut b, 56, 0); put_u32(&mut b, 60, 8);
    // transp @68: offset=24, length=8 (length field at 68+4=72)
    put_u32(&mut b, 68, 24); put_u32(&mut b, 72, 8);
    put_u32(&mut b, 80, 0);  // nonstd
    put_u32(&mut b, 84, 0);  // activate
    put_u32(&mut b, 88, h);  // height mm
    put_u32(&mut b, 92, w);  // width mm
    b
}

/// 80-byte `struct fb_fix_screeninfo` (verified offsets: id@0, smem_start@16,
/// smem_len@24, type@28, visual@36, line_length@48).
pub fn encode_fb_fix(addr: u64, size: u32, stride_bytes: u32) -> [u8; 80] {
    let mut b = [0u8; 80];
    b[0..7].copy_from_slice(b"qeaffb\0");
    put_u64(&mut b, 16, addr);        // smem_start
    put_u32(&mut b, 24, size);        // smem_len
    put_u32(&mut b, 28, 0);           // type = FB_TYPE_PACKED_PIXELS
    put_u32(&mut b, 32, 0);           // type_aux
    put_u32(&mut b, 36, 2);           // visual = FB_VISUAL_TRUECOLOR
    put_u32(&mut b, 48, stride_bytes);// line_length
    b
}

#[cfg(test)]
mod tests {
    use super::*;

    struct MockSys;
    impl SysBackend for MockSys {
        fn read(&self, p: &str) -> Option<Vec<u8>> {
            match p {
                "/sys/class/power_supply/battery/capacity" => Some(b"73\n".to_vec()),
                "/sys/class/power_supply/usb/online" => Some(b"1\n".to_vec()),
                _ => None,
            }
        }
        fn write(&mut self, p: &str, d: &[u8]) -> i64 {
            if p.ends_with("/brightness") { d.len() as i64 } else { -ENOENT as i64 }
        }
        fn dir_children(&self, p: &str) -> Vec<String> {
            if p == "/sys/class/power_supply/battery" { alloc::vec![String::from("capacity"), String::from("status")] } else { Vec::new() }
        }
        fn is_dir(&self, p: &str) -> bool {
            p == "/sys/class/power_supply/battery"
        }
    }

    #[test]
    fn cpio_unpack_and_shared_files_and_open_flags() {
        // Build a tiny newc archive with a dir and two files.
        fn push(out: &mut Vec<u8>, name: &str, mode: u32, data: &[u8]) {
            let start = out.len();
            out.extend_from_slice(b"0707010000000100000000000000000000000000");
            // header fields explicitly
            out.truncate(start);
            let mut h = [b'0'; 110];
            h[0..6].copy_from_slice(b"070701");
            let fields = [
                (6, 1u32), (14, mode), (38, 1u32), (54, data.len() as u32), (94, (name.len() + 1) as u32),
            ];
            for (off, val) in fields {
                let hex = alloc::format!("{:08x}", val);
                h[off..off + 8].copy_from_slice(hex.as_bytes());
            }
            out.extend_from_slice(&h);
            out.extend_from_slice(name.as_bytes()); out.push(0);
            while out.len() % 4 != 0 { out.push(0); }
            out.extend_from_slice(data);
            while out.len() % 4 != 0 { out.push(0); }
        }
        let mut arc = Vec::new();
        push(&mut arc, ".", S_IFDIR | 0o755, b"");
        push(&mut arc, "usr/share/fonts/Roboto.ttf", S_IFREG | 0o644, b"TTF-DATA");
        push(&mut arc, "opt/apps/test/app.conf", S_IFREG | 0o644, b"NAME=Test\n");
        push(&mut arc, "TRAILER!!!", 0, b"");

        let mut v = Vfs::new(0x9c00_0000, 1080, 2340, 1080, 1080, 2340);
        assert!(v.unpack_cpio(&arc).unwrap() >= 2);
        let mut sys = MockSys;
        let f = v.open("/usr/share/fonts/Roboto.ttf", O_RDONLY, 0, &mut sys).unwrap();
        let mut b = [0u8; 8];
        let mut f = f;
        assert_eq!(v.read_target(&mut f, &mut b, &sys).unwrap(), 8);
        assert_eq!(&b, b"TTF-DATA");

        // Shared state persists across separate opens.
        v.write_file_bytes("/opt/state/oobe_done", b"0\n", 0o644);
        let mut a = v.open("/opt/state/oobe_done", O_WRONLY, 0, &mut sys).unwrap();
        v.write_target(&mut a, b"42\n", &mut sys).unwrap();
        let mut c = v.open("/opt/state/oobe_done", O_RDONLY, 0, &mut sys).unwrap();
        let mut out = [0u8; 8];
        let n = v.read_target(&mut c, &mut out, &sys).unwrap();
        assert_eq!(&out[..n], b"42\n");

        assert_eq!(v.open("/usr", O_RDONLY, 0, &mut sys).unwrap().off, 0);
        assert_eq!(v.open("/nonexistent", O_RDONLY, 0, &mut sys).unwrap_err(), -ENOENT);
        assert_eq!(v.open("/usr", O_WRONLY, 0, &mut sys).unwrap_err(), -EISDIR);

        // Dynamic /sys lookup from SysBackend.
        let st = v.open("/sys/class/power_supply/battery/capacity", O_RDONLY, 0, &mut sys);
        assert!(st.is_ok());
    }

    #[test]
    fn fbdev_and_dirent_encoders_match_abi_offsets() {
        let var = encode_fb_var(1080, 2340, 4320);
        assert_eq!(var.len(), 160);
        assert_eq!(u32::from_le_bytes(var[0..4].try_into().unwrap()), 1080);
        assert_eq!(u32::from_le_bytes(var[24..28].try_into().unwrap()), 32);
        assert_eq!(u32::from_le_bytes(var[48..52].try_into().unwrap()), 8); // green length

        let fix = encode_fb_fix(0x9c00_0000, 1080 * 2340 * 4, 4320);
        assert_eq!(fix.len(), 80);
        assert_eq!(u64::from_le_bytes(fix[16..24].try_into().unwrap()), 0x9c00_0000);
        assert_eq!(u32::from_le_bytes(fix[48..52].try_into().unwrap()), 4320);

        let entries = alloc::vec![(String::from("."), 4u8), (String::from("nova-shell"), 8u8)];
        let mut buf = [0u8; 128];
        let (n, used) = encode_dirents64(&entries, 0, &mut buf).unwrap();
        assert_eq!(used, 2);
        assert!(n > 24);
        assert_eq!(buf[18], 4);
        assert_eq!(&buf[19..20], b".");
        let r0 = u16::from_le_bytes(buf[16..18].try_into().unwrap()) as usize;
        assert_eq!(buf[r0 + 18], 8);
        assert_eq!(&buf[r0 + 19..r0 + 29], b"nova-shell");
    }
}
