//! `nova-btattach` - attach the Bluetooth HCI line discipline to a serial
//! port, replacing the legacy C `tools/bt/btattach.c` helper in the native
//! initramfs.
//!
//!   nova-btattach [/dev/ttyHS0]          download QCA firmware in userspace, attach QCA HCI
//!   nova-btattach fwload [dev] [fwdir]   download TLV patch + NVM only (stay on raw N_TTY)
//!   nova-btattach probe [/dev/ttyHS0]    raw HCI_Reset + QCA version probe
//!   nova-btattach wake [/dev/ttyHS0]     send HCI_Reset at 115200
//!   nova-btattach raw-attach [dev]       attach QCA HCI without userspace firmware download
//!
//! WCN3990 on SM6150 has no reset GPIO in DT and stays powered across soft
//! reboots. The local 4.14 `btqca` driver ignores `download_mode` and sends
//! 927 fire-and-forget segments, losing host bytes before the last segment
//! (kernel log: `0xfc00 tx timeout`). Downloading the patch and NVM from
//! userspace before attaching `N_HCI` lets us pace with `tcdrain()` and verify
//! the last-segment VSE response, then hide the patch symlink briefly so
//! kernel `qca_setup` skips its own download via `-ENOENT`.

use std::ffi::CString;
use std::io;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

const N_TTY: i32 = 0;
const N_HCI: i32 = 15;
const HCI_UART_QCA: i32 = 8;
/// `_IOW('U', 200, int)` on generic Linux (aarch64/x86_64).
const HCIUARTSETPROTO: u32 = 0x4004_55c8;

const EDL_PATCH_CMD_OPCODE: u16 = 0xfc00;
const EDL_PATCH_VER_REQ_CMD: u8 = 0x19;
const EDL_PATCH_TLV_REQ_CMD: u8 = 0x1e;
const MAX_TLV_SEGMENT: usize = 243;
const DEFAULT_FW_DIR: &str = "/lib/firmware/qca";
const FW_PATCH_NAME: &str = "crbtfw21.tlv";
const FW_NVM_NAME: &str = "crnv21.bin";
const FW_HIDDEN_NAME: &str = ".crbtfw21.tlv.nova-hidden";

static RUNNING: AtomicBool = AtomicBool::new(true);

extern "C" fn on_stop_signal(_sig: libc::c_int) {
    RUNNING.store(false, Ordering::SeqCst);
}

fn install_signal_handlers() {
    // SAFETY: signal handler only touches a lock-free AtomicBool.
    unsafe {
        libc::signal(libc::SIGTERM, on_stop_signal as *const () as libc::sighandler_t);
        libc::signal(libc::SIGINT, on_stop_signal as *const () as libc::sighandler_t);
        libc::signal(libc::SIGHUP, on_stop_signal as *const () as libc::sighandler_t);
    }
}

fn open_tty(dev: &str) -> io::Result<i32> {
    let c = CString::new(dev).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))?;
    // SAFETY: valid NUL-terminated path; returns owned fd.
    let fd = unsafe { libc::open(c.as_ptr(), libc::O_RDWR | libc::O_NOCTTY | libc::O_CLOEXEC) };
    if fd < 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(fd)
    }
}

fn set_term(fd: i32, speed: libc::speed_t) {
    // SAFETY: zeroed termios is valid for tcgetattr to fill.
    let mut t: libc::termios = unsafe { std::mem::zeroed() };
    // SAFETY: fd is an owned tty; tcgetattr fills t.
    if unsafe { libc::tcgetattr(fd, &mut t) } != 0 {
        return;
    }
    t.c_iflag &= !(libc::IGNBRK
        | libc::BRKINT
        | libc::PARMRK
        | libc::ISTRIP
        | libc::INLCR
        | libc::IGNCR
        | libc::ICRNL
        | libc::IXON);
    t.c_oflag &= !libc::OPOST;
    t.c_lflag &= !(libc::ECHO | libc::ECHONL | libc::ICANON | libc::ISIG | libc::IEXTEN);
    t.c_cflag &= !(libc::CSIZE | libc::PARENB);
    t.c_cflag |= libc::CS8;
    // Keep hardware RTS/CTS flow control enabled unless explicitly disabled:
    // ttyHS0 boots with CRTSCTS set and WCN3990 uses RTS to throttle host TX.
    if std::env::var_os("NOVA_BT_RTSCTS").map(|v| v == "0").unwrap_or(false) {
        t.c_cflag &= !(libc::CRTSCTS as libc::tcflag_t);
    } else {
        t.c_cflag |= libc::CRTSCTS as libc::tcflag_t;
    }
    t.c_cflag |= libc::CLOCAL | libc::CREAD;
    t.c_cc[libc::VMIN] = 0;
    t.c_cc[libc::VTIME] = 0;
    // SAFETY: valid termios speed and fd.
    unsafe {
        libc::cfsetispeed(&mut t, speed);
        libc::cfsetospeed(&mut t, speed);
        libc::tcsetattr(fd, libc::TCSANOW, &t);
        libc::tcflush(fd, libc::TCIOFLUSH);
    }
}

