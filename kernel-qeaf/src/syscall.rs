//! AArch64 Linux userspace syscall ABI implemented in pure Rust by the QEAF
//! bare-metal kernel (NO Linux kernel). `nova-shell` is an unmodified static
//! glibc binary executing at EL0; `svc #0` traps into our Rust vector handler
//! with `x8` = syscall number and `x0..x5` = arguments.
//!
//! Unimplemented syscalls return `-ENOSYS` and are recorded in `trace` (so the
//! pstore/ramoops dump shows exact missing numbers and first arguments).

extern crate alloc;
use alloc::collections::{BTreeMap, VecDeque};
use alloc::string::{String, ToString};
use alloc::vec;
use alloc::vec::Vec;

use crate::vfs::{
    self, encode_dirents64, encode_fb_fix, encode_fb_var, encode_stat, put_u16, put_u32, put_u64,
    DevKind, HandleTarget, Node, OpenFile, SysBackend, Vfs, O_ACCMODE, O_NONBLOCK, O_RDONLY,
    O_WRONLY,
};

// AArch64 asm-generic syscall numbers (verified from unistd.h).
pub const NR_GETCWD: u64 = 17;
pub const NR_EVENTFD2: u64 = 19;
pub const NR_EPOLL_CREATE1: u64 = 20;
pub const NR_EPOLL_CTL: u64 = 21;
pub const NR_EPOLL_PWAIT: u64 = 22;
pub const NR_DUP: u64 = 23;
pub const NR_DUP3: u64 = 24;
pub const NR_INOTIFY_INIT1: u64 = 26;
pub const NR_INOTIFY_ADD_WATCH: u64 = 27;
pub const NR_IOCTL: u64 = 29;
pub const NR_FLOCK: u64 = 32;
pub const NR_MKDIRAT: u64 = 34;
pub const NR_UNLINKAT: u64 = 35;
pub const NR_SYMLINKAT: u64 = 36;
pub const NR_LINKAT: u64 = 37;
pub const NR_RENAMEAT: u64 = 38;
pub const NR_STATFS: u64 = 43;
pub const NR_FSTATFS: u64 = 44;
pub const NR_FTRUNCATE: u64 = 46;
pub const NR_FACCESSAT: u64 = 48;
pub const NR_CHDIR: u64 = 49;
pub const NR_FCHMOD: u64 = 52;
pub const NR_FCHMODAT: u64 = 53;
pub const NR_FCHOWN: u64 = 55;
pub const NR_OPENAT: u64 = 56;
pub const NR_CLOSE: u64 = 57;
pub const NR_PIPE2: u64 = 59;
pub const NR_GETDENTS64: u64 = 61;
pub const NR_LSEEK: u64 = 62;
pub const NR_READ: u64 = 63;
pub const NR_WRITE: u64 = 64;
pub const NR_READV: u64 = 65;
pub const NR_WRITEV: u64 = 66;
pub const NR_PREAD64: u64 = 67;
pub const NR_PWRITE64: u64 = 68;
pub const NR_PSELECT6: u64 = 72;
pub const NR_PPOLL: u64 = 73;
pub const NR_READLINKAT: u64 = 78;
pub const NR_NEWFSTATAT: u64 = 79;
pub const NR_FSTAT: u64 = 80;
pub const NR_FSYNC: u64 = 82;
pub const NR_FDATASYNC: u64 = 83;
pub const NR_TIMERFD_CREATE: u64 = 85;
pub const NR_TIMERFD_SETTIME: u64 = 86;
pub const NR_FCHOWNAT: u64 = 54;
pub const NR_EXIT: u64 = 93;
pub const NR_EXIT_GROUP: u64 = 94;
pub const NR_SET_TID_ADDRESS: u64 = 96;
pub const NR_FUTEX: u64 = 98;
pub const NR_SET_ROBUST_LIST: u64 = 99;
pub const NR_GET_ROBUST_LIST: u64 = 100;
pub const NR_NANOSLEEP: u64 = 101;
pub const NR_GETITIMER: u64 = 102;
pub const NR_SETITIMER: u64 = 103;
pub const NR_CLOCK_GETTIME: u64 = 113;
pub const NR_CLOCK_GETRES: u64 = 114;
pub const NR_CLOCK_NANOSLEEP: u64 = 115;
pub const NR_SCHED_GETPARAM: u64 = 121;
pub const NR_SCHED_SETAFFINITY: u64 = 122;
pub const NR_SCHED_GETAFFINITY: u64 = 123;
pub const NR_SCHED_YIELD: u64 = 124;
pub const NR_KILL: u64 = 129;
pub const NR_TKILL: u64 = 130;
pub const NR_TGKILL: u64 = 131;
pub const NR_RT_SIGACTION: u64 = 134;
pub const NR_RT_SIGPROCMASK: u64 = 135;
pub const NR_RT_SIGPENDING: u64 = 136;
pub const NR_RT_SIGTIMEDWAIT: u64 = 137;
pub const NR_SIGALTSTACK: u64 = 132;
pub const NR_SETGID: u64 = 144;
pub const NR_SETUID: u64 = 146;
pub const NR_TIMES: u64 = 153;
pub const NR_SETPGID: u64 = 154;
pub const NR_GETPGID: u64 = 155;
pub const NR_GETSID: u64 = 156;
pub const NR_SETSID: u64 = 157;
pub const NR_UNAME: u64 = 160;
pub const NR_GETRLIMIT: u64 = 163;
pub const NR_SETRLIMIT: u64 = 164;
pub const NR_GETRUSAGE: u64 = 165;
pub const NR_UMASK: u64 = 166;
pub const NR_PRCTL: u64 = 167;
pub const NR_GETCPU: u64 = 168;
pub const NR_GETTIMEOFDAY: u64 = 169;
pub const NR_SETTIMEOFDAY: u64 = 170;
pub const NR_GETPID: u64 = 172;
pub const NR_GETPPID: u64 = 173;
pub const NR_GETUID: u64 = 174;
pub const NR_GETEUID: u64 = 175;
pub const NR_GETGID: u64 = 176;
pub const NR_GETEGID: u64 = 177;
pub const NR_GETTID: u64 = 178;
pub const NR_SYSINFO: u64 = 179;
pub const NR_SOCKET: u64 = 198;
pub const NR_SOCKETPAIR: u64 = 199;
pub const NR_BIND: u64 = 200;
pub const NR_LISTEN: u64 = 201;
pub const NR_CONNECT: u64 = 203;
pub const NR_GETSOCKNAME: u64 = 204;
pub const NR_GETPEERNAME: u64 = 205;
pub const NR_SENDTO: u64 = 206;
pub const NR_RECVFROM: u64 = 207;
pub const NR_SETSOCKOPT: u64 = 208;
pub const NR_GETSOCKOPT: u64 = 209;
pub const NR_SHUTDOWN: u64 = 210;
pub const NR_SENDMSG: u64 = 211;
pub const NR_RECVMSG: u64 = 212;
pub const NR_BRK: u64 = 214;
pub const NR_MUNMAP: u64 = 215;
pub const NR_MREMAP: u64 = 216;
pub const NR_CLONE: u64 = 220;
pub const NR_EXECVE: u64 = 221;
pub const NR_MMAP: u64 = 222;
pub const NR_MPROTECT: u64 = 226;
pub const NR_MSYNC: u64 = 227;
pub const NR_MADVISE: u64 = 233;
pub const NR_ACCEPT4: u64 = 242;
pub const NR_WAIT4: u64 = 260;
pub const NR_WAITID: u64 = 95;
pub const NR_PRLIMIT64: u64 = 261;
pub const NR_RENAMEAT2: u64 = 276;
pub const NR_GETRANDOM: u64 = 278;
pub const NR_MEMFD_CREATE: u64 = 279;
pub const NR_STATX: u64 = 291;
pub const NR_RSEQ: u64 = 293;
pub const NR_CLONE3: u64 = 435;
pub const NR_CLOSE_RANGE: u64 = 436;
pub const NR_OPENAT2: u64 = 437;
pub const NR_FACCESSAT2: u64 = 439;

// Errno constants.
pub const E2BIG: i32 = 7;
pub const EBADF: i32 = 9;
pub const EAGAIN: i32 = 11;
pub const EBUSY: i32 = 16;
pub const ECHILD: i32 = 10;
pub const EFAULT: i32 = 14;
pub const EINVAL: i32 = 22;
pub const EIO: i32 = 5;
pub const EISDIR: i32 = 21;
pub const EMFILE: i32 = 24;
pub const ENAMETOOLONG: i32 = 36;
pub const ENODEV: i32 = 19;
pub const ENOENT: i32 = 2;
pub const ENOMEM: i32 = 12;
pub const ENOSPC: i32 = 28;
pub const ENOSYS: i32 = 38;
pub const ENOTDIR: i32 = 20;
pub const ENOTSOCK: i32 = 88;
pub const ENOTTY: i32 = 25;
pub const ENXIO: i32 = 6;
pub const EOVERFLOW: i32 = 75;
pub const EPIPE: i32 = 32;
pub const ESPIPE: i32 = 29;
pub const EEXIST: i32 = 17;
pub const ENOTEMPTY: i32 = 39;
pub const EAFNOSUPPORT: i32 = 97;
pub const ECONNREFUSED: i32 = 111;
pub const ENOPROTOOPT: i32 = 92;

pub const MAP_SHARED: u64 = 0x01;
pub const MAP_PRIVATE: u64 = 0x02;
pub const MAP_FIXED: u64 = 0x10;
pub const MAP_ANONYMOUS: u64 = 0x20;

pub const AT_FDCWD_U: u64 = (-100i64) as u64;

/// Trap frame saved by the AArch64 lower-EL synchronous vector handler.
/// Offsets: x0..x30 @0..248, sp_el0 @248, elr_el1 @256, spsr_el1 @264 (272 B).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct TrapFrame {
    pub x: [u64; 31],
    pub sp_el0: u64,
    pub elr: u64,
    pub spsr: u64,
}

/// Virtual memory access + mapping operations for one EL0 address space.
/// Target implementation walks TTBR0 page tables and uses physical RAM pages;
/// host tests implement it with a BTreeMap-backed sparse byte store.
pub trait ProcessMem {
    fn read_user(&self, va: u64, dst: &mut [u8]) -> bool;
    fn write_user(&mut self, va: u64, src: &[u8]) -> bool;
    fn map_user(&mut self, va: u64, len: u64, prot: u32) -> Result<(), i32>;
    fn map_user_phys(&mut self, va: u64, len: u64, prot: u32, pa: u64) -> Result<(), i32>;
    fn unmap_user(&mut self, va: u64, len: u64) -> Result<(), i32>;
    fn protect_user(&mut self, va: u64, len: u64, prot: u32) -> Result<(), i32>;
    fn is_free(&self, va: u64, len: u64) -> bool;
    /// Populate a freshly mmap'd user page from kernel data, bypassing EL0 write
    /// permissions (e.g. MAP_PRIVATE PROT_READ file mappings). Default falls
    /// back to `write_user` (used by host test memory).
    fn populate_user(&mut self, va: u64, src: &[u8]) -> bool { self.write_user(va, src) }
}

