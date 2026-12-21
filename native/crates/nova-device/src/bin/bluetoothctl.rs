//! `bluetoothctl` - native Rust replacement for the BlueZ control tool.
//!
//! Speaks the kernel Bluetooth MGMT API directly (no BlueZ, no D-Bus) and
//! implements the subset used by the Nova shell:
//!
//!   bluetoothctl show
//!   bluetoothctl devices
//!   bluetoothctl --timeout 6 scan on
//!   bluetoothctl connect <MAC>
//!   bluetoothctl pair <MAC>
//!   bluetoothctl disconnect <MAC>
//!   bluetoothctl info <MAC>
//!   bluetoothctl power on|off
//!   bluetoothctl remove <MAC>
//!   bluetoothctl trust <MAC>
//!
//! Scanned/pairing devices are cached in /opt/state/bluetooth_devices so the
//! shell's Bluetooth settings page can list them across invocations.

use std::collections::BTreeMap;
use std::fs;
use std::io;
use std::os::fd::RawFd;
use std::path::Path;
use std::time::{Duration, Instant};

use nova_device::bt::{
    self, parse_mac, Mgmt, MGMT_EV_AUTH_FAILED, MGMT_EV_CMD_COMPLETE, MGMT_EV_CMD_STATUS,
    MGMT_EV_DEVICE_FOUND, MGMT_EV_USER_CONFIRM_REQUEST, MGMT_OP_PAIR_DEVICE, MGMT_SETTING_POWERED,
};

const AF_BLUETOOTH: libc::c_int = 31;
const BTPROTO_L2CAP: libc::c_int = 0;
const IO_CAP_NO_INPUT_NO_OUTPUT: u8 = 0x03;

#[derive(Clone)]
struct Dev {
    mac: String,
    name: String,
    connected: bool,
    trusted: bool,
}

fn cache_path() -> &'static str {
    if Path::new("/opt/state").is_dir() {
        "/opt/state/bluetooth_devices"
    } else {
        "/tmp/bluetooth_devices"
    }
}

fn load_cache() -> BTreeMap<String, Dev> {
    let mut map = BTreeMap::new();
    if let Ok(text) = fs::read_to_string(cache_path()) {
        for line in text.lines() {
            let f: Vec<&str> = line.split('\t').collect();
            if f.len() < 3 {
                continue;
            }
            if let Some(mac) = normalize_mac(f[0]) {
                map.insert(
                    mac.clone(),
                    Dev {
                        mac,
                        name: f[1].to_string(),
                        connected: f[2] == "1",
                        trusted: f.get(3).map(|s| *s == "1").unwrap_or(false),
                    },
                );
            }
        }
    }
    map
}

fn save_cache(map: &BTreeMap<String, Dev>) {
    let mut text = String::new();
    for d in map.values() {
        text.push_str(&format!(
            "{}\t{}\t{}\t{}\n",
            d.mac,
            d.name.replace('\t', " "),
            d.connected as u8,
            d.trusted as u8
        ));
    }
    let _ = fs::write(cache_path(), text);
}

fn normalize_mac(s: &str) -> Option<String> {
    parse_mac(s.trim()).map(|b| bt::mac(&b))
}

fn open_mgmt() -> Result<(Mgmt, u16), String> {
    let mgmt = Mgmt::open().map_err(|e| format!("mgmt socket: {e}"))?;
    let indexes = mgmt.index_list().map_err(|e| format!("index list: {e}"))?;
    let Some(index) = indexes.first().copied() else {
        return Err("No default controller available".into());
    };
    Ok((mgmt, index))
}

