//! Nova Firefox harness — bản thay thế không dùng Alpine cho
//! `tools/display-bridge/xorg/harness.sh`.
//!
//! OS Nova Native Userspace không có `/bin/sh`, BusyBox, `mount`, `chroot`,
//! `ps`, `date`... trên host. Tiến trình này là ELF tĩnh (Rust
//! `aarch64-unknown-linux-musl`) nên shell OS `execl()` được trực tiếp.
//!
//! Nó giữ nguyên kiến trúc runtime của Firefox: mọi thành phần Gecko/Xorg/UI
//! vẫn nằm trong rootfs runtime `/opt/geckoroot` (dữ liệu ứng dụng trên
//! userdata `/opt`, không phải userspace của OS) và chạy qua `chroot(2)`.
//! Launcher chỉ thay các việc mà harness shell từng làm bằng lệnh host:
//! mount(2)/umount2(2)/chroot(2), mkdir/symlink/chmod, viết `xorg.conf`, chạy
//! Xorg/Xvfb, poll `xrandr`, spawn `nova-touch`/`firefox-ui`/`firefox-esr`,
//! watcher `xdotool`, và cleanup khi `run.stop` hoặc Firefox tự thoát.
//!
//! Hành vi/log giữ tương thích với harness.sh (mode phone | kiosk | window).

use std::ffi::CString;
use std::fs::{self, File, OpenOptions};
use std::io::{self, Write};
use std::os::raw::{c_char, c_int, c_ulong, c_void};
use std::os::unix::fs::PermissionsExt;
use std::os::unix::io::AsRawFd;
use std::os::unix::process::CommandExt;
use std::path::Path;
use std::process::{Child, Command, Output, Stdio};
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use nova_firefox_harness::core::{
    cmdline_from_bytes, mountinfo_has, parse_helper_nodes, parse_screen_q, xorg_conf,
};

const BASE: &str = "/opt/state/novabrowser-gecko";
const ROOT: &str = "/opt/geckoroot";
const LOG: &str = "/opt/state/novabrowser-gecko/run.log";

const MS_BIND: u64 = 4096;
const MNT_DETACH: c_int = 2;

const SIGTERM: c_int = 15;
const SIGKILL: c_int = 9;

extern "C" {
    fn mount(
        source: *const c_char,
        target: *const c_char,
        fstype: *const c_char,
        flags: c_ulong,
        data: *const c_void,
    ) -> c_int;
    fn umount2(target: *const c_char, flags: c_int) -> c_int;
    fn chroot(path: *const c_char) -> c_int;
    fn chdir(path: *const c_char) -> c_int;
    fn kill(pid: c_int, sig: c_int) -> c_int;
    fn chmod(path: *const c_char, mode: u32) -> c_int;
    fn dup2(oldfd: c_int, newfd: c_int) -> c_int;
    fn mkfifo(path: *const c_char, mode: u32) -> c_int;
}

// ---------------------------------------------------------------- utilities

fn now_s() -> f64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs_f64())
        .unwrap_or(0.0)
}

fn ts() -> String {
    format!("{:.6}", now_s())
}

fn log_line(msg: &str) {
    if let Ok(mut f) = OpenOptions::new().create(true).append(true).open(LOG) {
        let _ = writeln!(f, "{}", msg);
    }
}

macro_rules! log {
    ($($arg:tt)*) => { log_line(&format!($($arg)*)) };
}

fn redirect_stdio_to_log() {
    if let Ok(f) = OpenOptions::new().create(true).append(true).open(LOG) {
        let fd = f.as_raw_fd();
        unsafe {
            dup2(fd, 1);
            dup2(fd, 2);
        }
        std::mem::forget(f);
    }
}

fn cstr(s: &str) -> CString {
    CString::new(s).unwrap_or_else(|_| CString::new("").unwrap())
}

fn read_trim(path: &str) -> Option<String> {
    fs::read_to_string(path).ok().map(|s| s.trim().to_string())
}

fn mkdir_p(p: &str) {
    let _ = fs::create_dir_all(p);
}

fn chmod_path(p: &str, mode: u32) {
    let _ = unsafe { chmod(cstr(p).as_ptr(), mode) };
}

fn set_perms(p: &str, mode: u32) {
    let _ = fs::set_permissions(p, fs::Permissions::from_mode(mode));
}

fn tail_lines(path: &str, n: usize) {
    let text = fs::read_to_string(path).unwrap_or_default();
    let lines: Vec<&str> = text.lines().collect();
    let start = lines.len().saturating_sub(n);
    for l in &lines[start..] {
        log!("{}", l);
    }
}

fn proc_alive(pid: i32) -> bool {
    pid > 0 && unsafe { kill(pid, 0) == 0 }
}

fn send_sig(pid: i32, sig: i32) {
    if pid > 0 {
        unsafe {
            kill(pid, sig);
        }
    }
}

// ---------------------------------------------------------------- mounts

fn is_mounted(target: &str) -> bool {
    match fs::read_to_string("/proc/self/mountinfo") {
        Ok(mi) => mountinfo_has(&mi, target),
        Err(_) => false,
    }
}