fn set_ldisc(fd: i32, ldisc: i32) -> io::Result<()> {
    // SAFETY: TIOCSETD takes a pointer to int.
    if unsafe { libc::ioctl(fd, libc::TIOCSETD as _, &ldisc) } < 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(())
    }
}

fn write_all(fd: i32, buf: &[u8]) -> io::Result<()> {
    let mut off = 0usize;
    while off < buf.len() {
        // SAFETY: valid buffer slice.
        let n = unsafe { libc::write(fd, buf[off..].as_ptr() as *const libc::c_void, buf.len() - off) };
        if n < 0 {
            let e = io::Error::last_os_error();
            if e.kind() == io::ErrorKind::Interrupted {
                continue;
            }
            return Err(e);
        }
        if n == 0 {
            return Err(io::Error::from(io::ErrorKind::WriteZero));
        }
        off += n as usize;
    }
    Ok(())
}

fn drain_tx(fd: i32) {
    // SAFETY: owned tty fd; waits until UART shift register is empty.
    unsafe { libc::tcdrain(fd) };
}

/// Extract complete H4 packets from a byte stream, skipping non-H4 bytes.
struct H4Stream {
    buf: Vec<u8>,
    skipped: usize,
}

impl H4Stream {
    fn new() -> Self {
        Self {
            buf: Vec::with_capacity(8192),
            skipped: 0,
        }
    }

    fn feed(&mut self, data: &[u8]) {
        if self.buf.len() + data.len() > 65536 {
            // Bound memory if stream is not valid H4.
            self.buf.clear();
        }
        self.buf.extend_from_slice(data);
    }

    /// Returns full H4 frame including leading packet type byte.
    fn next_frame(&mut self) -> Option<Vec<u8>> {
        loop {
            if self.buf.is_empty() {
                return None;
            }
            let kind = self.buf[0];
            if kind != 0x01 && kind != 0x02 && kind != 0x04 {
                self.buf.drain(0..1);
                self.skipped += 1;
                continue;
            }
            let hdr = match kind {
                0x01 | 0x04 => 4.min(self.buf.len()),
                _ => 5.min(self.buf.len()),
            };
            if hdr < (if kind == 0x04 { 3 } else { 4 }) {
                return None;
            }
            let total = match kind {
                0x01 => 4 + self.buf[3] as usize,
                0x04 => {
                    if self.buf.len() < 3 {
                        return None;
                    }
                    3 + self.buf[2] as usize
                }
                _ => {
                    if self.buf.len() < 5 {
                        return None;
                    }
                    5 + u16::from_le_bytes([self.buf[3], self.buf[4]]) as usize
                }
            };
            if total < 3 {
                self.buf.drain(0..1);
                continue;
            }
            if self.buf.len() < total {
                return None;
            }
            let frame: Vec<u8> = self.buf.drain(0..total).collect();
            return Some(frame);
        }
    }

    fn poll_read(&mut self, fd: i32, timeout_ms: i32) -> bool {
        let mut pfd = libc::pollfd {
            fd,
            events: libc::POLLIN,
            revents: 0,
        };
        // SAFETY: one valid pollfd.
        let pr = unsafe { libc::poll(&mut pfd, 1, timeout_ms) };
        if pr <= 0 {
            return false;
        }
        let mut tmp = [0u8; 4096];
        // SAFETY: valid buffer for owned fd.
        let n = unsafe { libc::read(fd, tmp.as_mut_ptr() as *mut libc::c_void, tmp.len()) };
        if n > 0 {
            self.feed(&tmp[..n as usize]);
            return true;
        }
        false
    }