pub trait KernelHooks {
    fn now_ns(&self) -> u64;
    fn sleep_ms(&mut self, ms: u32);
    fn poll_devices(&mut self, vfs: &mut Vfs);
    fn console(&mut self, data: &[u8]);
}

pub struct TraceRing {
    pub total_syscalls: u64,
    pub unhandled_count: u64,
    pub unhandled: Vec<(u64, u64, u64, u64)>,
    pub exit_code: Option<i32>,
    pub console: VecDeque<u8>,
}

impl TraceRing {
    pub fn new() -> Self {
        Self {
            total_syscalls: 0,
            unhandled_count: 0,
            unhandled: Vec::with_capacity(64),
            exit_code: None,
            console: VecDeque::with_capacity(65536),
        }
    }
    pub fn push_console(&mut self, data: &[u8]) {
        for &b in data {
            if self.console.len() >= 65536 { self.console.pop_front(); }
            self.console.push_back(b);
        }
    }
    pub fn record_unhandled(&mut self, nr: u64, a0: u64, a1: u64, a2: u64) {
        self.unhandled_count += 1;
        if self.unhandled.len() >= 64 { self.unhandled.remove(0); }
        self.unhandled.push((nr, a0, a1, a2));
    }
}

pub struct SyscallKernel<B: SysBackend, M: ProcessMem, H: KernelHooks> {
    pub vfs: Vfs,
    pub sys: B,
    pub mem: M,
    pub hooks: H,
    pub fds: BTreeMap<i32, OpenFile>,
    pub cwd: String,
    pub brk_base: u64,
    pub brk_cur: u64,
    pub mmap_next: u64,
    pub pid: u64,
    pub umask: u32,
    pub trace: TraceRing,
    pub epoch_base_ns: u64,
    pub start_ns: u64,
    pub fb_mappings: Vec<(u64, u64)>,
    pub set_tid_addr: u64,
    pub random_state: u64,
    pub time_skew_ns: i64,
}

impl<B: SysBackend, M: ProcessMem, H: KernelHooks> SyscallKernel<B, M, H> {
    pub fn new(
        vfs: Vfs, sys: B, mem: M, hooks: H,
        brk_base: u64, epoch_base_ns: u64,
    ) -> Self {
        let start_ns = hooks.now_ns();
        let mut k = Self {
            vfs, sys, mem, hooks,
            fds: BTreeMap::new(),
            cwd: String::from("/"),
            brk_base,
            brk_cur: brk_base,
            mmap_next: 0x2000_0000, // 512 MiB mmap arena
            pid: 1000,
            umask: 0o022,
            trace: TraceRing::new(),
            epoch_base_ns,
            start_ns,
            fb_mappings: Vec::new(),
            set_tid_addr: 0,
            random_state: 0x7263_6161_5177_4f73,
            time_skew_ns: 0,
        };
        k.fds.insert(0, OpenFile { target: HandleTarget::Dev(DevKind::Null), off: 0, flags: O_RDONLY });
        k.fds.insert(1, OpenFile { target: HandleTarget::Dev(DevKind::Tty), off: 0, flags: O_WRONLY });
        k.fds.insert(2, OpenFile { target: HandleTarget::Dev(DevKind::Tty), off: 0, flags: O_WRONLY });
        k
    }

    pub fn set_tty_stdin(&mut self) {
        self.fds.insert(0, OpenFile { target: HandleTarget::Dev(DevKind::Tty), off: 0, flags: O_RDONLY });
    }

    pub fn handle_trap(&mut self, tf: &mut TrapFrame) {
        let nr = tf.x[8];
        let a = [tf.x[0], tf.x[1], tf.x[2], tf.x[3], tf.x[4], tf.x[5]];
        self.trace.total_syscalls += 1;
        let r = self.dispatch(nr, a);
        if let Some(code) = self.trace.exit_code {
            // Keep trap from returning to dead userspace; spin in kernel until
            // outer supervisor loop reaps `exit_code` and reboots/restarts.
            tf.x[0] = 0;
            let _ = code;
            return;
        }
        tf.x[0] = r as u64;
    }

    fn ret_neg(errno: i32) -> i64 { -(errno as i64) }

    fn unhandled(&mut self, nr: u64, a: &[u64; 6]) -> i64 {
        self.trace.record_unhandled(nr, a[0], a[1], a[2]);
        Self::ret_neg(ENOSYS)
    }

    fn now_ns(&self) -> u64 { self.hooks.now_ns().wrapping_sub(self.start_ns) }

    fn realtime_ns(&self) -> i128 {
        self.epoch_base_ns as i128 + self.now_ns() as i128 + self.time_skew_ns as i128
    }

    fn write_timespec(&mut self, ptr: u64, ns: i128) -> Result<(), i32> {
        if ptr == 0 { return Err(-EFAULT); }
        let sec = (ns.div_euclid(1_000_000_000)) as i64;
        let nsec = ns.rem_euclid(1_000_000_000) as i64;
        let mut b = [0u8; 16];
        put_u64(&mut b, 0, sec as u64);
        put_u64(&mut b, 8, nsec as u64);
        if self.mem.write_user(ptr, &b) { Ok(()) } else { Err(-EFAULT) }
    }

    fn read_timespec_ns(&self, ptr: u64) -> Result<i128, i32> {
        if ptr == 0 { return Ok(0); }
        let mut b = [0u8; 16];
        if !self.mem.read_user(ptr, &mut b) { return Err(-EFAULT); }
        let sec = i64::from_le_bytes(b[0..8].try_into().unwrap()) as i128;
        let nsec = i64::from_le_bytes(b[8..16].try_into().unwrap()) as i128;
        Ok(sec * 1_000_000_000 + nsec)
    }

    fn read_cstr(&self, ptr: u64, max: usize) -> Result<String, i32> {
        if ptr == 0 { return Err(-EFAULT); }
        let mut raw = Vec::with_capacity(64);
        for i in 0..max {
            let mut b = [0u8; 1];
            if !self.mem.read_user(ptr + i as u64, &mut b) { return Err(-EFAULT); }
            if b[0] == 0 { break; }
            raw.push(b[0]);
        }
        String::from_utf8(raw).map_err(|_| -EINVAL)
    }

    fn read_u32(&self, ptr: u64) -> Result<u32, i32> {
        let mut b = [0u8; 4];
        if ptr == 0 || !self.mem.read_user(ptr, &mut b) { return Err(-EFAULT); }
        Ok(u32::from_le_bytes(b))
    }

    fn write_u32(&mut self, ptr: u64, v: u32) -> Result<(), i32> {
        if ptr == 0 { return Err(-EFAULT); }
        if self.mem.write_user(ptr, &v.to_le_bytes()) { Ok(()) } else { Err(-EFAULT) }
    }

    fn write_u64(&mut self, ptr: u64, v: u64) -> Result<(), i32> {
        if ptr == 0 { return Err(-EFAULT); }
        if self.mem.write_user(ptr, &v.to_le_bytes()) { Ok(()) } else { Err(-EFAULT) }
    }

    fn at_path(&self, dirfd: u64, path: &str) -> Result<String, i32> {
        if path.starts_with('/') { return Ok(vfs::normalize("/", path)); }
        if dirfd == AT_FDCWD_U { return Ok(vfs::normalize(&self.cwd, path)); }
        let dfd = dirfd as i64;
        if dfd < 0 { return Err(-EBADF); }
        let of = self.fds.get(&(dfd as i32)).ok_or(-EBADF)?;
        match &of.target {
            HandleTarget::Dir(p) => Ok(vfs::normalize(p, path)),
            _ => Err(-ENOTDIR),
        }
    }

    fn alloc_fd(&self, start: i32) -> Result<i32, i32> {
        for fd in start.max(0)..(fd_limit() as i32) {
            if !self.fds.contains_key(&fd) { return Ok(fd); }
        }
        Err(-EMFILE)
    }

    fn insert_at_fd(&mut self, fd: i32, of: OpenFile) -> Result<(), i32> {
        self.fds.insert(fd, of);
        Ok(())
    }

    fn file_stat_for(&self, of: &OpenFile) -> (u32, u64) {
        match &of.target {
            HandleTarget::File(f) => (vfs::S_IFREG | f.borrow().mode, f.borrow().data.len() as u64),
            HandleTarget::Dir(_) => (vfs::S_IFDIR | 0o755, 4096),
            HandleTarget::Dev(_) => (vfs::S_IFCHR | 0o666, 0),
            HandleTarget::Sys(p) => (vfs::S_IFREG | 0o444, self.sys.read(p).map(|v| v.len()).unwrap_or(0) as u64),
            HandleTarget::Pipe { .. } | HandleTarget::Socket { .. } => (vfs::S_IFIFO | 0o600, 0),
            HandleTarget::Event => (vfs::S_IFCHR | 0o600, 0),
        }
    }

    fn fd_is_nonblock(&self, fd: i32) -> bool {
        self.fds.get(&fd).map_or(true, |o| o.flags & O_NONBLOCK != 0)
    }

    fn read_fd(&mut self, fd: i32, out: &mut [u8]) -> Result<usize, i32> {
        // Fast paths for stdout/input/fb0 etc.
        let target = {
            let of = self.fds.get(&fd).ok_or(-EBADF)?;
            of.target.clone()
        };
        match &target {
            HandleTarget::Dev(DevKind::Input(idx)) => {
                let mut written = 0usize;
                loop {
                    while written + 24 <= out.len() {
                        match self.vfs.pop_input_event(*idx) {
                            Some(ev) => {
                                out[written..written + 24].copy_from_slice(&ev.to_bytes());
                                written += 24;
                            }
                            None => break,
                        }
                    }
                    if written > 0 || self.fd_is_nonblock(fd) { break; }
                    self.hooks.poll_devices(&mut self.vfs);
                    if self.vfs.input_ready(*idx) { continue; }
                    self.hooks.sleep_ms(4);
                    // Bounded loop so userspace never deadlocks permanently.
                    break;
                }
                return if written > 0 { Ok(written) } else { Err(-EAGAIN) };
            }
            HandleTarget::Dev(DevKind::Fb0) => {
                // fbdev read from physical framebuffer not required by nova-ui; return 0.
                return Ok(0);
            }
            HandleTarget::Dev(DevKind::Tty) => {
                if self.fd_is_nonblock(fd) { return Err(-EAGAIN); }
                return Ok(0);
            }
            _ => {}
        }
        let of2 = self.fds.get(&fd).cloned().ok_or(-EBADF)?;
        let mut of2 = of2;
        let res = self.vfs.read_target(&mut of2, out, &self.sys);
        if let HandleTarget::File(f) = &of2.target {
            if res.is_ok() {
                self.fds.insert(fd, of2.clone());
                return res.map(|n| { let _ = f; n });
            }
        }
        if res.is_ok() || res != Err(-EAGAIN) || self.fd_is_nonblock(fd) {
            self.fds.insert(fd, of2);
            return res;
        }
        // Blocking pipe/socket/event: poll briefly then return -EAGAIN if still empty.
        for _ in 0..50 {
            self.hooks.poll_devices(&mut self.vfs);
            self.hooks.sleep_ms(4);
            of2.off = self.fds.get(&fd).map(|x| x.off).unwrap_or(of2.off);
            match self.vfs.read_target(&mut of2, out, &self.sys) {
                Ok(n) => { self.fds.insert(fd, of2); return Ok(n); }
                Err(e) if e != -EAGAIN => return Err(e),
                Err(_) => {}
            }
        }
        Err(-EAGAIN)
    }