fn do_mount(
    source: &str,
    target: &str,
    fstype: &str,
    flags: u64,
    data: Option<&str>,
) -> io::Result<()> {
    let s = cstr(source);
    let t = cstr(target);
    let f = cstr(fstype);
    let d = data.map(cstr);
    let dp = match d {
        Some(ref c) => c.as_ptr() as *const c_void,
        None => std::ptr::null(),
    };
    let rc = unsafe { mount(s.as_ptr(), t.as_ptr(), f.as_ptr(), flags as c_ulong, dp) };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

fn umount_lazy(target: &str) {
    let t = cstr(target);
    unsafe {
        umount2(t.as_ptr(), MNT_DETACH);
    }
}

fn mount_ensure(target: &str, fstype: &str) {
    if is_mounted(target) {
        return;
    }
    mkdir_p(target);
    match do_mount("none", target, fstype, 0, None) {
        Ok(()) => {}
        Err(e) if e.raw_os_error() == Some(16) => {} // EBUSY
        Err(e) => log!("mount {} ({}) failed: {}", target, fstype, e),
    }
}

fn mount_bind(src: &str, tgt: &str) -> bool {
    if do_mount(src, tgt, "none", MS_BIND, None).is_ok() {
        true
    } else {
        false
    }
}

fn setup_mounts() {
    let proc_dir = format!("{}/proc", ROOT);
    let sys_dir = format!("{}/sys", ROOT);
    let state_dir = format!("{}/opt/state", ROOT);
    mount_ensure(&proc_dir, "proc");
    mount_ensure(&sys_dir, "sysfs");
    if !is_mounted(&state_dir) {
        mkdir_p(&state_dir);
        if !mount_bind("/opt/state", &state_dir) {
            let e = io::Error::last_os_error();
            log!("mount bind /opt/state -> {} failed: {}", state_dir, e);
        }
    }
    /* Volume keys are handled by nova-touch inside this chroot. Keep its
     * static Native helper executable even when transferred over the small
     * shell-only SSH receiver (which creates files as 0644). */
    let volume_bin = format!("{}/volume-set", BASE);
    if Path::new(&volume_bin).is_file() {
        chmod_path(&volume_bin, 0o755);
    }
}

// /dev tối thiểu cho chroot: KHÔNG bind /dev/video* (node Venus msm_vidc —
// open() gọi request_firmware không có firmware, treo ~145 s).
fn setup_dev() {
    let dev = format!("{}/dev", ROOT);
    umount_lazy(&format!("{}/pts", dev));
    umount_lazy(&format!("{}/shm", dev));
    umount_lazy(&dev);
    mkdir_p(&dev);
    if let Err(e) = do_mount("tmpfs", &dev, "tmpfs", 0, Some("mode=755,size=16m")) {
        log!("mount tmpfs {} failed: {}", dev, e);
    }
    for d in ["pts", "shm", "dri", "input", "snd", "net"] {
        mkdir_p(&format!("{}/{}", dev, d));
    }
    for n in [
        "null", "zero", "full", "random", "urandom", "tty", "console", "ptmx", "uinput",
    ] {
        let src = format!("/dev/{}", n);
        if Path::new(&src).exists() {
            let tgt = format!("{}/{}", dev, n);
            let _ = File::create(&tgt);
            let _ = mount_bind(&src, &tgt);
        }
    }
    if Path::new("/dev/pts").exists() {
        let _ = mount_bind("/dev/pts", &format!("{}/pts", dev));
    }
    if let Err(e) = do_mount(
        "tmpfs",
        &format!("{}/shm", dev),
        "tmpfs",
        0,
        Some("mode=1777,size=64m"),
    ) {
        log!("mount tmpfs {}/shm failed: {}", dev, e);
    }
    if Path::new("/dev/dri").exists() {
        let _ = mount_bind("/dev/dri", &format!("{}/dri", dev));
    }
    /* KGSL is what Turnip/Zink use for Vulkan; without it Mesa fails with
     * VK_ERROR_INCOMPATIBLE_DRIVER and Xorg cannot bring up GL. */
    if Path::new("/dev/kgsl-3d0").exists() {
        let tgt = format!("{}/kgsl-3d0", dev);
        let _ = File::create(&tgt);
        let _ = mount_bind("/dev/kgsl-3d0", &tgt);
    }
    if Path::new("/dev/input").exists() {
        let _ = mount_bind("/dev/input", &format!("{}/input", dev));
    }
    if Path::new("/dev/snd").exists() {
        let _ = mount_bind("/dev/snd", &format!("{}/snd", dev));
    }
    if Path::new("/dev/net/tun").exists() {
        let tgt = format!("{}/net/tun", dev);
        let _ = File::create(&tgt);
        let _ = mount_bind("/dev/net/tun", &tgt);
    }
    chmod_path(&format!("{}/null", dev), 0o666);
    chmod_path(&format!("{}/uinput", dev), 0o666);
    chmod_path(&format!("{}/ptmx", dev), 0o666);
    let _ = fs::remove_file(format!("{}/fd", dev));
    let _ = std::os::unix::fs::symlink("/proc/self/fd", format!("{}/fd", dev));
    let _ = fs::remove_file(format!("{}/stdin", dev));
    let _ = std::os::unix::fs::symlink("/proc/self/fd/0", format!("{}/stdin", dev));
    let _ = fs::remove_file(format!("{}/stdout", dev));
    let _ = std::os::unix::fs::symlink("/proc/self/fd/1", format!("{}/stdout", dev));
    let _ = fs::remove_file(format!("{}/stderr", dev));
    let _ = std::os::unix::fs::symlink("/proc/self/fd/2", format!("{}/stderr", dev));
    let mut names: Vec<String> = fs::read_dir(&dev)
        .map(|rd| {
            rd.filter_map(Result::ok)
                .map(|e| e.file_name().to_string_lossy().into_owned())
                .collect()
        })
        .unwrap_or_default();
    names.sort();
    let videos = names.iter().filter(|n| n.starts_with("video")).count();
    log!(
        "DEV restricted: {} video_nodes={}",
        names.join(" "),
        videos
    );
}

// ---------------------------------------------------------------- chroot spawn

fn apply_chroot(cmd: &mut Command) {
    unsafe {
        cmd.pre_exec(|| {
            let root = b"/opt/geckoroot\0";
            if chroot(root.as_ptr() as *const c_char) != 0 {
                return Err(io::Error::last_os_error());
            }
            let slash = b"/\0";
            if chdir(slash.as_ptr() as *const c_char) != 0 {
                return Err(io::Error::last_os_error());
            }
            Ok(())
        });
    }
}

fn base_cmd(program: &str) -> Command {
    let mut c = Command::new(program);
    c.env_clear();
    c.env(
        "PATH",
        "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
    );
    apply_chroot(&mut c);
    c
}

fn spawn_in(
    program: &str,
    args: &[&str],
    envs: &[(&str, &str)],
    stdout: Option<Stdio>,
    stderr: Option<Stdio>,
) -> io::Result<Child> {
    let mut c = base_cmd(program);
    for (k, v) in envs {
        c.env(k, v);
    }
    c.args(args);
    if let Some(o) = stdout {
        c.stdout(o);
    }
    if let Some(e) = stderr {
        c.stderr(e);
    }
    c.spawn()
}

fn capture_in(program: &str, args: &[&str], envs: &[(&str, &str)]) -> Option<Output> {
    let mut c = base_cmd(program);
    for (k, v) in envs {
        c.env(k, v);
    }
    c.args(args);
    c.stdin(Stdio::null());
    c.output().ok()
}

fn trunc_pair(path: &str) -> io::Result<(Stdio, Stdio)> {
    let f = File::create(path)?;
    let f2 = f.try_clone()?;
    Ok((Stdio::from(f), Stdio::from(f2)))
}

// ---------------------------------------------------------------- inputs / xorg

fn find_touch_dev() -> String {
    find_input_by_name("NVTCapacitiveTouchScreen").unwrap_or_else(|| "/dev/input/event1".into())
}

fn find_input_by_name(want: &str) -> Option<String> {
    let rd = fs::read_dir("/sys/class/input").ok()?;
    let mut events: Vec<String> = rd
        .filter_map(Result::ok)
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| n.starts_with("event"))
        .collect();
    events.sort();
    for ev in events {
        let p = format!("/sys/class/input/{}/device/name", ev);
        if read_trim(&p).as_deref() == Some(want) {
            return Some(format!("/dev/input/{}", ev));
        }
    }
    None
}

