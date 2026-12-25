//! `nova-bt` - minimal Bluetooth control through the kernel MGMT API.
//!
//!   nova-bt info
//!   nova-bt power on|off
//!   nova-bt scan [seconds]
//!
//! No BlueZ daemon: the kernel Bluetooth stack owns the controller and this
//! tool speaks the management protocol directly.

use std::time::{Duration, Instant};

use nova_device::bt::{
    parse_device_found, parse_mac, parse_user_confirm, Mgmt, MGMT_EV_DEVICE_FOUND,
    MGMT_EV_USER_CONFIRM_REQUEST, MGMT_SETTING_POWERED,
};

fn usage() -> &'static str {
    "nova-bt 0.1.0\n\
     usage: nova-bt info | power on|off | scan [seconds]\n"
}

fn run(args: &[String]) -> Result<(), String> {
    let mgmt = Mgmt::open().map_err(|e| format!("mgmt socket: {e}"))?;
    let indexes = mgmt.index_list().map_err(|e| e.to_string())?;
    let index = *indexes.first().ok_or("no Bluetooth controller")?;
    match args.first().map(String::as_str) {
        Some("info") => {
            let mut i = mgmt.info(index).map_err(|e| e.to_string())?;
            if i.current_settings & MGMT_SETTING_POWERED == 0 {
                i = mgmt.set_powered(index, true).map_err(|e| e.to_string())?;
            }
            println!("index={index}");
            println!("address={}", i.address);
            println!("version={}", i.version);
            println!("manufacturer={}", i.manufacturer);
            println!("supported=0x{:08x}", i.supported_settings);
            println!("current=0x{:08x}", i.current_settings);
            println!("powered={}", i.current_settings & MGMT_SETTING_POWERED != 0);
        }
        Some("power") => {
            let on = match args.get(1).map(String::as_str) {
                Some("on") => true,
                Some("off") => false,
                _ => return Err("usage: nova-bt power on|off".into()),
            };
            let i = mgmt.set_powered(index, on).map_err(|e| e.to_string())?;
            println!("powered={}", i.current_settings & MGMT_SETTING_POWERED != 0);
        }
        Some("scan") => {
            let secs: u64 = args.get(1).and_then(|s| s.parse().ok()).unwrap_or(8);
            let info = mgmt.info(index).map_err(|e| e.to_string())?;
            if info.current_settings & MGMT_SETTING_POWERED == 0 {
                mgmt.set_powered(index, true).map_err(|e| e.to_string())?;
            }
            mgmt.start_discovery(index).map_err(|e| e.to_string())?;
            println!("scanning {secs}s...");
            let deadline = Instant::now() + Duration::from_secs(secs);
            while Instant::now() < deadline {
                match mgmt.recv(500).map_err(|e| e.to_string())? {
                    Some(ev) if ev.opcode == MGMT_EV_DEVICE_FOUND => {
                        if let Some(d) = parse_device_found(&ev.data) {
                            println!(
                                "{} rssi={} type={} flags=0x{:x}",
                                d.address, d.rssi, d.address_type, d.flags
                            );
                        }
                    }
                    Some(ev) if ev.opcode == MGMT_EV_USER_CONFIRM_REQUEST => {
                        if let Some((addr, _hint, value)) = parse_user_confirm(&ev.data) {
                            println!("pairing confirm {addr} value={value} -> yes");
                            if let Some(raw) = parse_mac(&addr) {
                                let _ = mgmt.confirm(index, &raw, true);
                            }
                        }
                    }
                    _ => {}
                }
            }
            let _ = mgmt.stop_discovery(index);
        }
        _ => print!("{}", usage()),
    }
    Ok(())
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-bt {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if let Err(e) = run(&args) {
        eprintln!("nova-bt: {e}");
        std::process::exit(1);
    }
}