fn cmd_show() -> i32 {
    match open_mgmt() {
        Ok((mgmt, index)) => {
            let info = match mgmt.info(index) {
                Ok(i) => i,
                Err(e) => {
                    eprintln!("bluetoothctl: {e}");
                    return 1;
                }
            };
            println!("Controller {} NovaLinux", info.address);
            println!("Index: {index}");
            println!(
                "Powered: {}",
                if info.current_settings & MGMT_SETTING_POWERED != 0 {
                    "yes"
                } else {
                    "no"
                }
            );
            println!("Pairable: yes");
            println!("Discoverable: no");
            0
        }
        Err(e) => {
            eprintln!("bluetoothctl: {e}");
            1
        }
    }
}

fn cmd_devices() -> i32 {
    let map = load_cache();
    for d in map.values() {
        if d.connected {
            println!("Device {} {} Connected", d.mac, d.name);
        } else {
            println!("Device {} {}", d.mac, d.name);
        }
    }
    0
}

fn cmd_info(mac: &str) -> i32 {
    let Some(mac) = normalize_mac(mac) else {
        eprintln!("bluetoothctl: invalid MAC");
        return 2;
    };
    let map = load_cache();
    match map.get(&mac) {
        Some(d) => {
            println!("Device {} {}", d.mac, d.name);
            println!("Name: {}", d.name);
            println!("Paired: yes");
            println!("Trusted: {}", if d.trusted { "yes" } else { "no" });
            println!("Connected: {}", if d.connected { "yes" } else { "no" });
            0
        }
        None => {
            println!("Device {mac}");
            println!("Name: {mac}");
            println!("Paired: no");
            println!("Trusted: no");
            println!("Connected: no");
            1
        }
    }
}

fn ensure_powered(mgmt: &Mgmt, index: u16) -> Result<(), String> {
    let info = mgmt.info(index).map_err(|e| e.to_string())?;
    if info.current_settings & MGMT_SETTING_POWERED == 0 {
        mgmt.set_powered(index, true).map_err(|e| e.to_string())?;
    }
    Ok(())
}

fn trigger_of(ev: &bt::Event) -> Option<(u16, u8)> {
    if ev.opcode != MGMT_EV_CMD_COMPLETE && ev.opcode != MGMT_EV_CMD_STATUS {
        return None;
    }
    if ev.data.len() < 3 {
        return None;
    }
    let op = u16::from_le_bytes([ev.data[0], ev.data[1]]);
    Some((op, ev.data[2]))
}

fn scan(timeout_secs: u64) -> i32 {
    let (mgmt, index) = match open_mgmt() {
        Ok(x) => x,
        Err(e) => {
            eprintln!("bluetoothctl: {e}");
            return 1;
        }
    };
    if let Err(e) = ensure_powered(&mgmt, index) {
        eprintln!("bluetoothctl: power on: {e}");
        return 1;
    }
    let _ = mgmt.set_bondable(index, true);
    let _ = mgmt.set_connectable(index, true);
    let _ = mgmt.set_discoverable(index, true);
    if let Err(e) = mgmt.start_discovery(index) {
        eprintln!("bluetoothctl: scan: {e}");
        return 1;
    }
    println!("Discovery started");
    let deadline = Instant::now() + Duration::from_secs(timeout_secs.max(1));
    let mut map = load_cache();
    while Instant::now() < deadline {
        match mgmt.recv(300) {
            Ok(Some(ev)) => match ev.opcode {
                MGMT_EV_DEVICE_FOUND => {
                    if let Some((addr, name)) = bt::parse_device_found_named(&ev.data) {
                        let entry = map.entry(addr.clone()).or_insert_with(|| Dev {
                            mac: addr.clone(),
                            name: addr.clone(),
                            connected: false,
                            trusted: false,
                        });
                        if let Some(n) = name {
                            if !n.is_empty() && n != addr {
                                entry.name = n;
                            }
                        }
                        println!("Device {} {}", entry.mac, entry.name);
                    }
                }
                MGMT_EV_USER_CONFIRM_REQUEST => {
                    if let Some((addr, _hint, _value)) = bt::parse_user_confirm(&ev.data) {
                        if let Some(raw) = parse_mac(&addr) {
                            let _ = mgmt.confirm(index, &raw, true);
                        }
                    }
                }
                _ => {}
            },
            Ok(None) => {}
            Err(e) => {
                eprintln!("bluetoothctl: recv: {e}");
                break;
            }
        }
    }
    let _ = mgmt.stop_discovery(index);
    save_cache(&map);
    println!("Discovery stopped");
    0
}