// ---------------------------------------------------------------- process scan

fn proc_cmdline(pid: i32) -> String {
    let p = format!("/proc/{}/cmdline", pid);
    let mut s = String::new();
    if let Ok(b) = fs::read(&p) {
        s = cmdline_from_bytes(&b);
    }
    if s.trim().is_empty() {
        if let Ok(c) = fs::read_to_string(format!("/proc/{}/comm", pid)) {
            s = c.trim().to_string();
        }
    }
    s
}

fn pids_matching(patterns: &[&str]) -> Vec<i32> {
    let me = std::process::id() as i32;
    let mut out = Vec::new();
    let Ok(rd) = fs::read_dir("/proc") else {
        return out;
    };
    for e in rd.filter_map(Result::ok) {
        let name = e.file_name().to_string_lossy().into_owned();
        let Ok(pid) = name.parse::<i32>() else {
            continue;
        };
        if pid == me {
            continue;
        }
        let cmd = proc_cmdline(pid);
        if cmd.is_empty() {
            continue;
        }
        if patterns.iter().any(|p| cmd.contains(p)) {
            out.push(pid);
        }
    }
    out
}

// ---------------------------------------------------------------- harness state

struct H {
    mode: String,
    variant: String,
    url: String,
    start_url: String,
    display: String,
    touch_dev: String,
    kb: String,
    ms: String,
    ut: String,
    xorg: Option<Child>,
    firefox: Option<Child>,
    nova_touch: Option<Child>,
    ui: Option<Child>,
    helper: Option<Child>,
    vtouch: Option<Child>,
    win_w: i32,
    win_h: i32,
    ff_w: i32,
    ff_h: i32,
}