    fn write_fd(&mut self, fd: i32, data: &[u8]) -> Result<usize, i32> {
        let target = self.fds.get(&fd).ok_or(-EBADF)?.target.clone();
        if matches!(target, HandleTarget::Dev(DevKind::Tty)) {
            self.hooks.console(data);
            self.trace.push_console(data);
            return Ok(data.len());
        }
        let mut of = self.fds.get(&fd).cloned().ok_or(-EBADF)?;
        let r = self.vfs.write_target(&mut of, data, &mut self.sys);
        self.fds.insert(fd, of);
        r
    }

    fn do_open(&mut self, path: &str, flags: u32, mode: u32) -> Result<i32, i32> {
        if path.is_empty() { return Err(-ENOENT); }
        if path.len() > 4096 { return Err(-ENAMETOOLONG); }
        // /proc/self/fd/N -> duplicate fd semantics not needed for open, handle basic.
        let of = self.vfs.open(path, flags, mode & !self.umask, &mut self.sys)?;
        let fd = self.alloc_fd(3)?;
        self.insert_at_fd(fd, of)?;
        Ok(fd)
    }

    pub fn dispatch(&mut self, nr: u64, a: [u64; 6]) -> i64 {
        let r = self.dispatch_inner(nr, a);
        r
    }

    fn dispatch_inner(&mut self, nr: u64, a: [u64; 6]) -> i64 {
        match nr {
            NR_GETCWD => {
                let bytes = self.cwd.as_bytes();
                if bytes.len() + 1 > a[1] as usize { return Self::ret_neg(34); } // -ERANGE
                let mut b = bytes.to_vec(); b.push(0);
                if !self.mem.write_user(a[0], &b) { return Self::ret_neg(EFAULT); }
                (bytes.len() + 1) as i64
            }
            NR_OPENAT => {
                let p = match self.read_cstr(a[1], 4096) { Ok(s) => s, Err(e) => return Self::ret_neg(-e) };
                let full = match self.at_path(a[0], &p) { Ok(s) => s, Err(e) => return e as i64 };
                match self.do_open(&full, a[2] as u32, a[3] as u32) {
                    Ok(fd) => fd as i64,
                    Err(e) => e as i64,
                }
            }
            NR_OPENAT2 => {
                // openat2(dirfd=a[0], pathname=a[1], how=a[2], size=a[3]).
                let how_ptr = a[2];
                let path_ptr = a[1];
                let p = match self.read_cstr(path_ptr, 4096) { Ok(s) => s, Err(e) => return e as i64 };
                if how_ptr == 0 { return Self::ret_neg(EFAULT); }
                let flags = self.read_u32(how_ptr).unwrap_or(0);
                let mut mb = [0u8; 8];
                let mode = if self.mem.read_user(how_ptr + 8, &mut mb) { u64::from_le_bytes(mb) as u32 } else { 0 };
                let full = match self.at_path(a[0], &p) { Ok(s) => s, Err(e) => return e as i64 };
                match self.do_open(&full, flags, mode) {
                    Ok(fd) => fd as i64,
                    Err(e) => e as i64,
                }
            }
            NR_CLOSE => {
                if a[0] < 0 || a[0] >= fd_limit() as u64 { return Self::ret_neg(EBADF); }
                self.fds.remove(&(a[0] as i32));
                0
            }
            NR_DUP | NR_DUP3 => {
                let oldfd = a[0] as i32;
                let mut newfd = if nr == NR_DUP { self.alloc_fd(0).unwrap_or(-1) } else { a[1] as i32 };
                if newfd < 0 { return Self::ret_neg(EBADF); }
                if !self.fds.contains_key(&oldfd) { return Self::ret_neg(EBADF); }
                if nr == NR_DUP3 && oldfd == newfd { return Self::ret_neg(EINVAL); }
                if nr == NR_DUP {
                    newfd = match self.alloc_fd(0) { Ok(v) => v, Err(e) => return e as i64 };
                } else {
                    self.fds.remove(&newfd);
                }
                let of = self.fds[&oldfd].clone();
                self.fds.insert(newfd, of);
                newfd as i64
            }
            NR_READ => {
                if a[1] == 0 && a[2] > 0 { return 0; }
                if a[2] == 0 { return 0; }
                let fd = a[0] as i32;
                if !self.fds.contains_key(&fd) { return Self::ret_neg(EBADF); }
                // POSIX permits short reads; cap temporary kernel buffer at
                // 512 KiB per syscall so glibc loops cleanly on larger reads.
                let count = (a[2] as usize).min(512 * 1024);
                let mut buf = vec![0u8; count];
                match self.read_fd(fd, &mut buf) {
                    Ok(n) => {
                        if n > 0 && !self.mem.write_user(a[1], &buf[..n]) { return Self::ret_neg(EFAULT); }
                        n as i64
                    }
                    Err(e) => e as i64,
                }
            }
            NR_WRITE => {
                let fd = a[0] as i32;
                if !self.fds.contains_key(&fd) { return Self::ret_neg(EBADF); }
                if a[2] == 0 { return 0; }
                // POSIX permits short reads; cap temporary kernel buffer at
                // 512 KiB per syscall so glibc loops cleanly on larger reads.
                let count = (a[2] as usize).min(512 * 1024);
                let mut buf = vec![0u8; count];
                if !self.mem.read_user(a[1], &mut buf) { return Self::ret_neg(EFAULT); }
                match self.write_fd(fd, &buf) {
                    Ok(n) => n as i64,
                    Err(e) => e as i64,
                }
            }
            NR_READV | NR_WRITEV => self.rw_vector(&a, nr == NR_READV),
            NR_PREAD64 | NR_PWRITE64 => {
                let fd = a[0] as i32;
                if !self.fds.contains_key(&fd) { return Self::ret_neg(EBADF); }
                let old_off = self.fds[&fd].off;
                self.fds.get_mut(&fd).unwrap().off = a[3];
                let cnt = (a[2] as usize).min(512 * 1024);
                let mut buf = vec![0u8; cnt];
                let out = if nr == NR_PREAD64 {
                    match self.read_fd(fd, &mut buf) {
                        Ok(n) => {
                            if n > 0 && !self.mem.write_user(a[1], &buf[..n]) { Self::ret_neg(EFAULT) } else { n as i64 }
                        }
                        Err(e) => e as i64,
                    }
                } else {
                    if !self.mem.read_user(a[1], &mut buf) { Self::ret_neg(EFAULT) }
                    else {
                        match self.write_fd(fd, &buf) { Ok(n) => n as i64, Err(e) => e as i64 }
                    }
                };
                if let Some(o) = self.fds.get_mut(&fd) { o.off = old_off; }
                out
            }
            NR_LSEEK => {
                let fd = a[0] as i32;
                let whence = a[2] as i32;
                let offset = a[1] as i64;
                let of = match self.fds.get(&fd).cloned() { Some(o) => o, None => return Self::ret_neg(EBADF) };
                if matches!(of.target, HandleTarget::Pipe { .. } | HandleTarget::Socket { .. } | HandleTarget::Dev(DevKind::Input(_))) {
                    return Self::ret_neg(ESPIPE);
                }
                let size = self.file_stat_for(&of).1 as i64;
                let noff: i64 = match whence {
                    0 => offset,
                    1 => of.off as i64 + offset,
                    2 => size + offset,
                    _ => return Self::ret_neg(EINVAL),
                };
                if noff < 0 { return Self::ret_neg(EINVAL); }
                if let Some(o) = self.fds.get_mut(&fd) { o.off = noff as u64; }
                noff
            }
            NR_FSTAT => {
                let fd = a[0] as i32;
                if !self.fds.contains_key(&fd) { return Self::ret_neg(EBADF); }
                let (mode, size) = self.file_stat_for(&self.fds[&fd]);
                let st = encode_stat(mode, size, fd as u64 + 1);
                if self.mem.write_user(a[1], &st) { 0 } else { Self::ret_neg(EFAULT) }
            }
            NR_NEWFSTATAT => {
                let flags = a[3] as u32;
                let p = match self.read_cstr(a[1], 4096) { Ok(s) => s, Err(e) => return e as i64 };
                let full = match self.at_path(a[0], &p) { Ok(s) => s, Err(e) => return e as i64 };
                let node = if flags & 0x100 != 0 { self.vfs.lstat_node(&full, &self.sys) } else { self.vfs.lookup(&full, &self.sys) };
                match node {
                    Ok(Node::File(f)) => {
                        let st = encode_stat(vfs::S_IFREG | f.borrow().mode, f.borrow().data.len() as u64, hash_path(&full));
                        if self.mem.write_user(a[2], &st) { 0 } else { Self::ret_neg(EFAULT) }
                    }
                    Ok(n) => {
                        let st = encode_stat(n.mode(), if matches!(n, Node::Dir { .. }) { 4096 } else { 0 }, hash_path(&full));
                        if self.mem.write_user(a[2], &st) { 0 } else { Self::ret_neg(EFAULT) }
                    }
                    Err(e) => e as i64,
                }
            }
            NR_STATX => {
                let p = match self.read_cstr(a[1], 4096) { Ok(s) => s, Err(e) => return e as i64 };
                let full = match self.at_path(a[0], &p) { Ok(s) => s, Err(e) => return e as i64 };
                match self.vfs.lookup(&full, &self.sys) {
                    Ok(n) => {
                        let size = match &n { Node::File(f) => f.borrow().data.len() as u64, _ => 0 };
                        let mut b = [0u8; 256];
                        put_u32(&mut b, 0, 0x7ff); // stx_mask = STATX_BASIC_STATS
                        put_u32(&mut b, 4, 4096); // stx_blksize
                        put_u32(&mut b, 16, 1); // nlink
                        put_u16(&mut b, 28, (n.mode() & 0xffff) as u16);
                        put_u64(&mut b, 32, hash_path(&full));
                        put_u64(&mut b, 40, size);
                        put_u64(&mut b, 48, (size + 511) / 512);
                        for t in [64usize, 80, 96, 112] {
                            put_u64(&mut b, t, 1_700_000_000);
                            put_u32(&mut b, t + 8, 0);
                        }
                        if self.mem.write_user(a[3], &b) { 0 } else { Self::ret_neg(EFAULT) }
                    }
                    Err(e) => e as i64,
                }
            }
            NR_GETDENTS64 => {
                let fd = a[0] as i32;
                let off_index = match self.fds.get(&fd) {
                    Some(o) => match &o.target {
                        HandleTarget::Dir(p) => {
                            let p = p.clone();
                            let off = o.off as usize;
                            (p, off)
                        }
                        _ => return Self::ret_neg(ENOTDIR),
                    },
                    None => return Self::ret_neg(EBADF),
                };
                let (dirpath, start_idx) = off_index;
                let entries = match self.vfs.list_dir(&dirpath, &self.sys) { Ok(e) => e, Err(e) => return e as i64 };
                let mut buf = vec![0u8; (a[2] as usize).min(65536)];
                match encode_dirents64(&entries, start_idx, &mut buf) {
                    Ok((nbytes, consumed)) => {
                        if nbytes > 0 && !self.mem.write_user(a[1], &buf[..nbytes]) { return Self::ret_neg(EFAULT); }
                        if let Some(o) = self.fds.get_mut(&fd) { o.off += consumed as u64; }
                        nbytes as i64
                    }
                    Err(e) => e as i64,
                }
            }
            NR_IOCTL => self.do_ioctl(a[0] as i32, a[1] as u32, a[2]),
            NR_FLOCK => if self.fds.contains_key(&(a[0] as i32)) { 0 } else { Self::ret_neg(EBADF) },
            NR_FACCESSAT | NR_FACCESSAT2 => {
                let p = match self.read_cstr(a[1], 4096) { Ok(s) => s, Err(e) => return e as i64 };
                let full = match self.at_path(a[0], &p) { Ok(s) => s, Err(e) => return e as i64 };
                match self.vfs.lookup(&full, &self.sys) { Ok(_) => 0, Err(e) => e as i64 }
            }
            NR_CHDIR => {
                let p = match self.read_cstr(a[0], 4096) { Ok(s) => s, Err(e) => return e as i64 };
                let full = match self.at_path(AT_FDCWD_U, &p) { Ok(s) => s, Err(e) => return e as i64 };
                match self.vfs.lookup(&full, &self.sys) {
                    Ok(Node::Dir { .. }) => { self.cwd = full; 0 }
                    Ok(_) => Self::ret_neg(ENOTDIR),
                    Err(e) => e as i64,
                }
            }
            NR_MKDIRAT => {
                let p = match self.read_cstr(a[1], 4096) { Ok(s) => s, Err(e) => return e as i64 };
                let full = match self.at_path(a[0], &p) { Ok(s) => s, Err(e) => return e as i64 };
                match self.vfs.mkdir(&full, a[2] as u32, &self.sys) { Ok(_) => 0, Err(e) => e as i64 }
            }
            NR_UNLINKAT => {
                let p = match self.read_cstr(a[1], 4096) { Ok(s) => s, Err(e) => return e as i64 };
                let full = match self.at_path(a[0], &p) { Ok(s) => s, Err(e) => return e as i64 };
                let is_dir = a[2] & 0x200 != 0; // AT_REMOVEDIR
                match self.vfs.unlink(&full, is_dir, &self.sys) { Ok(_) => 0, Err(e) => e as i64 }
            }
            NR_RENAMEAT | NR_RENAMEAT2 => {
                let p1 = match self.read_cstr(a[1], 4096) { Ok(s) => s, Err(e) => return e as i64 };
                let p2 = match self.read_cstr(a[3], 4096) { Ok(s) => s, Err(e) => return e as i64 };
                let f1 = match self.at_path(a[0], &p1) { Ok(s) => s, Err(e) => return e as i64 };
                let f2 = match self.at_path(a[2], &p2) { Ok(s) => s, Err(e) => return e as i64 };
                match self.vfs.rename(&f1, &f2) { Ok(_) => 0, Err(e) => e as i64 }
            }
            NR_READLINKAT => self.do_readlinkat(&a),
            NR_FTRUNCATE => {
                let fd = a[0] as i32;
                let len = (a[1] as usize).min(64 * 1024 * 1024);
                match self.fds.get(&fd).cloned() {
                    Some(of) => match of.target {
                        HandleTarget::File(f) => { f.borrow_mut().data.resize(len, 0); 0 }
                        _ => Self::ret_neg(EINVAL),
                    },
                    None => Self::ret_neg(EBADF),
                }
            }
            NR_FCHMOD | NR_FCHMODAT | NR_FCHOWN | NR_FCHOWNAT => 0,
            NR_FSYNC | NR_FDATASYNC | NR_MADVISE | NR_MSYNC => 0,
            NR_FCNTL => self.do_fcntl(a[0] as i32, a[1] as u32, a[2]),
            NR_PIPE2 => {
                if a[0] == 0 { return Self::ret_neg(EFAULT); }
                let (r, w) = Vfs::make_pipe();
                let mut rf = r; rf.flags = a[1] as u32;
                let mut wf = w; wf.flags = (a[1] as u32) | O_WRONLY;
                let rfd = match self.alloc_fd(0) { Ok(v) => v, Err(e) => return e as i64 };
                self.fds.insert(rfd, rf);
                let wfd = match self.alloc_fd(0) { Ok(v) => v, Err(e) => { self.fds.remove(&rfd); return e as i64; } };
                self.fds.insert(wfd, wf);
                let bytes = { let mut b = [0u8; 8]; put_u32(&mut b, 0, rfd as u32); put_u32(&mut b, 4, wfd as u32); b };
                if self.mem.write_user(a[0], &bytes) { 0 } else { Self::ret_neg(EFAULT) }
            }
            NR_PPOLL => self.do_ppoll(a[0], a[1] as usize, a[2]),
            NR_PSELECT6 => self.do_pselect6(&a),
            NR_BRK => {
                let req = a[0];
                if req == 0 { return self.brk_cur as i64; }
                if req < self.brk_base || req > self.brk_base.saturating_add(512 * 1024 * 1024) {
                    return self.brk_cur as i64;
                }
                let old_page_end = (self.brk_cur + 4095) & !4095;
                let new_page_end = (req + 4095) & !4095;
                if new_page_end > old_page_end {
                    let len = new_page_end - old_page_end;
                    if self.mem.map_user(old_page_end, len, 3).is_err() { return self.brk_cur as i64; }
                } else if new_page_end < old_page_end {
                    let _ = self.mem.unmap_user(new_page_end, old_page_end - new_page_end);
                }
                self.brk_cur = req;
                self.brk_cur as i64
            }
            NR_MMAP => self.do_mmap(&a),
            NR_MUNMAP => {
                let va = a[0] & !4095;
                let len = (a[1] + 4095) & !4095;
                if va != a[0] || len == 0 { return Self::ret_neg(EINVAL); }
                match self.mem.unmap_user(va, len) { Ok(_) => 0, Err(e) => e as i64 }
            }
            NR_MPROTECT => {
                let va = a[0] & !4095;
                let len = (a[1] + 4095) & !4095;
                if va != a[0] { return Self::ret_neg(EINVAL); }
                match self.mem.protect_user(va, len, a[2] as u32) { Ok(_) => 0, Err(e) => e as i64 }
            }
            NR_MREMAP => {
                // mremap(old_addr, old_size, new_size, flags, new_addr)
                let old_len = (a[1] + 4095) & !4095;
                let new_len = (a[2] + 4095) & !4095;
                if new_len <= old_len { return a[0] as i64; }
                if a[3] & 1 != 0 { // MREMAP_MAYMOVE
                    let new_va = self.alloc_mmap_len(new_len);
                    if self.mem.map_user(new_va, new_len, 3).is_err() { return Self::ret_neg(ENOMEM); }
                    // Copy old contents page chunk by chunk.
                    let mut tmp = vec![0u8; 4096];
                    for off in (0..old_len).step_by(4096) {
                        if self.mem.read_user(a[0] + off, &mut tmp) {
                            self.mem.write_user(new_va + off, &tmp);
                        }
                    }
                    let _ = self.mem.unmap_user(a[0], old_len);
                    return new_va as i64;
                }
                if self.mem.map_user(a[0] + old_len, new_len - old_len, 3).is_ok() {
                    a[0] as i64
                } else { Self::ret_neg(ENOMEM) }
            }
            228..=231 => 0, // mlock/munlock/mlockall/munlockall
            NR_EXIT | NR_EXIT_GROUP => {
                self.trace.exit_code = Some(a[0] as i32);
                self.trace.exit_code.unwrap() as i64
            }
            NR_SET_TID_ADDRESS => { self.set_tid_addr = a[0]; self.pid as i64 }
            NR_SET_ROBUST_LIST | NR_GET_ROBUST_LIST => 0,
            NR_RSEQ => Self::ret_neg(ENOSYS),
            NR_GETPID | NR_GETTID => self.pid as i64,
            NR_GETPPID | NR_GETSID | NR_GETPGID => 1,
            NR_GETUID | NR_GETEUID | NR_GETGID | NR_GETEGID | NR_SETUID | NR_SETGID | NR_SETSID | NR_SETPGID => {
                if nr == NR_SETSID { return self.pid as i64; }
                0
            }
            NR_CLOCK_GETTIME => {
                let clk = a[0] as i32;
                if clk < 0 || clk > 12 { return Self::ret_neg(EINVAL); }
                let ns: i128 = match clk {
                    0 | 5 | 8 | 9 | 11 => self.realtime_ns(),
                    _ => self.now_ns() as i128,
                };
                match self.write_timespec(a[1], ns) { Ok(_) => 0, Err(e) => e as i64 }
            }
            NR_CLOCK_GETRES => {
                match self.write_timespec(a[1], 1_000_000) { Ok(_) => 0, Err(e) => e as i64 }
            }
            NR_GETTIMEOFDAY => {
                if a[0] != 0 {
                    let ns = self.realtime_ns();
                    let sec = ns.div_euclid(1_000_000_000) as i64;
                    let usec = ns.rem_euclid(1_000_000_000) as i64 / 1000;
                    let mut b = [0u8; 16];
                    put_u64(&mut b, 0, sec as u64); put_u64(&mut b, 8, usec as u64);
                    if !self.mem.write_user(a[0], &b) { return Self::ret_neg(EFAULT); }
                }
                if a[1] != 0 && !self.mem.write_user(a[1], &[0u8; 8]) { return Self::ret_neg(EFAULT); }
                0
            }
            NR_SETTIMEOFDAY => {
                if a[0] != 0 {
                    if let Ok(ns) = self.read_timespec_ns(a[0]) {
                        self.time_skew_ns = (ns - (self.epoch_base_ns as i128 + self.now_ns() as i128)) as i64;
                    }
                }
                0
            }
            NR_NANOSLEEP | NR_CLOCK_NANOSLEEP => {
                let req_ptr = if nr == NR_CLOCK_NANOSLEEP { a[2] } else { a[0] };
                if req_ptr == 0 { return Self::ret_neg(EFAULT); }
                let req_ns = match self.read_timespec_ns(req_ptr) { Ok(v) if v >= 0 => v, _ => return Self::ret_neg(EINVAL) };
                let total_ms = ((req_ns + 999_999) / 1_000_000) as u64;
                self.sleep_interruptible_ms(total_ms.min(5000));
                0
            }
            NR_GETRANDOM => {
                let n = (a[1] as usize).min(65536);
                let mut buf = vec![0u8; n];
                for b in buf.iter_mut() {
                    self.random_state ^= self.random_state << 13;
                    self.random_state ^= self.random_state >> 7;
                    self.random_state ^= self.random_state << 17;
                    *b = (self.random_state >> 32) as u8;
                }
                if self.mem.write_user(a[0], &buf) { n as i64 } else { Self::ret_neg(EFAULT) }
            }
            NR_UNAME => {
                let mut b = [0u8; 390];
                let fields: [&[u8]; 6] = [
                    b"Linux", b"nova-qeaf", b"6.1.0-qeaf", b"#1 SMP PREEMPT QEAF Rust no_std", b"aarch64", b"localdomain",
                ];
                for (i, s) in fields.iter().enumerate() {
                    let off = i * 65;
                    let n = s.len().min(64);
                    b[off..off + n].copy_from_slice(&s[..n]);
                }
                if self.mem.write_user(a[0], &b) { 0 } else { Self::ret_neg(EFAULT) }
            }
            NR_SYSINFO => {
                let mut b = [0u8; 112];
                put_u64(&mut b, 0, self.now_ns() / 1_000_000_000);
                put_u64(&mut b, 8, 1500); // loads[0..3] ~ 0.15
                put_u64(&mut b, 16, 1000);
                put_u64(&mut b, 24, 500);
                put_u64(&mut b, 32, 4u64 * 1024 * 1024 * 1024 / 4096 * 4096); // totalram (bytes)
                put_u64(&mut b, 40, 2u64 * 1024 * 1024 * 1024); // freeram
                put_u16(&mut b, 80, 1); // procs
                put_u64(&mut b, 88, 0);
                put_u64(&mut b, 96, 0);
                put_u32(&mut b, 104, 1); // mem_unit
                if self.mem.write_user(a[0], &b) { 0 } else { Self::ret_neg(EFAULT) }
            }
            NR_PRLIMIT64 => {
                let old_ptr = a[3];
                if old_ptr != 0 {
                    let res = a[1];
                    let (cur, max) = match res {
                        3 => (8 * 1024 * 1024u64, 8 * 1024 * 1024u64), // RLIMIT_STACK
                        7 => (4096u64, 4096u64),                     // RLIMIT_NOFILE
                        4 => (0u64, 0u64),                           // RLIMIT_CORE
                        _ => (u64::MAX, u64::MAX),
                    };
                    let mut b = [0u8; 16]; put_u64(&mut b, 0, cur); put_u64(&mut b, 8, max);
                    if !self.mem.write_user(old_ptr, &b) { return Self::ret_neg(EFAULT); }
                }
                0
            }
            NR_GETRLIMIT | NR_SETRLIMIT => {
                // getrlimit(resource=a[0], rlim=a[1]) / setrlimit(resource=a[0], rlim=a[1]).
                if nr == NR_GETRLIMIT && a[1] != 0 {
                    let mut b = [0u8; 16];
                    let m = if a[0] == 7 { 4096u64 } else { u64::MAX };
                    put_u64(&mut b, 0, if a[0] == 4 { 0 } else { m }); put_u64(&mut b, 8, m);
                    if !self.mem.write_user(a[1], &b) { return Self::ret_neg(EFAULT); }
                }
                0
            }
            NR_GETRUSAGE => {
                if a[1] != 0 { self.mem.write_user(a[1], &[0u8; 144]); }
                0
            }
            NR_TIMES => {
                if a[0] != 0 {
                    let ticks = self.now_ns() / 10_000_000; // CLK_TCK=100
                    let mut b = [0u8; 32];
                    put_u64(&mut b, 0, ticks); put_u64(&mut b, 8, ticks / 10);
                    self.mem.write_user(a[0], &b);
                }
                (self.now_ns() / 10_000_000) as i64
            }
            NR_UMASK => { let old = self.umask; self.umask = a[0] as u32 & 0o777; old as i64 }
            NR_PRCTL => {
                if a[0] == 16 && a[1] != 0 {
                    let mut b = [0u8; 16]; b[..10].copy_from_slice(b"nova-shell");
                    self.mem.write_user(a[1], &b);
                }
                0
            }
            NR_GETCPU => {
                if a[0] != 0 { self.write_u32(a[0], 0).ok(); }
                if a[1] != 0 { self.write_u32(a[1], 0).ok(); }
                0
            }
            NR_SCHED_YIELD => { self.hooks.poll_devices(&mut self.vfs); 0 }
            NR_SCHED_GETAFFINITY => {
                let n = (a[1] as usize).min(8);
                if a[2] == 0 { return Self::ret_neg(EFAULT); }
                let b = vec![0xffu8; n];
                if self.mem.write_user(a[2], &b) { n as i64 } else { Self::ret_neg(EFAULT) }
            }
            NR_SCHED_SETAFFINITY | NR_SCHED_GETPARAM => 0,
            NR_RT_SIGACTION | NR_RT_SIGPROCMASK | NR_SIGALTSTACK | NR_KILL | NR_TKILL | NR_TGKILL => {
                if nr == NR_RT_SIGACTION && a[3] != 0 {
                    // AArch64 struct sigaction: handler(8), flags(8), restorer(8), mask(8) = 32 B.
                    self.mem.write_user(a[3], &[0u8; 32]);
                }
                if nr == NR_RT_SIGPROCMASK && a[2] != 0 {
                    self.mem.write_user(a[2], &[0u8; 8]);
                }
                0
            }
            NR_RT_SIGPENDING => {
                if a[0] != 0 { self.mem.write_user(a[0], &[0u8; 8]); }
                0
            }
            NR_RT_SIGTIMEDWAIT => Self::ret_neg(EAGAIN),
            92 | 90 | 91 => 0, // personality / capget / capset
            NR_CLONE | NR_CLONE3 | NR_EXECVE => self.unhandled(nr, &a),
            NR_WAIT4 | NR_WAITID => Self::ret_neg(ECHILD),
            NR_CLOSE_RANGE => {
                if a[2] != 0 { return Self::ret_neg(EINVAL); }
                let first = a[0] as i32; let last = a[1] as i32;
                let keys: Vec<i32> = self.fds.keys().filter(|&&k| k >= first && k <= last).copied().collect();
                for k in keys { self.fds.remove(&k); }
                0
            }
            NR_FUTEX => {
                // Single-threaded user process: FUTEX_WAIT returns EAGAIN when val matches
                // (glibc uses this to detect stale waits and falls back cleanly).
                let op = (a[1] & 0x7f) as u32;
                match op {
                    0 | 9 => { // FUTEX_WAIT / FUTEX_WAIT_BITSET
                        let cur = self.read_u32(a[0]).unwrap_or(0);
                        if cur != a[2] as u32 { Self::ret_neg(EAGAIN) }
                        else { self.sleep_interruptible_ms(5); Self::ret_neg(EAGAIN) }
                    }
                    1 | 10 => 0, // FUTEX_WAKE / FUTEX_WAKE_BITSET
                    _ => Self::ret_neg(ENOSYS),
                }
            }
            NR_MEMFD_CREATE => {
                let name = self.read_cstr(a[0], 255).unwrap_or_else(|_| String::from("memfd")).to_string();
                let path = alloc::format!("/tmp/.memfd.{}", name);
                self.vfs.write_file_bytes(&path, &[], 0o600);
                match self.do_open(&path, 2, 0o600) { Ok(fd) => fd as i64, Err(e) => e as i64 }
            }
            NR_EVENTFD2 | NR_INOTIFY_INIT1 | NR_TIMERFD_CREATE | NR_EPOLL_CREATE1 => {
                let fd = match self.alloc_fd(0) { Ok(v) => v, Err(e) => return e as i64 };
                self.fds.insert(fd, OpenFile { target: HandleTarget::Event, off: 0, flags: a[0] as u32 });
                fd as i64
            }
            NR_INOTIFY_ADD_WATCH | NR_EPOLL_CTL | NR_TIMERFD_SETTIME | NR_EPOLL_PWAIT => {
                if nr == NR_EPOLL_PWAIT {
                    let to = a[3] as i64;
                    let ms = if to < 0 { 50 } else { to.min(100) as u32 };
                    self.sleep_interruptible_ms(ms as u64);
                    return 0;
                }
                if nr == NR_INOTIFY_ADD_WATCH { return 1; }
                0
            }
            NR_SOCKET => {
                if a[0] as u32 != 1 { // only AF_UNIX = 1 emulated
                    return Self::ret_neg(EAFNOSUPPORT);
                }
                let fd = match self.alloc_fd(0) { Ok(v) => v, Err(e) => return e as i64 };
                self.fds.insert(fd, OpenFile {
                    target: HandleTarget::Socket { rx: alloc::rc::Rc::new(core::cell::RefCell::new(VecDeque::new())), tx: alloc::rc::Rc::new(core::cell::RefCell::new(VecDeque::new())) },
                    off: 0, flags: a[1] as u32,
                });
                fd as i64
            }
            NR_SOCKETPAIR => {
                if a[0] as u32 != 1 { return Self::ret_neg(EAFNOSUPPORT); }
                let fd1 = match self.alloc_fd(0) { Ok(v) => v, Err(e) => return e as i64 };
                let fd2 = match self.alloc_fd(0) { Ok(v) => v, Err(e) => return e as i64 };
                let q1 = alloc::rc::Rc::new(core::cell::RefCell::new(VecDeque::new()));
                let q2 = alloc::rc::Rc::new(core::cell::RefCell::new(VecDeque::new()));
                self.fds.insert(fd1, OpenFile { target: HandleTarget::Socket { rx: q1.clone(), tx: q2.clone() }, off: 0, flags: a[1] as u32 });
                self.fds.insert(fd2, OpenFile { target: HandleTarget::Socket { rx: q2, tx: q1 }, off: 0, flags: a[1] as u32 });
                // socketpair(domain=a[0], type=a[1], protocol=a[2], sv=a[3]).
                let mut b = [0u8; 8]; put_u32(&mut b, 0, fd1 as u32); put_u32(&mut b, 4, fd2 as u32);
                if self.mem.write_user(a[3], &b) { 0 } else { Self::ret_neg(EFAULT) }
            }
            NR_BIND | NR_LISTEN | NR_SHUTDOWN => 0,
            NR_CONNECT | NR_ACCEPT4 => Self::ret_neg(ECONNREFUSED),
            NR_GETSOCKNAME | NR_GETPEERNAME => {
                if a[2] != 0 { self.mem.write_user(a[2], &[0u8; 2]); }
                0
            }
            NR_GETSOCKOPT => {
                if a[3] != 0 {
                    let mut lb = [0u8; 4];
                    if !self.mem.read_user(a[3], &mut lb) { return Self::ret_neg(EFAULT); }
                    let len = u32::from_le_bytes(lb) as usize;
                    let zeros = [0u8; 16];
                    let n = len.min(16);
                    self.mem.write_user(a[2], &zeros[..n]);
                    self.write_u32(a[3], n as u32).ok();
                }
                0
            }
            NR_SETSOCKOPT => 0,
            NR_SENDTO => self.send_like_fd(a[0] as i32, a[1], a[2] as usize),
            NR_RECVFROM => self.recv_like_fd(a[0] as i32, a[1], a[2] as usize),
            NR_SENDMSG | NR_RECVMSG => {
                // struct msghdr: name@0(8), namelen@8(4+pad4), iov@16(8), iovlen@24(8)
                let mut mb = [0u8; 32];
                if !self.mem.read_user(a[1], &mut mb) { return Self::ret_neg(EFAULT); }
                let iov_ptr = u64::from_le_bytes(mb[16..24].try_into().unwrap());
                let iovlen = u64::from_le_bytes(mb[24..32].try_into().unwrap()) as usize;
                self.rw_vector(&[a[0], iov_ptr, iovlen.min(1024) as u64, 0, 0, 0], nr == NR_RECVMSG)
            }
            _ => self.unhandled(nr, &a),
        }
    }

