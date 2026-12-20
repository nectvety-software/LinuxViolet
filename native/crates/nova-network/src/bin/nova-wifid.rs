//! `nova-wifid` - brings up the Qualcomm Wi-Fi link and runs the supplicant
//! plus DHCP client on wlan0.
//!
//! Sequence: hold the modem subsystem, wait for the WLFW QRTR service, run
//! wlfwprobe with the board data file, power on qcacld, wait for wlan0,
//! start wpa_supplicant (WEXT), wait for carrier, then DHCP. Everything is a
//! kernel interface or an upstream daemon built by this project; no Alpine
//! tooling is involved.

use std::path::Path;
use std::process::{Child, Command};
use std::time::{Duration, Instant};

use nova_network::dhcp::DhcpClient;
use nova_network::{add_ipv4, set_default_route, set_link, write_resolv_conf_to};

fn wlfw_port() -> Option<u32> {
    for path in ["/tmp/qrtr-ns.log", "/opt/state/services/qrtr-ns.log"] {
        let Ok(text) = std::fs::read_to_string(path) else {
            continue;
        };
        let found = text.lines().rev().find_map(|line| {
            let rest = line.strip_prefix("server svc=69 inst=1 node=0 port=")?;
            rest.split_whitespace().next()?.parse().ok()
        });
        if found.is_some() {
            return found;
        }
    }
    None
}

fn wait_path(path: &str, secs: u64) -> bool {
    let deadline = Instant::now() + Duration::from_secs(secs);
    while Instant::now() < deadline {
        if Path::new(path).exists() {
            return true;
        }
        std::thread::sleep(Duration::from_secs(1));
    }
    false
}

fn carrier_up() -> bool {
    std::fs::read_to_string("/sys/class/net/wlan0/operstate")
        .map(|s| s.trim() == "up")
        .unwrap_or(false)
}

fn prefix_from_mask(mask: std::net::Ipv4Addr) -> u8 {
    u32::from(mask).count_ones() as u8
}

fn supplicant_config() -> &'static str {
    if Path::new("/opt/wifi/wpa_supplicant.conf").exists() {
        "/opt/wifi/wpa_supplicant.conf"
    } else {
        "/etc/wpa_supplicant.conf"
    }
}

fn main() {
    // Keeping this fd open keeps the modem PIL image alive (old init did the
    // same with a background sleep).
    let _modem = std::fs::File::open("/dev/subsys_modem").ok();

    let mut port = None;
    let deadline = Instant::now() + Duration::from_secs(90);
    while Instant::now() < deadline {
        if let Some(p) = wlfw_port() {
            port = Some(p);
            break;
        }
        std::thread::sleep(Duration::from_secs(1));
    }
    println!("nova-wifid: wlfw port {port:?}");
    if let Some(p) = port {
        let _ = Command::new("/usr/bin/wlfwprobe")
            .args([
                "0",
                &p.to_string(),
                "bdf",
                "15",
                "/modem/image/bdwlan.bin",
                "0x4e4f5641",
            ])
            .status();
    }
    if let Err(e) = std::fs::write("/dev/wlan", "ON\n") {
        eprintln!("nova-wifid: /dev/wlan: {e}");
    }
    if !wait_path("/sys/class/net/wlan0", 90) {
        eprintln!("nova-wifid: wlan0 did not appear");
        std::process::exit(1);
    }
    let _ = set_link("wlan0", true);

    let config = supplicant_config();
    println!("nova-wifid: wpa_supplicant -c {config}");
    let mut wpa: Option<Child> = Command::new("/usr/bin/wpa_supplicant")
        .args(["-D", "wext", "-i", "wlan0", "-c", config])
        .spawn()
        .ok();
    if wpa.is_none() {
        eprintln!("nova-wifid: cannot start wpa_supplicant");
    }

    // Wait for association before asking for an address.
    let deadline = Instant::now() + Duration::from_secs(300);
    while Instant::now() < deadline {
        if carrier_up() {
            break;
        }
        if let Some(child) = wpa.as_mut() {
            if let Ok(Some(status)) = child.try_wait() {
                eprintln!("nova-wifid: wpa_supplicant exited: {status}");
                std::process::exit(1);
            }
        }
        std::thread::sleep(Duration::from_millis(500));
    }
    if !carrier_up() {
        eprintln!("nova-wifid: no carrier (join a network with wpa_cli)");
        std::process::exit(1);
    }

    loop {
        match DhcpClient::bind("wlan0").and_then(|c| c.run()) {
            Ok(lease) => {
                println!("nova-wifid: lease {lease:?}");
                let _ = add_ipv4("wlan0", &lease.ip.to_string(), prefix_from_mask(lease.mask));
                if let Some(router) = lease.router {
                    let _ = set_default_route("wlan0", &router.to_string());
                }
                let dns: Vec<String> = lease.dns.iter().map(|d| d.to_string()).collect();
                let refs: Vec<&str> = dns.iter().map(String::as_str).collect();
                let _ = write_resolv_conf_to(
                    "/etc/resolv.conf",
                    if refs.is_empty() { &["1.1.1.1"] } else { &refs },
                );
                break;
            }
            Err(e) => {
                eprintln!("nova-wifid: dhcp: {e}, retrying");
                std::thread::sleep(Duration::from_secs(5));
            }
        }
    }

    // Stay as the supervisor of the supplicant; if it dies, init restarts us.
    loop {
        if let Some(child) = wpa.as_mut() {
            if let Ok(Some(status)) = child.try_wait() {
                eprintln!("nova-wifid: wpa_supplicant exited: {status}");
                std::process::exit(1);
            }
        }
        if !Path::new("/sys/class/net/wlan0").exists() {
            eprintln!("nova-wifid: wlan0 disappeared");
            std::process::exit(1);
        }
        std::thread::sleep(Duration::from_secs(5));
    }
}