impl H {
    fn new() -> H {
        let mode = read_trim(&format!("{}/mode", BASE)).unwrap_or_else(|| "phone".into());
        let variant =
            read_trim(&format!("{}/variant", BASE)).unwrap_or_else(|| "xorg-shadow".into());
        let url = read_trim(&format!("{}/url", BASE))
            .unwrap_or_else(|| "https://example.com".into());
        let start_url = if mode == "phone" {
            "about:blank".to_string()
        } else {
            url.clone()
        };
        let touch_dev = find_touch_dev();
        H {
            mode,
            variant,
            url,
            start_url,
            display: String::new(),
            touch_dev,
            kb: String::new(),
            ms: String::new(),
            ut: String::new(),
            xorg: None,
            firefox: None,
            nova_touch: None,
            ui: None,
            helper: None,
            vtouch: None,
            win_w: 1080,
            win_h: 2340,
            ff_w: 1080,
            ff_h: 2340,
        }
    }

    /// Helper Phase 0 (nb_helper uinput + vtouch) chỉ bật khi có `$BASE/use_helper`
    /// — giống harness.sh. Chế độ phone không cần (bàn phím OS gõ bằng XTest).
    fn setup_helper(&mut self) {
        if !Path::new(&format!("{}/use_helper", BASE)).exists() {
            return;
        }
        let fifo = format!("{}/osk.fifo", BASE);
        let nodes = format!("{}/osk.fifo.nodes", BASE);
        let _ = fs::remove_file(&fifo);
        let _ = fs::remove_file(&nodes);
        if unsafe { mkfifo(cstr(&fifo).as_ptr(), 0o644) } != 0 {
            log!(
                "mkfifo {} failed: {}",
                fifo,
                io::Error::last_os_error()
            );
            return;
        }
        match spawn_in(
            "/usr/local/bin/nb_helper",
            &["daemon", &fifo],
            &[],
            None,
            None,
        ) {
            Ok(c) => self.helper = Some(c),
            Err(e) => log!("nb_helper daemon spawn failed: {}", e),
        }
        let mut i = 0;
        while i < 30 {
            if fs::metadata(&nodes).map(|m| m.len() > 0).unwrap_or(false) {
                break;
            }
            thread::sleep(Duration::from_millis(50));
            i += 1;
        }
        if let Ok(text) = fs::read_to_string(&nodes) {
            let (kb, ms) = parse_helper_nodes(&text);
            self.kb = kb;
            self.ms = ms;
        }
        let vt = format!("{}/vtouch", BASE);
        if is_exec(&vt) {
            let (o, e) = match trunc_pair(&format!("{}/vtouch.log", BASE)) {
                Ok(p) => p,
                Err(_) => (Stdio::null(), Stdio::null()),
            };
            match Command::new(&vt).stdout(o).stderr(e).spawn() {
                Ok(c) => self.vtouch = Some(c),
                Err(e) => log!("vtouch spawn failed: {}", e),
            }
            let mut j = 0;
            while j < 30 && self.ut.is_empty() {
                if let Some(d) = find_input_by_name("NovaVirtualTouch") {
                    self.ut = d;
                } else {
                    thread::sleep(Duration::from_millis(50));
                }
                j += 1;
            }
        }
    }

    fn cleanup(&mut self) {
        log!("--- cleanup {}", ts());
        for c in [self.helper.take(), self.vtouch.take()].into_iter().flatten() {
            let mut c = c;
            let pid = c.id() as i32;
            send_sig(pid, SIGTERM);
            let mut i = 0;
            while i < 10 && matches!(c.try_wait(), Ok(None)) {
                thread::sleep(Duration::from_millis(50));
                i += 1;
            }
            if matches!(c.try_wait(), Ok(None)) {
                let _ = c.kill();
            }
            let _ = c.wait();
        }
        if let Some(mut c) = self.firefox.take() {
            let pid = c.id() as i32;
            if matches!(c.try_wait(), Ok(None)) {
                send_sig(pid, SIGTERM);
                let mut i = 0;
                while i < 40 {
                    match c.try_wait() {
                        Ok(Some(_)) => break,
                        _ => thread::sleep(Duration::from_millis(100)),
                    }
                    i += 1;
                }
                if matches!(c.try_wait(), Ok(None)) {
                    send_sig(pid, SIGKILL);
                    let _ = c.wait();
                }
            }
        }
        for p in pids_matching(&["firefox-esr", "firefox-bin"]) {
            send_sig(p, SIGKILL);
        }
        if let Some(mut c) = self.xorg.take() {
            if matches!(c.try_wait(), Ok(None)) {
                let pid = c.id() as i32;
                send_sig(pid, SIGTERM);
                let mut i = 0;
                while i < 60 {
                    match c.try_wait() {
                        Ok(Some(_)) => break,
                        _ => thread::sleep(Duration::from_millis(50)),
                    }
                    i += 1;
                }
                if matches!(c.try_wait(), Ok(None)) {
                    send_sig(pid, SIGKILL);
                    let mut j = 0;
                    while j < 60 {
                        match c.try_wait() {
                            Ok(Some(_)) => break,
                            _ => thread::sleep(Duration::from_millis(50)),
                        }
                        j += 1;
                    }
                }
                let _ = c.wait();
            }
        }
        for c in [self.nova_touch.take(), self.ui.take()].into_iter().flatten() {
            let pid = c.id() as i32;
            send_sig(pid, SIGKILL);
            let mut c = c;
            let _ = c.wait();
        }
        let _ = fs::remove_file("/tmp/vtouch");
        for p in pids_matching(&[
            "Xorg :0",
            "Xorg :1",
            "Xvfb :1",
            "weston",
            "nb_helper daemon",
            "nova-phone",
            "firefox-ui",
            "nova-touch",
        ]) {
            send_sig(p, SIGKILL);
        }
        let _ = fs::remove_file(format!("{}/osk.fifo", BASE));
        let _ = fs::remove_file(format!("{}/osk.fifo.nodes", BASE));
        let _ = fs::remove_file(format!("{}/run.lock", BASE));
        log!("=== done {}", ts());
    }