    fn sleep_interruptible_ms(&mut self, ms: u64) {
        let mut left = ms;
        while left > 0 {
            let step = left.min(4) as u32;
            self.hooks.poll_devices(&mut self.vfs);
            self.hooks.sleep_ms(step);
            if self.trace.exit_code.is_some() { return; }
            left -= step as u64;
        }
    }

    fn rw_vector(&mut self, a: &[u64; 6], is_read: bool) -> i64 {
        let fd = a[0] as i32;
        if !self.fds.contains_key(&fd) { return Self::ret_neg(EBADF); }
        let iov_ptr = a[1];
        let iovlen = (a[2] as usize).min(1024);
        let mut total: i64 = 0;
        for i in 0..iovlen {
            let mut ib = [0u8; 16];
            if !self.mem.read_user(iov_ptr + (i * 16) as u64, &mut ib) { return Self::ret_neg(EFAULT); }
            let base = u64::from_le_bytes(ib[0..8].try_into().unwrap());
            let len = (u64::from_le_bytes(ib[8..16].try_into().unwrap()) as usize).min(512 * 1024);
            if len == 0 { continue; }
            if is_read {
                let mut buf = vec![0u8; len];
                match self.read_fd(fd, &mut buf) {
                    Ok(n) => {
                        if !self.mem.write_user(base, &buf[..n]) { return Self::ret_neg(EFAULT); }
                        total += n as i64;
                        if n < len { break; }
                    }
                    Err(e) => { if total == 0 { return e as i64; } else { break; } }
                }
            } else {
                let mut buf = vec![0u8; len];
                if !self.mem.read_user(base, &mut buf) { return Self::ret_neg(EFAULT); }
                match self.write_fd(fd, &buf) {
                    Ok(n) => {
                        total += n as i64;
                        if n < len { break; }
                    }
                    Err(e) => { if total == 0 { return e as i64; } else { break; } }
                }
            }
        }
        total
    }

