// nb_helper — Phase 0 input helper cho display bridge X11 của NovaBrowser.
//
// Không dùng crate ngoài (chỉ std + FFI libc) để cross-compile static musl
// từ host Windows bằng rust-lld:
//   rustc --target aarch64-unknown-linux-musl -C linker=rust-lld \
//         -C link-self-contained=yes -C strip=symbols -O \
//         tools/display-bridge/input/nb_helper.rs -o out/nb_helper
//
// Lệnh:
//   nb_helper nodes                  in ra event node của bàn phím + chuột ảo
//   nb_helper daemon <fifo>          tạo bàn phím ảo + chuột ảo (uinput), ghi
//                                    "KB=<node> MOUSE=<node>" vào <fifo>.nodes,
//                                    rồi đọc lệnh từ FIFO:
//                                      type <text>     gõ chuỗi ASCII
//                                      key <tên>|ctrl+<x>  enter|backspace|tab|esc|up|down
//                                          |left|right|home|end|pageup|pagedown|delete
//                                          |f5|f6|<chữ cái>|ctrl+l|ctrl+w|ctrl+t|ctrl+r|ctrl+a
//                                      wheel <±n>      lăn con lăn chuột
//                                      clear           Ctrl+A rồi Backspace
//                                      quit
//
// Phase 0: đây là "đường bàn phím ảo qua uinput" (xem docs/gecko-decisions.md
// Q5). Telex để Phase 2.

use std::fs::{self, File, OpenOptions};
use std::io::{BufRead, BufReader, Read, Write};
use std::os::unix::io::AsRawFd;
use std::thread::sleep;
use std::time::Duration;

const UINPUT_PATH: &str = "/dev/uinput";

const EV_SYN: u16 = 0;
const EV_KEY: u16 = 1;
const EV_REL: u16 = 2;
const SYN_REPORT: u16 = 0;
const REL_X: u16 = 0;
const REL_Y: u16 = 1;
const REL_WHEEL: u16 = 8;
const BTN_LEFT: u16 = 0x110;

const KEY_ESC: u16 = 1;
const KEY_1: u16 = 2;
const KEY_0: u16 = 11;
const KEY_MINUS: u16 = 12;
const KEY_EQUAL: u16 = 13;
const KEY_BACKSPACE: u16 = 14;
const KEY_TAB: u16 = 15;
const KEY_Q: u16 = 16;
const KEY_W: u16 = 17;
const KEY_R: u16 = 19;
const KEY_T: u16 = 20;
const KEY_ENTER: u16 = 28;
const KEY_LEFTCTRL: u16 = 29;
const KEY_A: u16 = 30;
const KEY_F: u16 = 33;
const KEY_L: u16 = 38;
const KEY_SEMICOLON: u16 = 39;
const KEY_APOSTROPHE: u16 = 40;
const KEY_GRAVE: u16 = 41;
const KEY_LEFTSHIFT: u16 = 42;
const KEY_BACKSLASH: u16 = 43;
const KEY_Z: u16 = 44;
const KEY_COMMA: u16 = 51;
const KEY_DOT: u16 = 52;
const KEY_SLASH: u16 = 53;
const KEY_SPACE: u16 = 57;
const KEY_F5: u16 = 63;
const KEY_F6: u16 = 64;
const KEY_LEFTALT: u16 = 56;
const KEY_HOME: u16 = 102;
const KEY_UP: u16 = 103;
const KEY_PAGEUP: u16 = 104;
const KEY_LEFT: u16 = 105;
const KEY_RIGHT: u16 = 106;
const KEY_END: u16 = 107;
const KEY_DOWN: u16 = 108;
const KEY_PAGEDOWN: u16 = 109;
const KEY_DELETE: u16 = 111;