    fn kill_leftovers(&self) {
        for p in pids_matching(&[
            "Xorg :0",
            "Xvfb :1",
            "weston",
            "firefox-esr",
            "nb_helper daemon",
            "nova-phone",
            "firefox-ui",
            "nova-touch",
        ]) {
            send_sig(p, SIGKILL);
        }
    }

    // --- xrandr helpers ---
    fn xrandr_query(&self) -> Option<String> {
        let out = capture_in("/usr/bin/xrandr", &["--query"], &[("DISPLAY", &self.display)])?;
        if out.status.success() {
            Some(String::from_utf8_lossy(&out.stdout).into_owned())
        } else {
            None
        }
    }

    fn fix_layout(&self) {
        let mut q = String::new();
        for _ in 0..4 {
            let _ = capture_in(
                "/usr/bin/xrandr",
                &[
                    "--output",
                    "DSI-1",
                    "--mode",
                    "1080x2340x60x183257",
                    "--pos",
                    "0x0",
                    "--primary",
                    "--output",
                    "Virtual-1",
                    "--off",
                    "--fb",
                    "1080x2340",
                ],
                &[("DISPLAY", &self.display)],
            );
            if let Some(o) = self.xrandr_query() {
                if let Some(s) = parse_screen_q(&o) {
                    q = s;
                } else {
                    q.clear();
                }
            } else {
                q.clear();
            }
            if q == "1080x2340" {
                break;
            }
            thread::sleep(Duration::from_millis(150));
        }
        log!("XRANDR screen={} at {}", q, ts());
    }

    fn start_xorg(&mut self) -> bool {
        self.display = ":0".into();
        let args = [
            ":0",
            "-config",
            "/opt/state/novabrowser-gecko/xorg.conf",
            "-noreset",
            "-nolisten",
            "tcp",
            "-sharevts",
            "-novtswitch",
            "-logfile",
            "/opt/state/novabrowser-gecko/xorg-live.log",
        ];
        match spawn_in("/usr/bin/Xorg", &args, &[], None, None) {
            Ok(c) => self.xorg = Some(c),
            Err(e) => {
                log!("XORG_SPAWN_FAILED: {}", e);
                return false;
            }
        }
        let pid = self.xorg.as_ref().map(|c| c.id() as i32).unwrap_or(0);
        let mut ready = false;
        let mut died = false;
        for _ in 0..200 {
            if let Some(ref mut c) = self.xorg {
                if matches!(c.try_wait(), Ok(Some(_))) {
                    died = true;
                    break;
                }
            }
            if self.xrandr_query().is_some() {
                ready = true;
                break;
            }
            thread::sleep(Duration::from_millis(40));
        }
        if died {
            log!("XORG_DIED at {}", ts());
            tail_lines(&format!("{}/xorg-live.log", BASE), 25);
            return false;
        }
        if !ready {
            log!("XORG_NOT_READY after 200 tries");
            tail_lines(&format!("{}/xorg-live.log", BASE), 25);
            return false;
        }
        log!("XORG_OK pid={} at {}", pid, ts());
        self.fix_layout();
        true
    }

    fn start_xvfb(&mut self) -> bool {
        self.display = ":1".into();
        let args = [
            ":1",
            "-screen",
            "0",
            "1080x2340x24",
            "-nolisten",
            "tcp",
            "-ac",
            "-dpi",
            "96",
        ];
        // Xvfb không cần DISPLAY; env DISPLAY=:1 chỉ dùng cho xrandr.
        match spawn_in("/usr/bin/Xvfb", &args, &[], None, None) {
            Ok(c) => self.xorg = Some(c),
            Err(e) => {
                log!("XVFB_SPAWN_FAILED: {}", e);
                return false;
            }
        }
        let pid = self.xorg.as_ref().map(|c| c.id() as i32).unwrap_or(0);
        let mut ready = false;
        for _ in 0..100 {
            let alive = match self.xorg {
                Some(ref mut c) => !matches!(c.try_wait(), Ok(Some(_))),
                None => false,
            };
            if !alive {
                break;
            }
            if self.xrandr_query().is_some() {
                ready = true;
                break;
            }
            thread::sleep(Duration::from_millis(50));
        }
        let alive = match self.xorg {
            Some(ref mut c) => !matches!(c.try_wait(), Ok(Some(_))),
            None => false,
        };
        if !alive {
            log!("XVFB_DIED at {}", ts());
            return false;
        }
        let _ = ready;
        log!("XVFB_OK pid={} at {}", pid, ts());
        true
    }