    fn wait_for<F>(&mut self, fd: i32, timeout_ms: i32, pred: F) -> Option<Vec<u8>>
    where
        F: Fn(&[u8]) -> bool,
    {
        let deadline = Instant::now() + Duration::from_millis(timeout_ms.max(0) as u64);
        loop {
            while let Some(frame) = self.next_frame() {
                if frame.first() == Some(&0x04) && pred(&frame) {
                    return Some(frame);
                }
            }
            let rem = deadline.saturating_duration_since(Instant::now()).as_millis();
            if rem == 0 {
                return None;
            }
            self.poll_read(fd, rem.min(200) as i32);
        }
    }
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!(" {b:02x}")).collect()
}

struct QcaVersion {
    product: u32,
    patch: u16,
    rom: u16,
    soc: u32,
}

impl std::fmt::Display for QcaVersion {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(
            f,
            "product=0x{:08x} patch=0x{:04x} rom=0x{:04x} soc=0x{:08x}",
            self.product, self.patch, self.rom, self.soc
        )
    }
}

/// Send QCA_PATCH_VER_REQ (EDL opcode 0xfc00, sub-op 0x19) and parse VSE.
fn qca_version_req(fd: i32, stream: &mut H4Stream, timeout_ms: i32) -> Option<QcaVersion> {
    let cmd = [0x01u8, 0x00, 0xfc, 0x01, EDL_PATCH_VER_REQ_CMD];
    if write_all(fd, &cmd).is_err() {
        return None;
    }
    drain_tx(fd);
    let frame = stream.wait_for(fd, timeout_ms, |f| {
        f.len() >= 17
            && f[1] == 0xff // HCI vendor event
            && f[3] == 0x00 // edl_event_hdr.cresp == EDL_CMD_REQ_RES_EVT
            && (f[4] == 0x02 || f[4] == 0x19) // APP_VER or PATCH_VER response
    })?;
    let product = u32::from_le_bytes([frame[5], frame[6], frame[7], frame[8]]);
    let patch = u16::from_le_bytes([frame[9], frame[10]]);
    let rom = u16::from_le_bytes([frame[11], frame[12]]);
    let soc = u32::from_le_bytes([frame[13], frame[14], frame[15], frame[16]]);
    Some(QcaVersion {
        product,
        patch,
        rom,
        soc,
    })
}

fn hci_reset_raw(fd: i32, stream: &mut H4Stream, timeout_ms: i32) -> bool {
    let cmd = [0x01u8, 0x03, 0x0c, 0x00]; // HCI_Reset
    if write_all(fd, &cmd).is_err() {
        return false;
    }
    drain_tx(fd);
    stream
        .wait_for(fd, timeout_ms, |f| {
            f.len() >= 7
                && f[1] == 0x0e // HCI_EV_CMD_COMPLETE
                && f[4] == 0x03
                && f[5] == 0x0c // opcode 0x0c03 LE
        })
        .map(|f| f[6] == 0)
        .unwrap_or(false)
}