    fn send_like_fd(&mut self, fd: i32, buf: u64, len: usize) -> i64 {
        let len = len.min(65536);
        let mut b = vec![0u8; len];
        if !self.mem.read_user(buf, &mut b) { return Self::ret_neg(EFAULT); }
        match self.write_fd(fd, &b) { Ok(n) => n as i64, Err(e) => e as i64 }
    }

    fn recv_like_fd(&mut self, fd: i32, buf: u64, len: usize) -> i64 {
        let len = len.min(65536);
        let mut b = vec![0u8; len];
        match self.read_fd(fd, &mut b) {
            Ok(n) => { if self.mem.write_user(buf, &b[..n]) { n as i64 } else { Self::ret_neg(EFAULT) } }
            Err(e) => e as i64,
        }
    }

    fn alloc_mmap_len(&self, _len: u64) -> u64 {
        // Hint-free linear allocation from mmap_next upward.
        self.mmap_next
    }

    fn do_mmap(&mut self, a: &[u64; 6]) -> i64 {
        let len = match (a[1] + 4095) & !4095 { 0 => return Self::ret_neg(EINVAL), v => v };
        let flags = a[3];
        let fd = a[4] as i64;
        let off = a[5];
        if off & 4095 != 0 { return Self::ret_neg(EINVAL); }

        // Check if /dev/fb0 -> map physical framebuffer NC directly into EL0.
        let is_fb = if fd >= 0 {
            self.fds.get(&(fd as i32)).map_or(false, |o| matches!(o.target, HandleTarget::Dev(DevKind::Fb0)))
        } else { false };

        let va = if flags & MAP_FIXED != 0 {
            let v = a[0] & !4095;
            if v < 0x0010_0000 || v >= 0x8000_0000 { return Self::ret_neg(EINVAL); }
            let _ = self.mem.unmap_user(v, len);
            v
        } else {
            let mut chosen = self.mmap_next;
            if a[0] != 0 {
                let hint = a[0] & !4095;
                if hint >= 0x0010_0000 && hint < 0x7000_0000 && self.mem.is_free(hint, len) {
                    chosen = hint;
                }
            }
            // Avoid collisions with existing mappings.
            for _ in 0..65536 {
                if self.mem.is_free(chosen, len) { break; }
                chosen += len;
                if chosen >= 0x7800_0000 { chosen = 0x2000_0000; }
            }
            if !self.mem.is_free(chosen, len) { return Self::ret_neg(ENOMEM); }
            chosen
        };

        if is_fb {
            let pa = self.vfs.fb_addr + off;
            if off + len > self.vfs.fb_size as u64 + 4096 { return Self::ret_neg(EINVAL); }
            if self.mem.map_user_phys(va, len, a[2] as u32, pa).is_err() { return Self::ret_neg(ENOMEM); }
            self.fb_mappings.push((va, len));
            self.mmap_next = va + len;
            return va as i64;
        }

        if self.mem.map_user(va, len, a[2] as u32).is_err() { return Self::ret_neg(ENOMEM); }

        // File-backed mapping: pre-populate pages from file contents (MAP_PRIVATE/MAP_SHARED).
        if flags & MAP_ANONYMOUS == 0 && fd >= 0 {
            if let Some(of) = self.fds.get(&(fd as i32)).cloned() {
                if let HandleTarget::File(f) = of.target {
                    let fb = f.borrow();
                    let start = off as usize;
                    if start < fb.data.len() {
                        let n = (len as usize).min(fb.data.len() - start);
                        self.mem.populate_user(va, &fb.data[start..start + n]);
                    }
                } else if let HandleTarget::Sys(sp) = &of.target {
                    if let Some(data) = self.sys.read(sp) {
                        let start = off as usize;
                        if start < data.len() {
                            let n = (len as usize).min(data.len() - start);
                            self.mem.populate_user(va, &data[start..start + n]);
                        }
                    }
                }
            }
        }
        self.mmap_next = va + len;
        va as i64
    }

