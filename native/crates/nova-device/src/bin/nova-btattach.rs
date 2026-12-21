//! `nova-btattach` - attach the Bluetooth HCI line discipline to a serial
//! port, replacing the legacy C `tools/bt/btattach.c` helper in the native
//! initramfs.
//!
//!   nova-btattach [/dev/ttyHS0]          detect speed, attach QCA HCI
//!   nova-btattach probe [/dev/ttyHS0]    raw HCI_Reset + QCA version probe
//!   nova-btattach wake [/dev/ttyHS0]     send HCI_Reset at 115200
//!
//! The WCN3990 UART speed survives reboots (no reset GPIO), so attach probes
//! 115200 and 3 Mbaud first. The process keeps the tty open so the line
//! discipline stays attached.

use std::ffi::CString;
use std::io;
use std::time::Duration;

const N_HCI: i32 = 15;
const HCI_UART_QCA: i32 = 8;
/// `_IOW('U', 200, int)` on generic Linux (aarch64/x86_64).
const HCIUARTSETPROTO: u32 = 0x4004_55c8;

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
    t.c_cflag &= !(libc::CRTSCTS as libc::tcflag_t);
    t.c_cflag |= libc::CLOCAL | libc::CREAD;
    t.c_cflag = (t.c_cflag & !libc::CBAUD) | (speed & libc::CBAUD);
    // SAFETY: t is a valid termios for our tty fd.
    unsafe {
        libc::tcsetattr(fd, libc::TCSANOW, &t);
        libc::tcflush(fd, libc::TCIOFLUSH);
    }
}

fn write_fd(fd: i32, buf: &[u8]) -> bool {
    // SAFETY: valid buffer pointer/length for our fd.
    let n = unsafe { libc::write(fd, buf.as_ptr() as *const libc::c_void, buf.len()) };
    n == buf.len() as isize
}

fn wait_read(fd: i32, buf: &mut [u8], ms: i32) -> Option<usize> {
    let mut pfd = libc::pollfd {
        fd,
        events: libc::POLLIN,
        revents: 0,
    };
    // SAFETY: one valid pollfd.
    let pr = unsafe { libc::poll(&mut pfd, 1, ms) };
    if pr <= 0 {
        return None;
    }
    // SAFETY: valid mutable buffer.
    let n = unsafe { libc::read(fd, buf.as_mut_ptr() as *mut libc::c_void, buf.len()) };
    if n > 0 {
        Some(n as usize)
    } else {
        None
    }
}

fn reset_reply(fd: i32, ms: i32) -> bool {
    let cmd = [0x01u8, 0x03, 0x0c, 0x00]; // HCI_Reset
    if !write_fd(fd, &cmd) {
        return false;
    }
    let mut b = [0u8; 64];
    wait_read(fd, &mut b, ms).is_some()
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!(" {b:02x}")).collect()
}

fn probe(dev: &str, raw: bool) -> i32 {
    let fd = match open_tty(dev) {
        Ok(fd) => fd,
        Err(e) => {
            eprintln!("{dev}: {e}");
            return 1;
        }
    };
    let bauds: [(&str, libc::speed_t); 3] = [
        ("115200", libc::B115200),
        ("921600", libc::B921600),
        ("3000000", libc::B3000000),
    ];
    let mut replied = false;
    let mut buf = [0u8; 64];
    for (name, sp) in bauds {
        set_term(fd, sp);
        if !raw {
            if !reset_reply(fd, 400) {
                println!("baud {name}: no reply");
                continue;
            }
            if let Some(n) = wait_read(fd, &mut buf, 50) {
                println!("baud {name}: reply ({n}):{}", hex(&buf[..n]));
                replied = true;
            }
        }
        // QCA_GET_TARGET_VERSION: vendor command 0xfc00, 1-byte arg 0x19.
        let ver = [0x01u8, 0x00, 0xfc, 0x01, 0x19];
        let _ = write_fd(fd, &ver);
        if let Some(n) = wait_read(fd, &mut buf, 400) {
            println!("       qca version event ({n}):{}", hex(&buf[..n]));
            if n >= 17 && buf[0] == 0x04 && buf[1] == 0xff {
                let d = &buf[3..];
                let prod = u32::from_le_bytes([d[2], d[3], d[4], d[5]]);
                let patch = u16::from_le_bytes([d[6], d[7]]);
                let rom = u16::from_le_bytes([d[8], d[9]]);
                let soc = u32::from_le_bytes([d[10], d[11], d[12], d[13]]);
                println!("       product=0x{prod:08x} patch=0x{patch:04x} rom=0x{rom:04x} soc=0x{soc:08x}");
                println!(
                    "       qca_ver=0x{:016x}",
                    ((soc as u64) << 32) | ((prod as u64) << 16) | rom as u64
                );
            }
        } else {
            println!("       qca version: no reply");
        }
    }
    // SAFETY: fd owned by this process.
    unsafe {
        libc::close(fd);
    }
    if replied {
        0
    } else {
        2
    }
}

fn wake(dev: &str) -> i32 {
    let fd = match open_tty(dev) {
        Ok(fd) => fd,
        Err(e) => {
            eprintln!("{dev}: {e}");
            return 1;
        }
    };
    set_term(fd, libc::B115200);
    let ok = reset_reply(fd, 400);
    println!("wake: {}", if ok { "reset answered" } else { "no reply" });
    // SAFETY: fd owned by this process.
    unsafe {
        libc::close(fd);
    }
    if ok {
        0
    } else {
        1
    }
}

fn attach(dev: &str) -> i32 {
    let fd = match open_tty(dev) {
        Ok(fd) => fd,
        Err(e) => {
            eprintln!("{dev}: {e}");
            return 1;
        }
    };
    set_term(fd, libc::B115200);
    let mut speed = libc::B115200;
    if !reset_reply(fd, 300) {
        set_term(fd, libc::B3000000);
        if reset_reply(fd, 300) {
            speed = libc::B3000000;
        } else {
            set_term(fd, libc::B115200);
        }
    }
    println!(
        "btattach: {dev} at {}",
        if speed == libc::B115200 {
            "115200"
        } else {
            "3000000"
        }
    );
    let ldisc = N_HCI;
    // SAFETY: TIOCSETD expects a pointer to int.
    if unsafe { libc::ioctl(fd, libc::TIOCSETD as _, &ldisc) } < 0 {
        eprintln!("TIOCSETD N_HCI: {}", io::Error::last_os_error());
        return 1;
    }
    let proto = HCI_UART_QCA;
    // SAFETY: HCIUARTSETPROTO takes the protocol number as the third arg,
    // matching the legacy C helper's `ioctl(fd, HCIUARTSETPROTO, proto)`.
    if unsafe { libc::ioctl(fd, HCIUARTSETPROTO as _, proto as libc::c_ulong) } < 0 {
        eprintln!("HCIUARTSETPROTO: {}", io::Error::last_os_error());
        return 1;
    }
    println!("btattach: attached (proto QCA)");
    // rfkill entries appear once the HCI device registers; legacy init
    // slept ~2 s then wrote 0 to every bluetooth rfkill soft switch.
    for _ in 0..20 {
        if std::path::Path::new("/sys/class/bluetooth/hci0").exists() {
            break;
        }
        std::thread::sleep(Duration::from_millis(100));
    }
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
    println!("btattach: rfkill bluetooth unblocked {unblocked}");
    // Keep the descriptor open so the line discipline stays attached.
    loop {
        std::thread::sleep(Duration::from_secs(3600));
    }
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
        Some(dev) => attach(dev),
        None => attach("/dev/ttyHS0"),
    };
    std::process::exit(code);
}