fn l2cap_connect(addr: &[u8; 6], psm: u16, timeout: Duration) -> io::Result<()> {
    #[repr(C)]
    struct SockaddrL2 {
        family: u16,
        psm: u16,
        bdaddr: [u8; 6],
        cid: u16,
        bdaddr_type: u8,
    }
    // SAFETY: standard socket setup.
    let fd: RawFd = unsafe {
        libc::socket(
            AF_BLUETOOTH,
            libc::SOCK_SEQPACKET | libc::SOCK_CLOEXEC | libc::SOCK_NONBLOCK,
            BTPROTO_L2CAP,
        )
    };
    if fd < 0 {
        return Err(io::Error::last_os_error());
    }
    let sa = SockaddrL2 {
        family: AF_BLUETOOTH as u16,
        psm: psm.to_le(),
        bdaddr: *addr,
        cid: 0,
        bdaddr_type: 0,
    };
    // SAFETY: valid sockaddr_l2 buffer.
    let rc = unsafe {
        libc::connect(
            fd,
            &sa as *const SockaddrL2 as *const libc::sockaddr,
            std::mem::size_of::<SockaddrL2>() as libc::socklen_t,
        )
    };
    let mut result = Ok(());
    if rc != 0 {
        let err = io::Error::last_os_error();
        if err.raw_os_error() != Some(libc::EINPROGRESS) {
            result = Err(err);
        } else {
            let mut pfd = libc::pollfd {
                fd,
                events: libc::POLLOUT,
                revents: 0,
            };
            // SAFETY: one valid pollfd.
            let pr = unsafe { libc::poll(&mut pfd, 1, timeout.as_millis() as i32) };
            if pr <= 0 {
                result = Err(io::Error::new(
                    io::ErrorKind::TimedOut,
                    "L2CAP connect timeout",
                ));
            } else {
                let mut so_err: libc::c_int = 0;
                let mut len = std::mem::size_of::<libc::c_int>() as libc::socklen_t;
                // SAFETY: getsockopt writes an int into so_err.
                let r = unsafe {
                    libc::getsockopt(
                        fd,
                        libc::SOL_SOCKET,
                        libc::SO_ERROR,
                        &mut so_err as *mut _ as *mut libc::c_void,
                        &mut len,
                    )
                };
                if r != 0 {
                    result = Err(io::Error::last_os_error());
                } else if so_err != 0 {
                    result = Err(io::Error::from_raw_os_error(so_err));
                }
            }
        }
    }
    // SAFETY: fd owned by this function.
    unsafe {
        libc::close(fd);
    }
    result
}

fn pair_flow(mgmt: &Mgmt, index: u16, addr: &[u8; 6], timeout: Duration) -> Result<(), String> {
    let mut params = Vec::with_capacity(8);
    params.extend_from_slice(addr);
    params.push(0); // BR/EDR
    params.push(IO_CAP_NO_INPUT_NO_OUTPUT);
    mgmt.send(MGMT_OP_PAIR_DEVICE, index, &params)
        .map_err(|e| e.to_string())?;
    let deadline = Instant::now() + timeout;
    while Instant::now() < deadline {
        match mgmt.recv(400) {
            Ok(Some(ev)) => {
                if ev.opcode == MGMT_EV_USER_CONFIRM_REQUEST {
                    if let Some((m, _h, _v)) = bt::parse_user_confirm(&ev.data) {
                        if let Some(raw) = parse_mac(&m) {
                            let _ = mgmt.confirm(index, &raw, true);
                        }
                    }
                }
                if let Some((op, status)) = trigger_of(&ev) {
                    if op == MGMT_OP_PAIR_DEVICE {
                        if status == 0 {
                            return Ok(());
                        }
                        return Err(format!("pair status=0x{status:02x}"));
                    }
                }
                if ev.opcode == MGMT_EV_AUTH_FAILED {
                    return Err("authentication failed".into());
                }
            }
            Ok(None) => {}
            Err(e) => return Err(e.to_string()),
        }
    }
    Err("pair timeout".into())
}