// ioctl numbers (generic, aarch64)
const UI_SET_EVBIT: u64 = 0x4004_5564;
const UI_SET_KEYBIT: u64 = 0x4004_5565;
const UI_SET_RELBIT: u64 = 0x4004_5566;
const UI_DEV_SETUP: u64 = 0x4055_5503;
const UI_DEV_CREATE: u64 = 0x5501;
const UI_DEV_DESTROY: u64 = 0x5502;

#[repr(C)]
struct UinputSetup {
    bustype: u16,
    vendor: u16,
    product: u16,
    version: u16,
    name: [u8; 80],
    ff_effects_max: u32,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct InputEvent {
    sec: i64,
    usec: i64,
    typ: u16,
    code: u16,
    value: i32,
}

extern "C" {
    fn ioctl(fd: i32, request: u64, ...) -> i32;
}

fn emit(fd: &File, typ: u16, code: u16, value: i32) {
    let ev = InputEvent { sec: 0, usec: 0, typ, code, value };
    let bytes = unsafe {
        std::slice::from_raw_parts(&ev as *const InputEvent as *const u8,
                                   std::mem::size_of::<InputEvent>())
    };
    let _ = (&*fd).write_all(bytes);
}

fn syn(fd: &File) { emit(fd, EV_SYN, SYN_REPORT, 0); }

fn ioctl_i(fd: &File, req: u64, arg: i32) -> bool {
    unsafe { ioctl(fd.as_raw_fd(), req, arg as i32) >= 0 }
}

fn create_device(name: &str, keys: &[u16], rels: &[u16]) -> Result<File, String> {
    let fd = OpenOptions::new()
        .write(true)
        .open(UINPUT_PATH)
        .map_err(|e| format!("open {}: {}", UINPUT_PATH, e))?;
    if !ioctl_i(&fd, UI_SET_EVBIT, EV_KEY as i32) {
        return Err("UI_SET_EVBIT EV_KEY".into());
    }
    if !ioctl_i(&fd, UI_SET_EVBIT, EV_SYN as i32) {
        return Err("UI_SET_EVBIT EV_SYN".into());
    }
    if !rels.is_empty() && !ioctl_i(&fd, UI_SET_EVBIT, EV_REL as i32) {
        return Err("UI_SET_EVBIT EV_REL".into());
    }
    for &k in keys {
        if !ioctl_i(&fd, UI_SET_KEYBIT, k as i32) {
            return Err(format!("UI_SET_KEYBIT {}", k));
        }
    }
    for &r in rels {
        if !ioctl_i(&fd, UI_SET_RELBIT, r as i32) {
            return Err(format!("UI_SET_RELBIT {}", r));
        }
    }
    let mut setup = UinputSetup {
        bustype: 0x03,
        vendor: 0x1209,
        product: 0x4e42,
        version: 1,
        name: [0; 80],
        ff_effects_max: 0,
    };
    let nb = name.as_bytes();
    let n = nb.len().min(79);
    setup.name[..n].copy_from_slice(&nb[..n]);
    let rc = unsafe {
        ioctl(fd.as_raw_fd(), UI_DEV_SETUP, &setup as *const UinputSetup)
    };
    let mut rc = rc;
    if rc < 0 {
        let e1 = std::io::Error::last_os_error();
        // Kernel cũ: giao diện write(uinput_user_dev) trên cùng fd trước
        // UI_DEV_CREATE. struct uinput_user_dev = name[80] + input_id(8) +
        // ff_effects_max(4) + absmax/absmin/absfuzz/absflat (4*64*4) = 1116 B.
        let mut legacy = [0u8; 1116];
        legacy[..n].copy_from_slice(&setup.name[..n]);
        legacy[80] = 0x03;
        legacy[81] = 0x00;
        legacy[82] = 0x09;
        legacy[83] = 0x00;
        legacy[84] = 0x42;
        legacy[85] = 0x00;
        legacy[86] = 0x4e;
        legacy[87] = 0x00;
        (&fd).write_all(&legacy).map_err(|e| format!("legacy write: {}", e))?;
        rc = 0;
        let _ = e1;
    }
    let rc2 = unsafe { ioctl(fd.as_raw_fd(), UI_DEV_CREATE) };
    if rc2 < 0 {
        return Err(format!("UI_DEV_CREATE: {}", std::io::Error::last_os_error()));
    }
    Ok(fd)
}

fn find_event_node(name: &str) -> Option<String> {
    for _ in 0..40 {
        if let Ok(rd) = fs::read_dir("/sys/class/input") {
            for e in rd.flatten() {
                let fname = e.file_name();
                let fname = fname.to_string_lossy();
                if !fname.starts_with("event") {
                    continue;
                }
                let p = format!("/sys/class/input/{}/device/name", fname);
                if let Ok(s) = fs::read_to_string(&p) {
                    if s.trim() == name {
                        return Some(format!("/dev/input/{}", fname));
                    }
                }
            }
        }
        sleep(Duration::from_millis(50));
    }
    None
}

fn all_keycodes() -> Vec<u16> {
    let mut v: Vec<u16> = (1..=127).collect();
    v.extend_from_slice(&[BTN_LEFT, 128, 129, 130, 131, 132, 133, 134, 135,
                          136, 137, 138, 139, 140, 141, 142, 143, 240, 224,
                          225, 226, 227, 228, 229, 230, 231, 232, 233, 234,
                          235, 236, 237, 238, 239]);
    v
}

/// Trả về (keycode, cần Shift) cho một ký tự ASCII.
fn char_to_key(c: char) -> Option<(u16, bool)> {
    let lo = c.to_ascii_lowercase();
    if lo.is_ascii_lowercase() {
        let code = KEY_Q + (lo as u16 - 'a' as u16); // q=16..p=25; a..z lệch ở đây
        // evdev: KEY_Q..KEY_P = 16..25, KEY_A..KEY_L = 30..38, KEY_Z..KEY_M = 44..50
        let code = match lo {
            'q' => 16, 'w' => 17, 'e' => 18, 'r' => 19, 't' => 20, 'y' => 21,
            'u' => 22, 'i' => 23, 'o' => 24, 'p' => 25,
            'a' => 30, 's' => 31, 'd' => 32, 'f' => 33, 'g' => 34, 'h' => 35,
            'j' => 36, 'k' => 37, 'l' => 38,
            'z' => 44, 'x' => 45, 'c' => 46, 'v' => 47, 'b' => 48, 'n' => 49,
            'm' => 50,
            _ => code,
        };
        return Some((code, c.is_ascii_uppercase()));
    }
    let pair: (u16, bool) = match c {
        '1' => (KEY_1, false), '2' => (3, false), '3' => (4, false),
        '4' => (5, false), '5' => (6, false), '6' => (7, false),
        '7' => (8, false), '8' => (9, false), '9' => (10, false),
        '0' => (KEY_0, false),
        '!' => (KEY_1, true), '@' => (3, true), '#' => (4, true),
        '$' => (5, true), '%' => (6, true), '^' => (7, true),
        '&' => (8, true), '*' => (9, true), '(' => (10, true),
        ')' => (KEY_0, true),
        '-' => (KEY_MINUS, false), '_' => (KEY_MINUS, true),
        '=' => (KEY_EQUAL, false), '+' => (KEY_EQUAL, true),
        '[' => (26, false), '{' => (26, true),
        ']' => (27, false), '}' => (27, true),
        ';' => (KEY_SEMICOLON, false), ':' => (KEY_SEMICOLON, true),
        '\'' => (KEY_APOSTROPHE, false), '"' => (KEY_APOSTROPHE, true),
        '`' => (KEY_GRAVE, false), '~' => (KEY_GRAVE, true),
        '\\' => (KEY_BACKSLASH, false), '|' => (KEY_BACKSLASH, true),
        ',' => (KEY_COMMA, false), '<' => (KEY_COMMA, true),
        '.' => (KEY_DOT, false), '>' => (KEY_DOT, true),
        '/' => (KEY_SLASH, false), '?' => (KEY_SLASH, true),
        ' ' => (KEY_SPACE, false),
        '\n' => (KEY_ENTER, false),
        _ => return None,
    };
    Some(pair)
}

struct Inputs {
    kb: File,
    mouse: File,
}

impl Inputs {
    fn key(&self, code: u16) {
        self.combo(&[code]);
    }
    fn combo(&self, codes: &[u16]) {
        if codes.is_empty() {
            return;
        }
        let mods = &codes[..codes.len() - 1];
        for &m in mods {
            emit(&self.kb, EV_KEY, m, 1);
            syn(&self.kb);
            sleep(Duration::from_micros(20_000));
        }
        let last = codes[codes.len() - 1];
        emit(&self.kb, EV_KEY, last, 1);
        syn(&self.kb);
        sleep(Duration::from_micros(25_000));
        emit(&self.kb, EV_KEY, last, 0);
        syn(&self.kb);
        sleep(Duration::from_micros(25_000));
        for &m in mods.iter().rev() {
            emit(&self.kb, EV_KEY, m, 0);
            syn(&self.kb);
            sleep(Duration::from_micros(20_000));
        }
    }
    fn type_text(&self, text: &str) {
        for c in text.chars() {
            if let Some((code, shift)) = char_to_key(c) {
                if shift {
                    emit(&self.kb, EV_KEY, KEY_LEFTSHIFT, 1);
                    syn(&self.kb);
                    sleep(Duration::from_micros(10_000));
                }
                self.key(code);
                if shift {
                    emit(&self.kb, EV_KEY, KEY_LEFTSHIFT, 0);
                    syn(&self.kb);
                    sleep(Duration::from_micros(10_000));
                }
            }
        }
    }
    fn wheel(&self, n: i32) {
        let steps = n.unsigned_abs();
        let dir = if n >= 0 { 1 } else { -1 };
        for _ in 0..steps {
            emit(&self.mouse, EV_REL, REL_WHEEL, dir);
            syn(&self.mouse);
            sleep(Duration::from_micros(30_000));
        }
    }
}

/// Một tổ hợp phím: 0+ modifier (Ctrl/Shift/Alt) rồi tới phím chính.
/// Ví dụ "ctrl+l" -> [KEY_LEFTCTRL, KEY_L]; "enter" -> [KEY_ENTER].
fn parse_key(name: &str) -> Option<Vec<u16>> {
    let parts: Vec<&str> = name.trim().split('+').collect();
    if parts.is_empty() || parts.iter().any(|p| p.is_empty()) {
        return None;
    }
    let mut out: Vec<u16> = Vec::new();
    for (i, p) in parts.iter().enumerate() {
        let last = i + 1 == parts.len();
        let code = match *p {
            "ctrl" | "control" if !last => KEY_LEFTCTRL,
            "shift" if !last => KEY_LEFTSHIFT,
            "alt" if !last => KEY_LEFTALT,
            "enter" | "return" if last => KEY_ENTER,
            "backspace" if last => KEY_BACKSPACE,
            "tab" if last => KEY_TAB,
            "esc" | "escape" if last => KEY_ESC,
            "up" if last => KEY_UP,
            "down" if last => KEY_DOWN,
            "left" if last => KEY_LEFT,
            "right" if last => KEY_RIGHT,
            "home" if last => KEY_HOME,
            "end" if last => KEY_END,
            "pageup" if last => KEY_PAGEUP,
            "pagedown" if last => KEY_PAGEDOWN,
            "delete" | "del" if last => KEY_DELETE,
            "f5" if last => KEY_F5,
            "f6" if last => KEY_F6,
            "shift" if last => KEY_LEFTSHIFT,
            "ctrl" if last => KEY_LEFTCTRL,
            s if last && s.len() == 1 => char_to_key(s.chars().next().unwrap()).map(|(c, _)| c)?,
            _ => return None,
        };
        out.push(code);
    }
    Some(out)
}

fn daemon(fifo: &str) -> Result<(), String> {
    let keys = all_keycodes();
    let kb = create_device("NovaBrowser OSK", &keys, &[])?;
    let mouse = create_device("NovaBrowser Wheel", &[BTN_LEFT], &[REL_X, REL_Y, REL_WHEEL])?;
    let kb_node = find_event_node("NovaBrowser OSK").unwrap_or_else(|| "?".into());
    let ms_node = find_event_node("NovaBrowser Wheel").unwrap_or_else(|| "?".into());
    let nodes = format!("KB={} MOUSE={}\n", kb_node, ms_node);
    let _ = fs::write(format!("{}.nodes", fifo), &nodes);
    println!("{}", nodes.trim());
    // Mở FIFO O_RDWR để không nhận EOF khi chưa có writer / writer đóng.
    let f = OpenOptions::new()
        .read(true)
        .write(true)
        .open(fifo)
        .map_err(|e| format!("open fifo {}: {}", fifo, e))?;
    let mut reader = BufReader::new(f);
    let inputs = Inputs { kb, mouse };
    let mut line = String::new();
    loop {
        line.clear();
        match reader.read_line(&mut line) {
            Ok(0) => {
                sleep(Duration::from_millis(50));
            }
            Ok(_) => {
                let cmd = line.trim_end_matches(['\r', '\n']);
                if cmd == "quit" || cmd == "exit" {
                    break;
                } else if let Some(t) = cmd.strip_prefix("type ") {
                    inputs.type_text(t);
                } else if let Some(k) = cmd.strip_prefix("key ") {
                    match parse_key(k.trim()) {
                        Some(codes) => inputs.combo(&codes),
                        None => eprintln!("nb_helper: unknown key '{}'", k.trim()),
                    }
                } else if let Some(n) = cmd.strip_prefix("wheel ") {
                    if let Ok(v) = n.trim().parse::<i32>() {
                        inputs.wheel(v);
                    }
                } else if cmd == "clear" || cmd == "ctrl-a" {
                    emit(&inputs.kb, EV_KEY, KEY_LEFTCTRL, 1);
                    syn(&inputs.kb);
                    sleep(Duration::from_micros(20_000));
                    inputs.key(KEY_A);
                    emit(&inputs.kb, EV_KEY, KEY_LEFTCTRL, 0);
                    syn(&inputs.kb);
                    sleep(Duration::from_micros(20_000));
                    if cmd == "clear" {
                        inputs.key(KEY_BACKSPACE);
                    }
                }
            }
            Err(_) => sleep(Duration::from_millis(100)),
        }
    }
    Ok(())
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 2 {
        eprintln!("usage: nb_helper daemon <fifo> | nodes");
        std::process::exit(2);
    }
    match args[1].as_str() {
        "daemon" => {
            let fifo = args.get(2).cloned().unwrap_or_else(|| "/opt/state/novabrowser-gecko/osk.fifo".into());
            if let Err(e) = daemon(&fifo) {
                eprintln!("nb_helper: {}", e);
                std::process::exit(1);
            }
        }
        "nodes" => {
            // Chỉ để kiểm tra nhanh: tạo rồi thoát.
            let keys = all_keycodes();
            match create_device("NovaBrowser OSK", &keys, &[]) {
                Ok(fd) => {
                    let node = find_event_node("NovaBrowser OSK");
                    println!("{:?}", node);
                    unsafe {
                        ioctl(fd.as_raw_fd(), UI_DEV_DESTROY);
                    }
                }
                Err(e) => {
                    eprintln!("nb_helper: {}", e);
                    std::process::exit(1);
                }
            }
        }
        _ => {
            eprintln!("unknown command");
            std::process::exit(2);
        }
    }
}