    fn fd_ready(&self, fd: i32, want_write: bool) -> bool {
        let of = match self.fds.get(&fd) { Some(o) => o, None => return false };
        match &of.target {
            HandleTarget::Dir(_) | HandleTarget::Event => false,
            HandleTarget::Dev(DevKind::Input(idx)) => {
                if want_write { true } else { self.vfs.input_ready(*idx) }
            }
            HandleTarget::Pipe { buf, write_end } => {
                if *write_end != want_write {
                    // wrong end direction
                }
                if want_write { *write_end && buf.borrow().len() < 65536 }
                else { !*write_end && !buf.borrow().is_empty() }
            }
            HandleTarget::Socket { rx, tx } => {
                if want_write { tx.borrow().len() < 65536 } else { !rx.borrow().is_empty() }
            }
            _ => true,
        }
    }

    fn do_ppoll(&mut self, fds_ptr: u64, nfds: usize, timeout_ptr: u64) -> i64 {
        if nfds > 1024 { return Self::ret_neg(EINVAL); }
        let timeout_ns = if timeout_ptr == 0 { -1i128 } else {
            match self.read_timespec_ns(timeout_ptr) { Ok(v) => v, Err(e) => return e as i64 }
        };
        let start_ns = self.hooks.now_ns();
        loop {
            self.hooks.poll_devices(&mut self.vfs);
            let mut ready_cnt = 0i64;
            let mut rfds_out: Vec<(u64, i16, i16)> = Vec::with_capacity(nfds);
            for i in 0..nfds {
                let mut pb = [0u8; 8];
                if !self.mem.read_user(fds_ptr + (i * 8) as u64, &mut pb) { return Self::ret_neg(EFAULT); }
                let fd = i32::from_le_bytes(pb[0..4].try_into().unwrap());
                let ev = i16::from_le_bytes(pb[4..6].try_into().unwrap());
                let mut re = 0i16;
                if fd >= 0 && self.fds.contains_key(&fd) {
                    if ev & 0x1 != 0 && self.fd_ready(fd, false) { re |= 0x1; } // POLLIN
                    if ev & 0x4 != 0 && self.fd_ready(fd, true) { re |= 0x4; } // POLLOUT
                    if !self.fds.contains_key(&fd) { re |= 0x20; } // POLLNVAL
                } else if fd >= 0 {
                    re |= 0x20;
                }
                if re != 0 { ready_cnt += 1; }
                rfds_out.push((pb_off(fds_ptr, i) as u64, ev, re));
            }
            for (off, _ev, re) in &rfds_out {
                let mut b = [0u8; 2];
                b.copy_from_slice(&re.to_le_bytes());
                self.mem.write_user(*off, &b);
            }
            if ready_cnt > 0 { return ready_cnt; }
            if timeout_ptr != 0 {
                let elapsed = self.hooks.now_ns().wrapping_sub(start_ns) as i128;
                if elapsed >= timeout_ns { return 0; }
            }
            // Cap pure-indefinite waits to 1 s so UI loop never wedges if devices misbehave.
            if timeout_ptr == 0 && self.hooks.now_ns().wrapping_sub(start_ns) >= 1_000_000_000 {
                return 0;
            }
            self.hooks.sleep_ms(4);
        }
    }