fn cmd_pair(mac: &str) -> i32 {
    let Some(mac) = normalize_mac(mac) else {
        eprintln!("bluetoothctl: invalid MAC");
        return 2;
    };
    let raw = parse_mac(&mac).unwrap();
    let (mgmt, index) = match open_mgmt() {
        Ok(x) => x,
        Err(e) => {
            eprintln!("bluetoothctl: {e}");
            return 1;
        }
    };
    if let Err(e) = ensure_powered(&mgmt, index) {
        eprintln!("bluetoothctl: power on: {e}");
        return 1;
    }
    match pair_flow(&mgmt, index, &raw, Duration::from_secs(30)) {
        Ok(()) => {
            let mut map = load_cache();
            let d = map.entry(mac.clone()).or_insert_with(|| Dev {
                mac: mac.clone(),
                name: mac.clone(),
                connected: false,
                trusted: false,
            });
            d.trusted = true;
            d.name = if d.name.is_empty() {
                mac.clone()
            } else {
                d.name.clone()
            };
            save_cache(&map);
            println!("Pairing successful");
            0
        }
        Err(e) => {
            eprintln!("bluetoothctl: pair {mac}: {e}");
            1
        }
    }
}

fn cmd_connect(mac: &str) -> i32 {
    let Some(mac) = normalize_mac(mac) else {
        eprintln!("bluetoothctl: invalid MAC");
        return 2;
    };
    let raw = parse_mac(&mac).unwrap();
    let (mgmt, index) = match open_mgmt() {
        Ok(x) => x,
        Err(e) => {
            eprintln!("bluetoothctl: {e}");
            return 1;
        }
    };
    if let Err(e) = ensure_powered(&mgmt, index) {
        eprintln!("bluetoothctl: power on: {e}");
        return 1;
    }
    // Connecting an L2CAP PSM (SDP) also establishes the ACL link and
    // triggers pairing when the device is not bonded yet.
    if l2cap_connect(&raw, 0x0001, Duration::from_secs(12)).is_err() {
        match pair_flow(&mgmt, index, &raw, Duration::from_secs(20)) {
            Ok(()) => {}
            Err(e) => {
                eprintln!("bluetoothctl: pair {mac}: {e}");
                return 1;
            }
        }
        // Give the link a short moment, then connect a service PSM.
        if let Err(e) = l2cap_connect(&raw, 0x0001, Duration::from_secs(12)) {
            eprintln!("bluetoothctl: connect {mac}: {e}");
            return 1;
        }
    }
    let mut map = load_cache();
    let d = map.entry(mac.clone()).or_insert_with(|| Dev {
        mac: mac.clone(),
        name: mac.clone(),
        connected: false,
        trusted: true,
    });
    d.connected = true;
    save_cache(&map);
    println!("Connection successful");
    0
}

fn cmd_disconnect(mac: &str) -> i32 {
    let Some(mac) = normalize_mac(mac) else {
        eprintln!("bluetoothctl: invalid MAC");
        return 2;
    };
    let raw = parse_mac(&mac).unwrap();
    let (mgmt, index) = match open_mgmt() {
        Ok(x) => x,
        Err(e) => {
            eprintln!("bluetoothctl: {e}");
            return 1;
        }
    };
    let _ = mgmt.disconnect(index, &raw);
    let mut map = load_cache();
    if let Some(d) = map.get_mut(&mac) {
        d.connected = false;
        save_cache(&map);
    }
    println!("Successful disconnected");
    0
}

