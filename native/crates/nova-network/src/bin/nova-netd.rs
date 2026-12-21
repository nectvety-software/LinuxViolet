//! `nova-netd` - brings up the USB network link and serves DHCP.
//!
//!   nova-netd [--iface IFACE] [--address 192.168.42.1/24] [--serve]
//!
//! Without `--serve` it only configures the link and exits (useful for tests
//! and the console). With `--serve` it runs the DHCP server forever; the
//! SSH daemon is a separate service.

use std::time::Duration;

use nova_network::dhcp::{DhcpServer, LeasePool};
use nova_network::{add_ipv4, set_link, usb_interface};

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mut iface: Option<String> = None;
    let mut address = "192.168.42.1".to_string();
    let mut prefix = 24u8;
    let mut serve = false;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--version" | "-V" => {
                println!("nova-netd {}", env!("CARGO_PKG_VERSION"));
                return;
            }
            "--iface" => {
                i += 1;
                iface = args.get(i).cloned();
            }
            "--address" => {
                i += 1;
                if let Some(a) = args.get(i) {
                    if let Some((ip, p)) = a.split_once('/') {
                        address = ip.to_string();
                        prefix = p.parse().unwrap_or(24);
                    } else {
                        address = a.clone();
                    }
                }
            }
            "--serve" => serve = true,
            other => {
                eprintln!("nova-netd: unknown argument {other}");
                std::process::exit(2);
            }
        }
        i += 1;
    }

    // Local services (qdsp6/llama-server/IME/numeric getaddrinfo) need
    // loopback up before any USB interface exists.
    let _ = set_link("lo", true);
    let _ = add_ipv4("lo", "127.0.0.1", 8);

    let iface = match iface {
        Some(n) => n,
        None => loop {
            match usb_interface() {
                Ok(Some(n)) => break n,
                Ok(None) if serve => {
                    // MTP/charge modes have no RNDIS interface; keep waiting
                    // so switching back to tether needs no service restart.
                    std::thread::sleep(Duration::from_millis(500));
                }
                Ok(None) => {
                    eprintln!("nova-netd: no USB network interface");
                    std::process::exit(1);
                }
                Err(e) if serve => {
                    eprintln!("nova-netd: {e}");
                    std::thread::sleep(Duration::from_millis(500));
                }
                Err(e) => {
                    eprintln!("nova-netd: {e}");
                    std::process::exit(1);
                }
            }
        },
    };
    if let Err(e) = set_link(&iface, true) {
        eprintln!("nova-netd: link up {iface}: {e}");
    }
    match add_ipv4(&iface, &address, prefix) {
        Ok(()) => println!("nova-netd: {iface} {address}/{prefix}"),
        Err(e) if e.raw_os_error() == Some(libc::EEXIST) => {
            println!("nova-netd: {iface} {address}/{prefix} already set")
        }
        Err(e) => eprintln!("nova-netd: address {iface}: {e}"),
    }
    let _ = std::fs::create_dir_all("/etc");
    let _ = nova_network::write_resolv_conf_to("/etc/resolv.conf", &["1.1.1.1"]);

    if !serve {
        return;
    }
    let server = match DhcpServer::bind_on(&iface) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("nova-netd: dhcp bind: {e}");
            std::process::exit(1);
        }
    };
    // Screen-off/deep-sleep unbinds the UDC and `usb-mode boot` recreates the
    // whole gadget on resume, which destroys and recreates rndis0 (losing its
    // IPv4 address). Keep re-applying link + address whenever an interface is
    // present so USB networking/SSH comes back after resume or mode changes.
    {
        let address = address.clone();
        std::thread::spawn(move || {
            let mut last_iface: Option<String> = None;
            loop {
                match usb_interface() {
                    Ok(Some(n)) => {
                        let _ = set_link(&n, true);
                        match add_ipv4(&n, &address, prefix) {
                            Ok(()) => {
                                if last_iface.as_deref() != Some(n.as_str()) {
                                    println!("nova-netd: {n} {address}/{prefix}");
                                }
                                last_iface = Some(n);
                            }
                            Err(e) if e.raw_os_error() == Some(libc::EEXIST) => {
                                last_iface = Some(n);
                            }
                            Err(e) => {
                                if last_iface.as_deref() != Some(n.as_str()) {
                                    eprintln!("nova-netd: address {n}: {e}");
                                }
                                last_iface = Some(n);
                            }
                        }
                    }
                    Ok(None) => last_iface = None,
                    Err(_) => {}
                }
                let _ = set_link("lo", true);
                let _ = add_ipv4("lo", "127.0.0.1", 8);
                std::thread::sleep(Duration::from_millis(500));
            }
        });
    }
    let pool = LeasePool::new();
    println!("nova-netd: serving DHCP on 192.168.42.0/24");
    loop {
        match server.serve_once(&pool) {
            Ok(Some(ip)) => println!("nova-netd: leased {ip}"),
            Ok(None) => {}
            Err(e) => {
                eprintln!("nova-netd: dhcp: {e}");
                std::thread::sleep(Duration::from_millis(200));
            }
        }
    }
}