    fn do_pselect6(&mut self, a: &[u64; 6]) -> i64 {
        let n = (a[0] as usize).min(1024);
        let timeout_ns = if a[4] == 0 { -1i128 } else {
            match self.read_timespec_ns(a[4]) { Ok(v) => v, Err(e) => return e as i64 }
        };
        let words = (n + 63) / 64;
        let read_set = (0..words).map(|w| self.read_u64(a[1] + (w * 8) as u64).unwrap_or(0)).collect::<Vec<u64>>();
        let write_set = (0..words).map(|w| self.read_u64(a[2] + (w * 8) as u64).unwrap_or(0)).collect::<Vec<u64>>();
        let _ = words;
        let start_ns = self.hooks.now_ns();
        loop {
            self.hooks.poll_devices(&mut self.vfs);
            let mut new_r = vec![0u64; read_set.len()];
            let mut new_w = vec![0u64; write_set.len()];
            let mut count = 0i64;
            for fd in 0..n {
                let bit = 1u64 << (fd % 64);
                let w = fd / 64;
                if read_set[w] & bit != 0 && self.fd_ready(fd as i32, false) { new_r[w] |= bit; }
                if write_set[w] & bit != 0 && self.fd_ready(fd as i32, true) { new_w[w] |= bit; }
            }
            // Count unique fds ready in either set.
            for fd in 0..n {
                let bit = 1u64 << (fd % 64);
                if (new_r[fd / 64] & bit != 0) || (new_w[fd / 64] & bit != 0) { count += 1; }
            }
            if count > 0 {
                self.write_bitsets(a[1], a[2], a[3], &new_r, &new_w, n);
                return count;
            }
            if a[4] != 0 {
                let elapsed = self.hooks.now_ns().wrapping_sub(start_ns) as i128;
                if elapsed >= timeout_ns {
                    self.write_bitsets(a[1], a[2], a[3], &new_r, &new_w, n);
                    return 0;
                }
            }
            if a[4] == 0 && self.hooks.now_ns().wrapping_sub(start_ns) >= 1_000_000_000 { return 0; }
            self.hooks.sleep_ms(4);
        }
    }

    fn read_u64(&self, ptr: u64) -> Option<u64> {
        let mut b = [0u8; 8];
        if ptr == 0 || !self.mem.read_user(ptr, &mut b) { return None; }
        Some(u64::from_le_bytes(b))
    }

    fn write_bitsets(&mut self, r: u64, w: u64, e: u64, nr: &[u64], nw: &[u64], n: usize) {
        let _ = e;
        let words = (n + 63) / 64;
        if r != 0 {
            for i in 0..words { let v = nr.get(i).copied().unwrap_or(0); self.write_u64(r + (i * 8) as u64, v).ok(); }
        }
        if w != 0 {
            for i in 0..words { let v = nw.get(i).copied().unwrap_or(0); self.write_u64(w + (i * 8) as u64, v).ok(); }
        }
        if e != 0 {
            for i in 0..words { self.write_u64(e + (i * 8) as u64, 0).ok(); }
        }
    }

    fn do_readlinkat(&mut self, a: &[u64; 6]) -> i64 {
        let p = match self.read_cstr(a[1], 4096) { Ok(s) => s, Err(e) => return e as i64 };
        let full = match self.at_path(a[0], &p) { Ok(s) => s, Err(e) => return e as i64 };
        let target = if full == "/proc/self/exe" {
            String::from("/usr/bin/nova-shell")
        } else if let Some(rest) = full.strip_prefix("/proc/self/fd/") {
            if let Ok(fd) = rest.parse::<i32>() {
                self.fd_path_str(fd).unwrap_or_else(|| String::from("anon_inode:qeaf"))
            } else { return Self::ret_neg(ENOENT); }
        } else {
            match self.vfs.lstat_node(&full, &self.sys) {
                Ok(Node::Symlink { target, .. }) => target,
                Ok(_) => return Self::ret_neg(vfs::EINVAL),
                Err(e) => return e as i64,
            }
        };
        let n = (a[3] as usize).min(target.len());
        if self.mem.write_user(a[2], &target.as_bytes()[..n]) { n as i64 } else { Self::ret_neg(EFAULT) }
    }

    fn fd_path_str(&self, fd: i32) -> Option<String> {
        let of = self.fds.get(&fd)?;
        match &of.target {
            HandleTarget::Dir(p) => Some(p.clone()),
            HandleTarget::File(f) => {
                let _ = f;
                Some(String::from("ramfs:file"))
            }
            _ => None,
        }
    }

    fn do_fcntl(&mut self, fd: i32, cmd: u32, arg: u64) -> i64 {
        if !self.fds.contains_key(&fd) { return Self::ret_neg(EBADF); }
        match cmd {
            0 | 1030 => { // F_DUPFD / F_DUPFD_CLOEXEC
                let nfd = match self.alloc_fd(arg as i32) { Ok(v) => v, Err(e) => return e as i64 };
                let of = self.fds[&fd].clone();
                self.fds.insert(nfd, of);
                nfd as i64
            }
            1 | 2 => 0, // F_GETFD / F_SETFD
            3 => self.fds[&fd].flags as i64, // F_GETFL
            4 => { // F_SETFL
                if let Some(o) = self.fds.get_mut(&fd) {
                    o.flags = (o.flags & O_ACCMODE) | ((arg as u32) & !O_ACCMODE);
                }
                0
            }
            5 => { // F_GETLK: struct flock l_type @0 (u16); F_UNLCK = 2
                if arg != 0 {
                    let mut b = [0u8; 2]; b.copy_from_slice(&2u16.to_le_bytes());
                    self.mem.write_user(arg, &b);
                }
                0
            }
            6 | 7 => 0, // F_SETLK / F_SETLKW
            _ => Self::ret_neg(EINVAL),
        }
    }

    fn do_ioctl(&mut self, fd: i32, req: u32, arg: u64) -> i64 {
        let of = match self.fds.get(&fd).cloned() { Some(o) => o, None => return Self::ret_neg(EBADF) };
        let is_fb = matches!(of.target, HandleTarget::Dev(DevKind::Fb0));
        let input_idx = match of.target {
            HandleTarget::Dev(DevKind::Input(i)) => Some(i),
            _ => None,
        };
        if is_fb {
            match req {
                0x4600 => { // FBIOGET_VSCREENINFO
                    let b = encode_fb_var(self.vfs.fb_width, self.vfs.fb_height, self.vfs.fb_stride);
                    return if self.mem.write_user(arg, &b) { 0 } else { Self::ret_neg(EFAULT) };
                }
                0x4602 => { // FBIOGET_FSCREENINFO
                    let b = encode_fb_fix(self.vfs.fb_addr, self.vfs.fb_size, self.vfs.fb_stride);
                    return if self.mem.write_user(arg, &b) { 0 } else { Self::ret_neg(EFAULT) };
                }
                0x4611 => { // FBIOBLANK
                    if arg == 0 {
                        // Unblank backlight via SysBackend default level.
                        self.sys.write("/sys/class/backlight/backlight/brightness", b"2048");
                    } else {
                        self.sys.write("/sys/class/backlight/backlight/brightness", b"0");
                    }
                    return 0;
                }
                0x4601 | 0x4604 | 0x4605 | 0x4606 | 0x4607 | 0x4608 => return 0,
                _ => {
                    // DRM_IOCTL_MODE_DIRTYFB and other 'd' ioctls -> harmless stub.
                    if ((req >> 8) & 0xff) as u8 == b'd' { return 0; }
                    return Self::ret_neg(ENOTTY);
                }
            }
        }
        if let Some(idx) = input_idx {
            let ty = ((req >> 8) & 0xff) as u8;
            if ty != b'E' { return Self::ret_neg(ENOTTY); }
            let len = ((req >> 16) & 0x3fff) as usize;
            let nr = (req & 0xff) as u8;
            if nr == 0x06 { // EVIOCGNAME
                if len == 0 { return 0; }
                let name = self.vfs.inputs.get(idx).map(|d| d.name.as_bytes()).unwrap_or(&[]);
                let n = name.len().min(len.saturating_sub(1));
                let mut out = Vec::with_capacity(n + 1);
                out.extend_from_slice(&name[..n]);
                out.push(0);
                if !self.mem.write_user(arg, &out) { return Self::ret_neg(EFAULT); }
                return out.len() as i64;
            }
            if (0x40..0x80).contains(&nr) { // EVIOCGABS(code)
                let code = (nr - 0x40) as u16;
                let range = self.vfs.inputs.get(idx).and_then(|d| d.abs.get(&code).cloned());
                match range {
                    Some(r) => {
                        if self.mem.write_user(arg, &r.to_bytes()) { return 0; }
                        return Self::ret_neg(EFAULT);
                    }
                    None => return Self::ret_neg(EINVAL),
                }
            }
            if (0x20..0x40).contains(&nr) { // EVIOCGBIT(ev, len)
                let ev = nr - 0x20;
                let mut bits = vec![0u8; len.max(1)];
                if ev == 0 {
                    let evb = self.vfs.inputs.get(idx).map(|d| d.ev_bits).unwrap_or(0);
                    let lb = evb.to_le_bytes();
                    let n = lb.len().min(bits.len());
                    bits[..n].copy_from_slice(&lb[..n]);
                } else if ev == 1 {
                    let kb = self.vfs.inputs.get(idx).map(|d| &d.key_bits[..]).unwrap_or(&[]);
                    for (i, w) in kb.iter().enumerate() {
                        let wb = w.to_le_bytes();
                        for j in 0..8 {
                            let off = i * 8 + j;
                            if off < bits.len() { bits[off] = wb[j]; }
                        }
                    }
                } else if ev == 3 {
                    if let Some(d) = self.vfs.inputs.get(idx) {
                        for &code in d.abs.keys() {
                            let c = code as usize;
                            let byte = c / 8;
                            if byte < bits.len() { bits[byte] |= 1u8 << (c % 8); }
                        }
                    }
                }
                let out_len = len.min(bits.len());
                if out_len > 0 && !self.mem.write_user(arg, &bits[..out_len]) { return Self::ret_neg(EFAULT); }
                return len as i64;
            }
            if nr == 0x02 { // EVIOCGID (8 bytes)
                let mut b = [0u8; 8];
                put_u16(&mut b, 0, 3); put_u16(&mut b, 2, 0x27d8); put_u16(&mut b, 4, 1); put_u16(&mut b, 6, 1);
                return if self.mem.write_user(arg, &b) { 0 } else { Self::ret_neg(EFAULT) };
            }
            if nr == 0x01 { // EVIOCGVERSION
                self.write_u32(arg, 0x10001).ok();
                return 0;
            }
            if nr == 0x90 || req == 0x40044590 { return 0; } // EVIOCGRAB / SET
            if req == 0x40044590 { return 0; }
            // Generic other EVIOCS* -> succeed quietly (caller ignores errors mostly).
            return 0;
        }
        // tty / generic file ioctls
        match req {
            0x5401 => { // TCGETS (60-byte termios)
                let mut t = [0u8; 60];
                put_u32(&mut t, 8, 0xbf);    // c_cflag: B38400 | CS8 | CREAD | HUPCL
                put_u32(&mut t, 12, 0x8a3b); // c_lflag
                t[16] = 0;
                if arg == 0 { return Self::ret_neg(EFAULT); }
                return if self.mem.write_user(arg, &t) { 0 } else { Self::ret_neg(EFAULT) };
            }
            0x5402..=0x5404 => return 0, // TCSETS*
            0x5413 => { // TIOCGWINSZ
                let mut w = [0u8; 8];
                put_u16(&mut w, 0, 60); put_u16(&mut w, 2, 160);
                put_u16(&mut w, 4, self.vfs.fb_width as u16); put_u16(&mut w, 6, self.vfs.fb_height as u16);
                return if self.mem.write_user(arg, &w) { 0 } else { Self::ret_neg(EFAULT) };
            }
            0x541b => { // FIONREAD
                let n = match &of.target {
                    HandleTarget::Dev(DevKind::Input(i)) => self.vfs.inputs.get(*i).map(|d| d.events.len() * 24).unwrap_or(0),
                    HandleTarget::Pipe { buf, .. } => buf.borrow().len(),
                    HandleTarget::Socket { rx, .. } => rx.borrow().len(),
                    HandleTarget::File(f) => {
                        let l = f.borrow().data.len() as u64;
                        if of.off < l { (l - of.off) as usize } else { 0 }
                    }
                    _ => 0,
                };
                self.write_u32(arg, n as u32).ok();
                return 0;
            }
            0x540f | 0x5410 => { // TIOCGPGRP / TIOCSPGRP
                if req == 0x540f { self.write_u32(arg, self.pid as u32).ok(); }
                return 0;
            }
            0x5451 => return 0, // TIOCSBRK or misc -> ENOTTY safer below
            _ => return Self::ret_neg(ENOTTY),
        }
    }
}

