//! `usb-mode` - choose what the violet USB port exposes to a PC.
//!
//! Drop-in replacement for the legacy `/usr/bin/usb-mode` script, now a
//! native Rust helper calling `nova_device::usb`:
//!
//!   usb-mode charge    no data functions (UDC left unbound)
//!   usb-mode tether    RNDIS network + ACM console (default at boot)
//!   usb-mode debug     RNDIS + ACM, gated by /opt/state/usb_debug_trusted
//!   usb-mode mtp       MTP over FunctionFS, tree of /opt/storage
//!   usb-mode ptp       PTP variant of the same responder
//!   usb-mode boot      re-apply the saved /opt/state/usb_mode
//!
//! The shell's "Use USB for" sheet and launcher execute `sh /usr/bin/usb-mode
//! <mode>`; keeping the same CLI contract means the existing GUI needs no
//! changes.  MTP never exports a raw block device: mtp-responder walks
//! /opt/storage and answers PTP/MTP containers itself.

use std::time::Duration;

use nova_device::usb::{self, UsbMode};

fn usage() -> &'static str {
    "usb-mode 0.1.0 (Nova Native)\n\
     usage: usb-mode charge|mtp|ptp|debug|tether|boot\n"
}

fn restart_netd() {
    // The DHCP server is supervised by nova-serviced; terminating it makes
    // the service manager restart it against the new RNDIS interface.
    let Ok(rd) = std::fs::read_dir("/proc") else {
        return;
    };
    let mut pids = Vec::new();
    for e in rd.filter_map(Result::ok) {
        let name = e.file_name();
        let Some(pid) = name.to_str().and_then(|s| s.parse::<i32>().ok()) else {
            continue;
        };
        if pid == std::process::id() as i32 {
            continue;
        }
        if let Ok(comm) = std::fs::read_to_string(format!("/proc/{pid}/comm")) {
            if comm.trim() == "nova-netd" {
                pids.push(pid);
            }
        }
    }
    for pid in &pids {
        // SAFETY: pid was found by scanning /proc for nova-netd.
        unsafe {
            libc::kill(*pid, libc::SIGTERM);
        }
    }
    if !pids.is_empty() {
        std::thread::sleep(Duration::from_millis(50));
    }
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("usb-mode {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    let raw = match args.first().map(String::as_str) {
        Some("charge" | "mtp" | "ptp" | "debug" | "tether" | "boot") => args[0].as_str(),
        _ => {
            eprint!("{}", usage());
            std::process::exit(2);
        }
    };
    let (mode, at_boot) = if raw == "boot" {
        (usb::saved_mode(), true)
    } else {
        match UsbMode::parse(raw) {
            Some(m) => (m, false),
            None => {
                eprint!("{}", usage());
                std::process::exit(2);
            }
        }
    };
    // Legacy fast path: tether is already the boot default, so re-applying it
    // while the gadget is still bound (after resume) must not reset the link.
    if at_boot && mode == UsbMode::Tether && usb::gadget_bound() {
        eprintln!("usb-mode: tether already bound");
        return;
    }
    match usb::apply(mode, at_boot) {
        Ok(applied) => {
            if matches!(applied, UsbMode::Tether | UsbMode::Debug) {
                restart_netd();
            }
            eprintln!("usb-mode: {}", applied.as_str());
        }
        Err(e) => {
            eprintln!("usb-mode: {e}");
            std::process::exit(1);
        }
    }
}