    fn start_x(&mut self) -> bool {
        match self.variant.as_str() {
            "xorg-shadow" | "xorg-glamor" | "xorg-plain" | "xorg-swcursor" => {
                let (accel, shadow, swc) = match self.variant.as_str() {
                    "xorg-glamor" => ("glamor", "true", "true"),
                    "xorg-plain" => ("none", "false", "true"),
                    "xorg-swcursor" => ("none", "false", "false"),
                    _ => ("none", "true", "true"),
                };
                let conf = xorg_conf(
                    accel,
                    shadow,
                    swc,
                    &self.touch_dev,
                    &self.kb,
                    &self.ms,
                    &self.ut,
                );
                if let Err(e) = fs::write(format!("{}/xorg.conf", BASE), conf) {
                    log!("write xorg.conf failed: {}", e);
                    return false;
                }
                self.start_xorg()
            }
            "xvfb" => self.start_xvfb(),
            "weston" => self.start_weston(),
            other => {
                log!("unknown variant {}", other);
                false
            }
        }
    }

    fn start_weston(&mut self) -> bool {
        let ini = "[core]\nxwayland=true\nidle-time=0\n[shell]\nkiosk-shell.so\n";
        if let Err(e) = fs::write(format!("{}/weston.ini", BASE), ini) {
            log!("write weston.ini failed: {}", e);
            return false;
        }
        let wconf = format!("{}/weston.ini", BASE);
        let wlog = format!("{}/weston.log", BASE);
        let wlog_arg = format!("--log={}", wlog);
        let args = [
            "--backend=drm-backend.so",
            "--renderer=pixman",
            "--socket=wayland-0",
            "--seat=seat0",
            wlog_arg.as_str(),
        ];
        let envs = [
            ("XDG_RUNTIME_DIR", "/tmp/xdg"),
            ("LIBSEAT_BACKEND", "noop"),
            ("WESTON_CONFIG_FILE", wconf.as_str()),
        ];
        match spawn_in("/usr/bin/weston", &args, &envs, None, None) {
            Ok(c) => self.xorg = Some(c),
            Err(e) => {
                log!("WESTON_SPAWN_FAILED: {}", e);
                return false;
            }
        }
        let pid = self.xorg.as_ref().map(|c| c.id() as i32).unwrap_or(0);
        thread::sleep(Duration::from_millis(2000));
        let alive = match self.xorg {
            Some(ref mut c) => !matches!(c.try_wait(), Ok(Some(_))),
            None => false,
        };
        if !alive {
            log!("WESTON_DIED at {}", ts());
            tail_lines(&wlog, 25);
            return false;
        }
        log!("WESTON_OK pid={} at {}", pid, ts());
        true
    }

    fn spawn_touch_and_ui(&mut self) {
        if self.variant == "weston" || self.mode != "phone" {
            return;
        }
        // Múi giờ OS (/opt/state/tz, mặc định ICT-7 như nova-shell): env của
        // con bị xoá sạch (env_clear) nên phải truyền TZ tường minh, nếu không
        // localtime_r trong firefox-ui rơi về UTC và đồng hồ lệch 7 giờ.
        let tz = read_trim("/opt/state/tz")
            .filter(|s| !s.is_empty())
            .unwrap_or_else(|| "ICT-7".to_string());
        let touch_bin = format!("{}/nova-touch", BASE);
        if is_exec(&touch_bin) {
            let _ = fs::remove_file(format!("{}/touch.log", BASE));
            let (o, e) = match trunc_pair(&format!("{}/touch.err", BASE)) {
                Ok(p) => p,
                Err(_) => (Stdio::null(), Stdio::null()),
            };
            let logp = format!("{}/touch.log", BASE);
            let stop = format!("{}/run.stop", BASE);
            let disp = self.display.clone();
            let volume_set = format!("{}/volume-set", BASE);
            match spawn_in(
                &touch_bin,
                &[&self.touch_dev, &logp, &stop],
                &[
                    ("DISPLAY", &disp),
                    ("NV_VOLUME_SET_BIN", &volume_set),
                    ("TZ", &tz),
                ],
                Some(o),
                Some(e),
            ) {
                Ok(c) => self.nova_touch = Some(c),
                Err(e) => log!("nova-touch spawn failed: {}", e),
            }
        }
        let ui_bin = format!("{}/firefox-ui", BASE);
        if is_exec(&ui_bin) {
            let _ = fs::remove_file(format!("{}/gesture.log", BASE));
            let (o, e) = match trunc_pair(&format!("{}/phone.err", BASE)) {
                Ok(p) => p,
                Err(_) => (Stdio::null(), Stdio::null()),
            };
            let stop = format!("{}/run.stop", BASE);
            let glog = format!("{}/gesture.log", BASE);
            let disp = self.display.clone();
            log!("firefox-ui TZ={}", tz);
            match spawn_in(
                &ui_bin,
                &[&stop, &glog],
                &[("DISPLAY", &disp), ("TZ", &tz)],
                Some(o),
                Some(e),
            ) {
                Ok(c) => self.ui = Some(c),
                Err(e) => log!("firefox-ui spawn failed: {}", e),
            }
        }
    }