fn fd_limit() -> u64 { 4096 }
fn pb_off(base: u64, i: usize) -> u64 { base + (i * 8) as u64 + 4 }
fn hash_path(s: &str) -> u64 {
    let mut h = 0xcbf29ce484222325u64;
    for &b in s.as_bytes() { h ^= b as u64; h = h.wrapping_mul(0x100000001b3); }
    h
}

const NR_FCNTL: u64 = 25;

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;

    struct MockMem { bytes: BTreeMap<u64, u8> }
    impl MockMem {
        fn new() -> Self { Self { bytes: BTreeMap::new() } }
        fn put_str(&mut self, va: u64, s: &str) {
            let mut b = s.as_bytes().to_vec(); b.push(0);
            self.write_user(va, &b);
        }
        fn get_u32(&self, va: u64) -> u32 {
            let mut b = [0u8; 4]; self.read_user(va, &mut b); u32::from_le_bytes(b)
        }
    }
    impl ProcessMem for MockMem {
        fn read_user(&self, va: u64, dst: &mut [u8]) -> bool {
            for (i, d) in dst.iter_mut().enumerate() { *d = self.bytes.get(&(va + i as u64)).copied().unwrap_or(0); }
            true
        }
        fn write_user(&mut self, va: u64, src: &[u8]) -> bool {
            for (i, &b) in src.iter().enumerate() { self.bytes.insert(va + i as u64, b); }
            true
        }
        fn map_user(&mut self, _va: u64, _len: u64, _prot: u32) -> Result<(), i32> { Ok(()) }
        fn map_user_phys(&mut self, _va: u64, _len: u64, _prot: u32, _pa: u64) -> Result<(), i32> { Ok(()) }
        fn unmap_user(&mut self, _va: u64, _len: u64) -> Result<(), i32> { Ok(()) }
        fn protect_user(&mut self, _va: u64, _len: u64, _prot: u32) -> Result<(), i32> { Ok(()) }
        fn is_free(&self, _va: u64, _len: u64) -> bool { true }
    }

    struct MockSys;
    impl SysBackend for MockSys {
        fn read(&self, p: &str) -> Option<Vec<u8>> {
            if p.ends_with("/brightness") { Some(b"1024\n".to_vec()) } else { None }
        }
        fn write(&mut self, _p: &str, d: &[u8]) -> i64 { d.len() as i64 }
    }

    struct MockHooks { t: u64 }
    impl KernelHooks for MockHooks {
        fn now_ns(&self) -> u64 { self.t }
        fn sleep_ms(&mut self, ms: u32) { self.t += ms as u64 * 1_000_000; }
        fn poll_devices(&mut self, _vfs: &mut Vfs) {}
        fn console(&mut self, _data: &[u8]) {}
    }

    fn k() -> SyscallKernel<MockSys, MockMem, MockHooks> {
        let vfs = Vfs::new(0x9c00_0000, 1080, 2340, 1080, 1080, 2340);
        SyscallKernel::new(vfs, MockSys, MockMem::new(), MockHooks { t: 1_000_000_000 }, 0xd0_0000, 1_790_000_000_000_000_000)
    }

    #[test]
    fn fbdev_open_ioctl_mmap_and_fbio_blank() {
        let mut k = k();
        k.mem.put_str(0x1000, "/dev/fb0");
        let fd = k.dispatch(NR_OPENAT, [AT_FDCWD_U, 0x1000, 2 | 0x80000, 0, 0, 0]);
        assert!(fd >= 3, "fb0 open failed: {}", fd);
        // FBIOGET_VSCREENINFO
        let r = k.dispatch(NR_IOCTL, [fd as u64, 0x4600, 0x20_0000, 0, 0, 0]);
        assert_eq!(r, 0);
        assert_eq!(k.mem.get_u32(0x20_0000), 1080);
        assert_eq!(k.mem.get_u32(0x20_0004), 2340);
        assert_eq!(k.mem.get_u32(0x20_0018), 32);
        // FBIOGET_FSCREENINFO
        assert_eq!(k.dispatch(NR_IOCTL, [fd as u64, 0x4602, 0x20_1000, 0, 0, 0]), 0);
        assert_eq!(k.mem.get_u32(0x20_1030), 4320); // line_length @48
        // mmap fbdev
        let va = k.dispatch(NR_MMAP, [0, k.vfs.fb_size as u64, 3, MAP_SHARED, fd as u64, 0]);
        assert!(va > 0, "fb0 mmap failed: {}", va);
        // DIRTYFB harmless
        assert_eq!(k.dispatch(NR_IOCTL, [fd as u64, 0xc0106440u32 as u64, 0x20_2000, 0, 0, 0]), 0);
    }

    #[test]
    fn touch_event_read_ppoll_evioctls_and_keys() {
        let mut k = k();
        k.mem.put_str(0x1000, "/dev/input/event0");
        let fd = k.dispatch(NR_OPENAT, [AT_FDCWD_U, 0x1000, 0x800, 0, 0, 0]);
        assert!(fd >= 3);
        // EVIOCGNAME(127) -> >= 0
        assert!(k.dispatch(NR_IOCTL, [fd as u64, 0x807f4506, 0x30_0000, 0, 0, 0]) >= 1);
        // EVIOCGABS(ABS_MT_POSITION_X)
        assert_eq!(k.dispatch(NR_IOCTL, [fd as u64, 0x80184575, 0x30_1000, 0, 0, 0]), 0);
        assert_eq!(k.mem.get_u32(0x30_1008), 1079); // maximum @8

        // Empty nonblocking read -> -EAGAIN (-11)
        assert_eq!(k.dispatch(NR_READ, [fd as u64, 0x40_0000, 24, 0, 0, 0]), -11);

        // Push touch down and poll
        k.vfs.inputs[0].push(vfs::InputEvent::new(3, 0x2f, 0));       // ABS_MT_SLOT 0
        k.vfs.inputs[0].push(vfs::InputEvent::new(3, 0x39, 0));       // ABS_MT_TRACKING_ID 0
        k.vfs.inputs[0].push(vfs::InputEvent::new(3, 0x35, 500));     // X
        k.vfs.inputs[0].push(vfs::InputEvent::new(3, 0x36, 900));     // Y
        k.vfs.inputs[0].push(vfs::InputEvent::new(1, 0x14a, 1));      // BTN_TOUCH 1
        k.vfs.inputs[0].push(vfs::InputEvent::new(0, 0, 0));          // SYN_REPORT

        // ppoll fd -> ready
        k.mem.write_user(0x50_0000, &(fd as i32).to_le_bytes());
        k.mem.write_user(0x50_0004, &1i16.to_le_bytes()); // POLLIN
        assert_eq!(k.dispatch(NR_PPOLL, [0x50_0000, 1, 0x50_1000, 0, 8, 0]), 1);

        // read 6 * 24 bytes
        assert_eq!(k.dispatch(NR_READ, [fd as u64, 0x40_0000, 144, 0, 0, 0]), 144);
        let code = u16::from_le_bytes({ let mut b=[0u8;2]; k.mem.read_user(0x40_0000+18, &mut b); b });
        assert_eq!(code, 0x2f);

        // ppoll with short timeout and empty queue -> 0 timeout after sleeping
        assert_eq!(k.dispatch(NR_PPOLL, [0x50_0000, 1, 0x50_1000, 0, 8, 0]), 0);
    }

    #[test]
    fn files_dirents_brk_and_unhandled_trace() {
        let mut k = k();
        k.vfs.write_file_bytes("/tmp/hello.txt", b"hello world", 0o644);
        k.mem.put_str(0x1000, "/tmp/hello.txt");
        let fd = k.dispatch(NR_OPENAT, [AT_FDCWD_U, 0x1000, 0, 0, 0, 0]);
        assert!(fd >= 3);
        assert_eq!(k.dispatch(NR_READ, [fd as u64, 0x60_0000, 11, 0, 0, 0]), 11);
        assert_eq!(k.dispatch(NR_CLOSE, [fd as u64, 0, 0, 0, 0, 0]), 0);

        // getdents64 on /opt/state finds oobe_done
        k.mem.put_str(0x1000, "/opt/state");
        let dfd = k.dispatch(NR_OPENAT, [AT_FDCWD_U, 0x1000, 0x4000, 0, 0, 0]) as u64;
        let n = k.dispatch(NR_GETDENTS64, [dfd, 0x70_0000, 4096, 0, 0, 0]);
        assert!(n > 0);
        let raw: Vec<u8> = (0..n as usize).map(|i| { let mut b=[0u8;1]; k.mem.read_user(0x70_0000+i as u64, &mut b); b[0] }).collect();
        assert!(core::str::from_utf8(&raw).unwrap().contains("oobe_done"));

        // brk expand then brk(0) matches
        let b0 = k.dispatch(NR_BRK, [0, 0, 0, 0, 0, 0]) as u64;
        let b1 = k.dispatch(NR_BRK, [b0 + 0x5000, 0, 0, 0, 0, 0]) as u64;
        assert_eq!(b1, b0 + 0x5000);
        assert_eq!(k.dispatch(NR_BRK, [0, 0, 0, 0, 0, 0]) as u64, b0 + 0x5000);

        // clone returns -ENOSYS and records trace
        assert_eq!(k.dispatch(NR_CLONE, [0x11, 0, 0, 0, 0, 0]), -38);
        assert_eq!(k.trace.unhandled.last().unwrap().0, NR_CLONE);
    }
}