/// Send one EDL TLV segment (`0xfc00`, param `0x1e`, size byte, payload).
fn send_tlv_segment(
    fd: i32,
    stream: &mut H4Stream,
    seg: &[u8],
    expect_ack: bool,
    timeout_ms: i32,
) -> Result<(), String> {
    debug_assert!(!seg.is_empty() && seg.len() <= MAX_TLV_SEGMENT);
    let plen = seg.len() + 2;
    let mut pkt = Vec::with_capacity(4 + plen);
    pkt.push(0x01); // H4 command
    pkt.extend_from_slice(&EDL_PATCH_CMD_OPCODE.to_le_bytes());
    pkt.extend_from_slice(&(plen as u16).to_le_bytes());
    pkt.push(EDL_PATCH_TLV_REQ_CMD);
    pkt.push(seg.len() as u8);
    pkt.extend_from_slice(seg);

    write_all(fd, &pkt).map_err(|e| format!("segment write failed: {e}"))?;
    drain_tx(fd);

    if expect_ack {
        let frame = stream
            .wait_for(fd, timeout_ms, |f| {
                f.len() >= 6 && f[1] == 0xff && f[3] == 0x00 && f[4] == 0x04 // EDL_TVL_DNLD_RES_EVT
            })
            .ok_or_else(|| {
                format!(
                    "TLV segment (len {}) timed out waiting for VSE rtype=0x04",
                    seg.len()
                )
            })?;
        // Full frame: 04 ff 03 cresp rtype result
        if frame.len() != 6 || frame[5] != 0x00 {
            return Err(format!(
                "TLV segment ACK error frame: {} (expect 04 ff 03 00 04 00)",
                hex(&frame)
            ));
        }
    } else {
        // Keep UART RX clean in case chip emits anything unexpected.
        let mut tmp = [0u8; 512];
        loop {
            let mut pfd = libc::pollfd {
                fd,
                events: libc::POLLIN,
                revents: 0,
            };
            // SAFETY: one valid pollfd, non-blocking timeout 0.
            if unsafe { libc::poll(&mut pfd, 1, 0) } <= 0 || (pfd.revents & libc::POLLIN) == 0 {
                break;
            }
            // SAFETY: data is ready per poll on owned fd.
            let n = unsafe { libc::read(fd, tmp.as_mut_ptr() as *mut libc::c_void, tmp.len()) };
            if n <= 0 {
                break;
            }
            stream.feed(&tmp[..n as usize]);
        }
        while stream.next_frame().is_some() {}
    }
    Ok(())
}

fn read_u32_le(b: &[u8], off: usize) -> Result<u32, String> {
    if b.len() < off + 4 {
        return Err("buffer too small for u32".into());
    }
    Ok(u32::from_le_bytes([b[off], b[off + 1], b[off + 2], b[off + 3]]))
}

/// Download a QCA TLV file following mainline `qca_download_firmware` rules.
fn download_tlv(
    fd: i32,
    stream: &mut H4Stream,
    data: &[u8],
    is_patch: bool,
) -> Result<(), String> {
    if data.len() < 8 {
        return Err(format!("TLV file too small ({} bytes)", data.len()));
    }
    let type_len = read_u32_le(data, 0)?;
    let tlv_type = (type_len & 0xff) as u8;
    let length = (type_len >> 8) & 0x00ff_ffff;
    if data.len() - 4 != length as usize {
        return Err(format!(
            "TLV header length {} != file size - 4 ({})",
            length,
            data.len() - 4
        ));
    }
    let download_mode = if is_patch { data[14] } else { 3 };
    if is_patch {
        let prod = u16::from_le_bytes([data[16], data[17]]);
        let rom = u16::from_le_bytes([data[18], data[19]]);
        let pver = u16::from_le_bytes([data[20], data[21]]);
        let entry = read_u32_le(data, 24)?;
        eprintln!(
            "btattach: patch TLV type=0x{tlv_type} len={length} prod=0x{prod:04x} rom=0x{rom:04x} pver=0x{pver:04x} entry=0x{entry:x} download_mode={download_mode}"
        );
    } else {
        eprintln!("btattach: NVM TLV type=0x{tlv_type} len={length} (sent verbatim)");
    }

    let total = data.len();
    let segments = (total + MAX_TLV_SEGMENT - 1) / MAX_TLV_SEGMENT;
    let start = Instant::now();
    for i in 0..segments {
        let off = i * MAX_TLV_SEGMENT;
        let end = (off + MAX_TLV_SEGMENT).min(total);
        let seg = &data[off..end];
        let last = end == total;
        let mode = if last || !is_patch { 0 } else { download_mode };
        // Mainline skips VSE and CC events only for QCA_SKIP_EVT_VSE / VSE_CC
        // (1 and 3); otherwise every segment is sent synchronously.
        let expect_ack = last || !(mode == 1 || mode == 3);
        send_tlv_segment(fd, stream, seg, expect_ack, 10_000)?;
        if !expect_ack {
            // Small gap between skipped-ACK segments gives ROM patch writer
            // extra slack beyond line rate even with CRTSCTS active.
            std::thread::sleep(Duration::from_millis(1));
        } else if !last {
            // Sync ACK already paces the segment; tiny settle for ROM loader.
            std::thread::sleep(Duration::from_millis(1));
        } else {
            eprintln!(
                "btattach: segment {}/{} ({} bytes, ACKed) done in {:.1}s",
                i + 1,
                segments,
                seg.len(),
                start.elapsed().as_secs_f64()
            );
        }
        if (i + 1) % 200 == 0 || i + 1 == segments {
            eprintln!(
                "btattach: segment {}/{} ({:.1}s)",
                i + 1,
                segments,
                start.elapsed().as_secs_f64()
            );
        }
    }
    Ok(())
}