    fn spawn_firefox(&mut self) {
        let home = BASE.to_string();
        let disp = self.display.clone();
        let args: Vec<String>;
        if self.mode == "kiosk" {
            self.win_w = 1080;
            self.win_h = 2340;
            args = vec![
                "--no-remote".into(),
                "--profile".into(),
                format!("{}/profile", BASE),
                "--kiosk".into(),
                self.url.clone(),
            ];
        } else {
            if self.mode == "phone" {
                self.win_h = 2196;
                self.ff_w = 504;
                self.ff_h = 1025;
            }
            let mut a: Vec<String> = vec!["--no-remote".into()];
            if self.mode == "phone" {
                a.push("--marionette".into());
                a.push("-remote-allow-system-access".into());
            }
            a.push("--profile".into());
            a.push(format!("{}/profile", BASE));
            a.push("--width".into());
            a.push(self.ff_w.to_string());
            a.push("--height".into());
            a.push(self.ff_h.to_string());
            a.push(self.start_url.clone());
            args = a;
        }
        let log_mode_dims = format!("{}x{}", self.win_w, self.win_h);
        let aref: Vec<&str> = args.iter().map(|s| s.as_str()).collect();
        let weston = self.variant == "weston";
        let mut envs: Vec<(&str, &str)> = vec![("HOME", &home)];
        if weston {
            envs.push(("MOZ_ENABLE_WAYLAND", "1"));
            envs.push(("WAYLAND_DISPLAY", "wayland-0"));
            envs.push(("XDG_RUNTIME_DIR", "/tmp/xdg"));
        } else {
            envs.push(("MOZ_ENABLE_WAYLAND", "0"));
            envs.push(("DISPLAY", &disp));
        }
        envs.extend([
            ("MOZ_X11_EGL", "0"),
            ("LIBGL_ALWAYS_SOFTWARE", "1"),
            ("GDK_BACKEND", "x11"),
            ("NO_AT_BRIDGE", "1"),
            ("DBUS_SESSION_BUS_ADDRESS", "disabled:"),
        ]);
        // Cùng múi giờ OS với firefox-ui/nova-touch để mọi hiển thị giờ trong
        // Gecko (và trang web) khớp thanh trạng thái.
        let tz = read_trim("/opt/state/tz")
            .filter(|s| !s.is_empty())
            .unwrap_or_else(|| "ICT-7".to_string());
        envs.push(("TZ", &tz));
        let (o, e) = match trunc_pair(&format!("{}/ff.err", BASE)) {
            Ok(p) => p,
            Err(_) => (Stdio::null(), Stdio::null()),
        };
        match spawn_in("/usr/bin/firefox-esr", &aref, &envs, Some(o), Some(e)) {
            Ok(c) => {
                let pid = c.id();
                log!(
                    "FIREFOX_START pid={} at {} mode={} {} url={}",
                    pid,
                    ts(),
                    self.mode,
                    log_mode_dims,
                    self.start_url
                );
                self.firefox = Some(c);
            }
            Err(e) => log!("firefox-esr spawn failed: {}", e),
        }
    }

    fn start_watcher(&self) {
        if self.variant == "weston" {
            return;
        }
        if let Some(ref c) = self.firefox {
            spawn_watcher(
                c.id() as i32,
                self.display.clone(),
                self.mode.clone(),
                self.win_w,
                self.win_h,
            );
        }
    }
}

fn is_exec(path: &str) -> bool {
    fs::metadata(path)
        .map(|m| m.is_file() && m.permissions().mode() & 0o111 != 0)
        .unwrap_or(false)
}