fn cmd_filter() -> i32 {
    // `devices Paired` / `devices Connected` / `devices Trusted` filters.
    let map = load_cache();
    for d in map.values() {
        if d.connected {
            println!("Device {} {} Connected", d.mac, d.name);
        } else {
            println!("Device {} {}", d.mac, d.name);
        }
    }
    0
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!(
            "bluetoothctl {} (Nova Native MGMT)",
            env!("CARGO_PKG_VERSION")
        );
        return;
    }
    let mut timeout = 8u64;
    let mut rest: Vec<String> = Vec::new();
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--timeout" | "-t" => {
                i += 1;
                if let Some(v) = args.get(i) {
                    timeout = v.parse().unwrap_or(timeout);
                }
            }
            a if a.starts_with("--timeout=") => {
                timeout = a[10..].parse().unwrap_or(timeout);
            }
            other => rest.push(other.to_string()),
        }
        i += 1;
    }
    let cmd = rest.first().map(String::as_str).unwrap_or("show");
    let code = match cmd {
        "show" => cmd_show(),
        "list" => cmd_show(),
        "devices" => cmd_devices(),
        "paired-devices" => cmd_filter(),
        "scan" => {
            if rest.get(1).map(String::as_str) == Some("off") {
                0
            } else {
                scan(timeout)
            }
        }
        "connect" => match rest.get(1) {
            Some(mac) => cmd_connect(mac),
            None => {
                eprintln!("usage: bluetoothctl connect <MAC>");
                2
            }
        },
        "pair" => match rest.get(1) {
            Some(mac) => cmd_pair(mac),
            None => {
                eprintln!("usage: bluetoothctl pair <MAC>");
                2
            }
        },
        "disconnect" => match rest.get(1) {
            Some(mac) => cmd_disconnect(mac),
            None => {
                eprintln!("usage: bluetoothctl disconnect <MAC>");
                2
            }
        },
        "info" => match rest.get(1) {
            Some(mac) => cmd_info(mac),
            None => 2,
        },
        "power" => {
            let on = rest.get(1).map(String::as_str) == Some("on");
            match open_mgmt() {
                Ok((mgmt, index)) => match mgmt.set_powered(index, on) {
                    Ok(info) => {
                        println!(
                            "Changing power {} succeeded",
                            if info.current_settings & MGMT_SETTING_POWERED != 0 {
                                "on"
                            } else {
                                "off"
                            }
                        );
                        0
                    }
                    Err(e) => {
                        eprintln!("bluetoothctl: power: {e}");
                        1
                    }
                },
                Err(e) => {
                    eprintln!("bluetoothctl: {e}");
                    1
                }
            }
        }
        "trust" => {
            if let Some(mac) = rest.get(1).and_then(|m| normalize_mac(m)) {
                let mut map = load_cache();
                let d = map.entry(mac.clone()).or_insert_with(|| Dev {
                    mac: mac.clone(),
                    name: mac.clone(),
                    connected: false,
                    trusted: false,
                });
                d.trusted = true;
                save_cache(&map);
                println!("Changing {mac} trust succeeded");
                0
            } else {
                2
            }
        }
        "remove" => {
            let Some(mac) = rest.get(1).and_then(|m| normalize_mac(m)) else {
                std::process::exit(2);
            };
            let raw = parse_mac(&mac).unwrap();
            if let Ok((mgmt, index)) = open_mgmt() {
                let _ = mgmt.unpair_device(index, &raw);
            }
            let mut map = load_cache();
            map.remove(&mac);
            save_cache(&map);
            0
        }
        "agent" | "default-agent" => 0,
        other => {
            eprintln!("bluetoothctl: unknown command {other}");
            2
        }
    };
    std::process::exit(code);
}