fn fwload_files(fd: i32, stream: &mut H4Stream, fw_dir: &str) -> Result<(), String> {
    // Ensure ldisc is N_TTY so line discipline does not steal raw H4 bytes.
    set_ldisc(fd, N_TTY).map_err(|e| format!("set N_TTY failed: {e}"))?;
    set_term(fd, libc::B115200);
    std::thread::sleep(Duration::from_millis(50));

    let patch_path = std::path::Path::new(fw_dir).join(FW_PATCH_NAME);
    let nvm_path = std::path::Path::new(fw_dir).join(FW_NVM_NAME);

    let patch = std::fs::read(&patch_path)
        .map_err(|e| format!("read {}: {e}", patch_path.display()))?;
    let nvm = std::fs::read(&nvm_path)
        .map_err(|e| format!("read {}: {e}", nvm_path.display()))?;

    // Try to get a clean ROM/EDL state before sending patch segments.
    let mut ver = qca_version_req(fd, stream, 1000);
    if ver.is_none() {
        eprintln!("btattach: no initial version reply; sending HCI_Reset");
        let _ = hci_reset_raw(fd, stream, 800);
        std::thread::sleep(Duration::from_millis(100));
        ver = qca_version_req(fd, stream, 1500);
    }
    let v0 = ver.ok_or_else(|| "chip did not respond to version request at 115200".to_string())?;
    eprintln!("btattach: pre-download version {v0}");
    if v0.product != 0x0a || v0.rom != 0x0201 {
        eprintln!("btattach: warning unexpected chip version, continuing");
    }

    download_tlv(fd, stream, &patch, true)?;
    std::thread::sleep(Duration::from_millis(10));
    download_tlv(fd, stream, &nvm, false)?;
    std::thread::sleep(Duration::from_millis(50));

    let v1 = qca_version_req(fd, stream, 2000)
        .ok_or_else(|| "chip did not answer version request after firmware download".to_string())?;
    eprintln!("btattach: post-download version {v1}");
    let ok_reset = hci_reset_raw(fd, stream, 2000);
    eprintln!("btattach: post-download HCI_Reset ok={ok_reset}");
    std::thread::sleep(Duration::from_millis(100));
    if !ok_reset {
        return Err("post-download HCI_Reset failed".into());
    }
    Ok(())
}

/// Temporarily mount an empty tmpfs over `/lib/firmware/qca` so kernel
/// `request_firmware("qca/crbtfw21.tlv")` returns `-ENOENT` and `qca_setup`
/// takes its documented "run with original fw/config" skip path (`ret = 0`)
/// instead of running the broken 4.14 patch downloader. Unmount restores the
/// original symlinks untouched; tmpfs mounts also vanish on reboot.
struct HiddenFw {
    fw_dir: String,
    active: bool,
}

impl HiddenFw {
    fn hide(fw_dir: &str) -> Result<Self, String> {
        let c_dir = CString::new(fw_dir).map_err(|_| "bad fw dir".to_string())?;
        let fs = b"tmpfs\0";
        // SAFETY: mount(2) over an existing directory; flags=0.
        let r = unsafe {
            libc::mount(
                fs.as_ptr() as *const libc::c_char,
                c_dir.as_ptr(),
                fs.as_ptr() as *const libc::c_char,
                0,
                std::ptr::null(),
            )
        };
        if r != 0 {
            return Err(format!(
                "mount tmpfs on {fw_dir} failed: {}",
                io::Error::last_os_error()
            ));
        }
        eprintln!("btattach: mounted empty tmpfs over {fw_dir} during kernel qca_setup");
        Ok(Self {
            fw_dir: fw_dir.to_string(),
            active: true,
        })
    }