fn spawn_watcher(ff_pid: i32, display: String, mode: String, win_w: i32, win_h: i32) {
    thread::spawn(move || {
        let envc: Vec<(&str, &str)> = vec![("DISPLAY", display.as_str())];
        let stop = format!("{}/run.stop", BASE);
        let mut fitted: Option<String> = None;
        let mut lastname = String::new();
        let mut n = 0;
        while !Path::new(&stop).exists() && proc_alive(ff_pid) && n < 36000 {
            n += 1;
            if let Some(ref id) = fitted {
                if let Some(o) = capture_in("/usr/bin/xdotool", &["getwindowname", id], &envc) {
                    let nm = String::from_utf8_lossy(&o.stdout).trim().to_string();
                    if !nm.is_empty() && nm != lastname {
                        log!("WIN id={} at {} name=\"{}\"", id, ts(), nm);
                        lastname = nm;
                    }
                }
                thread::sleep(Duration::from_millis(350));
                continue;
            }
            let ids: Vec<String> = capture_in(
                "/usr/bin/xdotool",
                &["search", "--onlyvisible", "--class", "firefox-esr"],
                &envc,
            )
            .map(|o| {
                String::from_utf8_lossy(&o.stdout)
                    .lines()
                    .map(|s| s.trim().to_string())
                    .filter(|s| !s.is_empty())
                    .collect()
            })
            .unwrap_or_default();
            for id in ids {
                let geo = capture_in(
                    "/usr/bin/xdotool",
                    &["getwindowgeometry", "--shell", &id],
                    &envc,
                )
                .map(|o| String::from_utf8_lossy(&o.stdout).into_owned())
                .unwrap_or_default();
                let mut gw = 0i32;
                let mut gh = 0i32;
                for line in geo.lines() {
                    if let Some(v) = line.strip_prefix("WIDTH=") {
                        gw = v.trim().parse().unwrap_or(0);
                    } else if let Some(v) = line.strip_prefix("HEIGHT=") {
                        gh = v.trim().parse().unwrap_or(0);
                    }
                }
                if gw <= 0 {
                    continue;
                }
                if gw < 50 || gh < 50 {
                    continue;
                }
                if mode != "phone" && (gw != win_w || gh != win_h) {
                    let ww = win_w.to_string();
                    let wh = win_h.to_string();
                    let _ = capture_in(
                        "/usr/bin/xdotool",
                        &["windowsize", &id, &ww, &wh],
                        &envc,
                    );
                    let _ = capture_in(
                        "/usr/bin/xdotool",
                        &["windowmove", &id, "0", "0"],
                        &envc,
                    );
                    let geo_flat = geo
                        .lines()
                        .filter(|l| l.starts_with("WIDTH=") || l.starts_with("HEIGHT="))
                        .collect::<Vec<_>>()
                        .join(" ");
                    log!(
                        "FIT id={} at {} {} -> {}+{}+0",
                        id,
                        ts(),
                        geo_flat,
                        format!("{}x{}", win_w, win_h),
                        ""
                    );
                } else if mode != "phone" {
                    log!("FIT id={} at {} already {}x{}", id, ts(), win_w, win_h);
                }
                fitted = Some(id.clone());
                if let Some(o) = capture_in("/usr/bin/xdotool", &["getwindowname", &id], &envc) {
                    let nm = String::from_utf8_lossy(&o.stdout).trim().to_string();
                    if !nm.is_empty() {
                        log!("WIN id={} at {} name=\"{}\"", id, ts(), nm);
                        lastname = nm;
                    }
                }
                break;
            }
            if fitted.is_some() {
                thread::sleep(Duration::from_millis(350));
            } else {
                thread::sleep(Duration::from_millis(150));
            }
        }
    });
}

fn main() {
    redirect_stdio_to_log();
    let mut h = H::new();

    let _ = fs::remove_file(format!("{}/run.stop", BASE));
    let _ = fs::remove_file(format!("{}/run.lock", BASE));
    let _ = File::create(format!("{}/run.lock", BASE));
    log!(
        "=== run mode={} variant={} url={} start_url={} : {}",
        h.mode,
        h.variant,
        h.url,
        h.start_url,
        ts()
    );

    setup_mounts();
    setup_dev();
    // Shared with Files app: Firefox downloads are saved here.
    mkdir_p("/opt/state/Downloads");

    h.kill_leftovers();
    let _ = fs::remove_file(format!("{}/tmp/.X0-lock", ROOT));
    let _ = fs::remove_file(format!("{}/tmp/.X1-lock", ROOT));
    let _ = fs::remove_file(format!("{}/tmp/.X11-unix/X0", ROOT));
    let _ = fs::remove_file(format!("{}/tmp/.X11-unix/X1", ROOT));
    mkdir_p(&format!("{}/tmp/xdg", ROOT));
    set_perms(&format!("{}/tmp/xdg", ROOT), 0o700);
    thread::sleep(Duration::from_millis(150));

    h.setup_helper();
    log!(
        "nodes KB={} MS={} TOUCH={} UT={} helper={}",
        h.kb,
        h.ms,
        h.touch_dev,
        h.ut,
        h.helper.as_ref().map(|c| c.id() as i32).unwrap_or(0)
    );

    if !h.start_x() {
        h.cleanup();
        std::process::exit(1);
    }

    h.spawn_touch_and_ui();
    h.spawn_firefox();
    h.start_watcher();

    let mut i = 0;
    let ff_pid = h.firefox.as_ref().map(|c| c.id() as i32).unwrap_or(-1);
    let stop_path = format!("{}/run.stop", BASE);
    let mut ff_exited = false;
    while i < 72000 {
        if Path::new(&stop_path).exists() {
            break;
        }
        if let Some(ref mut c) = h.firefox {
            match c.try_wait() {
                Ok(Some(_)) => {
                    ff_exited = true;
                    break;
                }
                Ok(None) => {}
                Err(_) => {
                    ff_exited = true;
                    break;
                }
            }
        } else {
            ff_exited = true;
            break;
        }
        thread::sleep(Duration::from_millis(100));
        i += 1;
    }
    let _ = ff_pid;
    if Path::new(&stop_path).exists() {
        log!("=== stop requested by run.stop at {}", ts());
    } else {
        let _ = ff_exited;
        log!("=== firefox exited at {}", ts());
    }
    h.cleanup();
    // watcher thread tự kết thúc khi tiến trình thoát.
    std::process::exit(0);
}