    fn restore(&mut self) {
        if !self.active {
            return;
        }
        if let Ok(c_dir) = CString::new(self.fw_dir.clone()) {
            // SAFETY: unmount only the tmpfs we mounted (MNT_DETACH).
            let r = unsafe { libc::umount2(c_dir.as_ptr(), libc::MNT_DETACH) };
            if r != 0 {
                eprintln!(
                    "btattach: failed to unmount tmpfs on {}: {}",
                    self.fw_dir,
                    io::Error::last_os_error()
                );
            } else {
                eprintln!("btattach: unmounted tmpfs, firmware symlinks visible again");
            }
        }
        self.active = false;
    }
}

impl Drop for HiddenFw {
    fn drop(&mut self) {
        self.restore();
    }
}

fn unblock_bt_rfkill() -> usize {
    let mut unblocked = 0;
    if let Ok(rd) = std::fs::read_dir("/sys/class/rfkill") {
        for entry in rd.filter_map(Result::ok) {
            let base = entry.path();
            let kind = std::fs::read_to_string(base.join("type")).unwrap_or_default();
            if kind.trim() == "bluetooth" {
                if std::fs::write(base.join("soft"), "0").is_ok() {
                    unblocked += 1;
                }
            }
        }
    }
    unblocked
}

fn do_attach(dev: &str, with_fwload: bool) -> i32 {
    install_signal_handlers();

    let fd = match open_tty(dev) {
        Ok(fd) => fd,
        Err(e) => {
            eprintln!("{dev}: {e}");
            return 1;
        }
    };
    let mut stream = H4Stream::new();

    if with_fwload {
        if let Err(e) = fwload_files(fd, &mut stream, DEFAULT_FW_DIR) {
            eprintln!("btattach: firmware download failed: {e}");
            // SAFETY: fd owned by this process.
            unsafe { libc::close(fd) };
            return 1;
        }
        eprintln!("btattach: userspace firmware load complete");
    } else {
        // Raw attach: verify chip answers before touching line discipline.
        let _ = set_ldisc(fd, N_TTY);
        set_term(fd, libc::B115200);
        if qca_version_req(fd, &mut stream, 1000).is_none() {
            eprintln!("btattach: chip not answering on {dev} before attach");
            unsafe { libc::close(fd) };
            return 1;
        }
    }

    // Keep tty at 115200 with flow control, matching qca_proto init_speed=0.
    let _ = set_ldisc(fd, N_TTY);
    set_term(fd, libc::B115200);
    std::thread::sleep(Duration::from_millis(50));

    // Hide patch symlink across kernel qca_setup so it does not re-download.
    let mut hidden = match HiddenFw::hide(DEFAULT_FW_DIR) {
        Ok(h) => h,
        Err(e) => {
            eprintln!("btattach: refusing kernel attach without hiding patch: {e}");
            unsafe { libc::close(fd) };
            return 1;
        }
    };

    let ldisc = N_HCI;
    // SAFETY: TIOCSETD expects a pointer to int.
    if unsafe { libc::ioctl(fd, libc::TIOCSETD as _, &ldisc) } < 0 {
        eprintln!("TIOCSETD N_HCI: {}", io::Error::last_os_error());
        hidden.restore();
        unsafe { libc::close(fd) };
        return 1;
    }
    let proto = HCI_UART_QCA;
    // SAFETY: HCIUARTSETPROTO takes the protocol number as third arg.
    if unsafe { libc::ioctl(fd, HCIUARTSETPROTO as _, proto as libc::c_ulong) } < 0 {
        eprintln!("HCIUARTSETPROTO: {}", io::Error::last_os_error());
        hidden.restore();
        unsafe { libc::close(fd) };
        return 1;
    }
    eprintln!("btattach: attached N_HCI proto QCA; waiting for qca_setup skip");

    // qca_setup with -ENOENT only sends one version request (<50 ms).
    // Wait for hci0 sysfs to appear and give qca_setup time to finish, then
    // restore the firmware symlink.
    let mut saw_hci = false;
    for _ in 0..50 {
        if std::path::Path::new("/sys/class/bluetooth/hci0").exists() {
            saw_hci = true;
            break;
        }
        std::thread::sleep(Duration::from_millis(100));
    }
    std::thread::sleep(Duration::from_secs(3));
    hidden.restore();
    eprintln!("btattach: hci0 sysfs present={saw_hci}");

    let unblocked = unblock_bt_rfkill();
    println!("btattach: rfkill bluetooth unblocked {unblocked}");
    use std::io::Write;
    let _ = io::stdout().flush();

    while RUNNING.load(Ordering::SeqCst) {
        std::thread::sleep(Duration::from_millis(500));
    }
    eprintln!("btattach: signal received; detaching");
    let _ = set_ldisc(fd, N_TTY);
    // SAFETY: fd owned by this process.
    unsafe { libc::close(fd) };
    0
}

fn reset_reply(fd: i32, ms: i32) -> bool {
    let cmd = [0x01u8, 0x03, 0x0c, 0x00]; // HCI_Reset
    if write_all(fd, &cmd).is_err() {
        return false;
    }
    drain_tx(fd);
    let mut stream = H4Stream::new();
    stream
        .wait_for(fd, ms, |f| f.len() >= 3 && f[1] == 0x0e)
        .is_some()
}

fn probe(dev: &str, raw: bool) -> i32 {
    let fd = match open_tty(dev) {
        Ok(fd) => fd,
        Err(e) => {
            eprintln!("{dev}: {e}");
            return 1;
        }
    };
    let _ = set_ldisc(fd, N_TTY);
    let bauds: [(&str, libc::speed_t); 3] = [
        ("115200", libc::B115200),
        ("921600", libc::B921600),
        ("3000000", libc::B3000000),
    ];
    let mut replied = false;
    for (name, sp) in bauds {
        set_term(fd, sp);
        if !raw {
            if reset_reply(fd, 300) {
                println!("baud {name}: HCI_Reset answered");
                replied = true;
            }
        }
        let mut stream = H4Stream::new();
        match qca_version_req(fd, &mut stream, 500) {
            Some(v) => {
                println!("baud {name}: qca version {v}");
                replied = true;
            }
            None => println!("baud {name}: qca version no reply"),
        }
    }
    // SAFETY: fd owned by this process.
    unsafe { libc::close(fd) };
    if replied { 0 } else { 2 }
}

fn wake(dev: &str) -> i32 {
    let fd = match open_tty(dev) {
        Ok(fd) => fd,
        Err(e) => {
            eprintln!("{dev}: {e}");
            return 1;
        }
    };
    let _ = set_ldisc(fd, N_TTY);
    set_term(fd, libc::B115200);
    let ok = reset_reply(fd, 400);
    println!("wake: {}", if ok { "reset answered" } else { "no reply" });
    // SAFETY: fd owned by this process.
    unsafe { libc::close(fd) };
    if ok { 0 } else { 1 }
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-btattach {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    let code = match args.first().map(String::as_str) {
        Some("probe") => {
            let dev = args.get(1).map(String::as_str).unwrap_or("/dev/ttyHS0");
            probe(dev, args.get(2).map(String::as_str) == Some("raw"))
        }
        Some("wake") => wake(args.get(1).map(String::as_str).unwrap_or("/dev/ttyHS0")),
        Some("fwload") => {
            let dev = args.get(1).map(String::as_str).unwrap_or("/dev/ttyHS0");
            let fw_dir = args.get(2).map(String::as_str).unwrap_or(DEFAULT_FW_DIR);
            match open_tty(dev) {
                Ok(fd) => {
                    let mut stream = H4Stream::new();
                    let r = fwload_files(fd, &mut stream, fw_dir);
                    // SAFETY: fd owned here.
                    unsafe { libc::close(fd) };
                    match r {
                        Ok(()) => {
                            println!("fwload: patch+NVM download verified");
                            0
                        }
                        Err(e) => {
                            eprintln!("fwload: FAILED: {e}");
                            1
                        }
                    }
                }
                Err(e) => {
                    eprintln!("{dev}: {e}");
                    1
                }
            }
        }
        Some("raw-attach") => {
            let dev = args.get(1).map(String::as_str).unwrap_or("/dev/ttyHS0");
            do_attach(dev, false)
        }
        Some(dev) => do_attach(dev, true),
        None => do_attach("/dev/ttyHS0", true),
    };
    std::process::exit(code);
}
