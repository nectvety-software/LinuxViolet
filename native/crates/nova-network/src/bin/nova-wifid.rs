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
use nova_network::sntp;
use nova_network::{add_ipv4, set_default_route, set_link, write_resolv_conf_to};

fn wlfw_port() -> Option<u32> {
    for path in ["/tmp/qrtr-ns.log", "/opt/state/services/qrtr-ns.log"] {
        let Ok(text) = std::fs::read_to_string(path) else {
            continue;
        };
        // Service logs are appended across boots on /opt. Only trust server
        // announcements after the latest `qrtr-ns up on ...` startup marker,
        // otherwise a previous boot's WLFW port is reused before the modem is
        // PIL-booted and the first QRTR send fails with ECONNRESET.
        let lines: Vec<&str> = text.lines().collect();
        let start = lines
            .iter()
            .rposition(|l| l.starts_with("qrtr-ns up on"))
            .map(|i| i + 1)
            .unwrap_or(0);
        let mut found = None;
        for line in &lines[start..] {
            if line.starts_with("node 0 said bye") {
                found = None;
                continue;
            }
            if let Some(rest) = line.strip_prefix("server svc=69 inst=1 node=0 port=") {
                if let Some(p) = rest.split_whitespace().next().and_then(|v| v.parse().ok()) {
                    found = Some(p);
                }
            }
        }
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

fn sanitize_supplicant_config(path: &str) -> bool {
    let Ok(text) = std::fs::read_to_string(path) else {
        return false;
    };
    let mut out = String::with_capacity(text.len());
    let mut in_network = 0i32;
    let mut removed = 0usize;
    for line in text.lines() {
        let trimmed = line.trim();
        if trimmed.starts_with("network") && trimmed.contains('{') {
            in_network += 1;
        }
        let bad =
            in_network == 0 && (trimmed.starts_with("dik=") || trimmed.starts_with("dik_cipher="));
        if bad {
            removed += 1;
        } else {
            out.push_str(line);
            out.push('\n');
        }
        if trimmed.contains('}') && in_network > 0 {
            in_network -= 1;
        }
    }
    if removed == 0 {
        return false;
    }
    let _ = std::fs::write(format!("{path}.bak"), &text);
    if let Err(e) = std::fs::write(path, out) {
        eprintln!("nova-wifid: sanitize {path}: {e}");
        return false;
    }
    println!("nova-wifid: removed {removed} invalid global line(s) from {path}");
    true
}

fn supplicant_config() -> &'static str {
    let dst = "/opt/wifi/wpa_supplicant.conf";
    if !Path::new(dst).exists() && Path::new("/opt").is_dir() {
        // Like the legacy wifi-up.sh: keep the writable supplicant config on
        // userdata so SAVE_CONFIG from the UI survives reboots. The initramfs
        // /etc copy is only the template.
        let _ = std::fs::create_dir_all("/opt/wifi");
        if let Ok(data) = std::fs::read("/etc/wpa_supplicant.conf") {
            let _ = std::fs::write(dst, data);
        }
    }
    if Path::new(dst).exists() {
        // Old userdata configs carry vendor keys (e.g. dik_cipher/dik) that
        // wpa_supplicant 2.11 rejects as unknown global fields. Strip them so
        // the saved network blocks load and the supplicant can start.
        let _ = sanitize_supplicant_config(dst);
        dst
    } else {
        "/etc/wpa_supplicant.conf"
    }
}

/// A previous `wifi-join` may have persisted `[DISABLED]` on saved networks
/// after `SELECT_NETWORK`. Clear that state at every daemon start so the
/// supplicant can reconnect to any saved AP without user intervention.
fn enable_saved_networks() {
    let deadline = Instant::now() + Duration::from_secs(10);
    loop {
        match nova_network::wpa::WpaCtrl::open_default("wlan0") {
            Ok(mut ctrl) => {
                match ctrl.enable_all_networks() {
                    Ok(()) => {
                        let _ = ctrl.reconnect();
                        let _ = ctrl.save_config();
                        println!("nova-wifid: enabled saved Wi-Fi networks and requested reconnect");
                    }
                    Err(e) => eprintln!("nova-wifid: enable saved networks: {e}"),
                }
                return;
            }
            Err(e) if Instant::now() >= deadline => {
                eprintln!("nova-wifid: supplicant control socket not ready: {e}");
                return;
            }
            Err(_) => std::thread::sleep(Duration::from_millis(250)),
        }
    }
}

fn main() {
    // Give qrtr-ns/rmtfs/tqftpserv/pd-mapper a moment to start before PIL
    // reads the modem image (legacy wifi-up.sh slept 1 s here as well).
    std::thread::sleep(Duration::from_secs(1));
    // Keeping this fd open keeps the modem PIL image alive (old init did the
    // same with a background sleep). /dev/subsys_modem can appear slightly
    // after devtmpfs; wait up to 30 s like the legacy wifi-up.sh.
    let mut modem_file = None;
    for attempt in 0..30 {
        match std::fs::File::open("/dev/subsys_modem") {
            Ok(f) => {
                modem_file = Some(f);
                break;
            }
            Err(e) if attempt == 0 || attempt == 29 => {
                eprintln!("nova-wifid: open /dev/subsys_modem: {e}");
            }
            Err(_) => {}
        }
        std::thread::sleep(Duration::from_secs(1));
    }
    let _modem = modem_file;

    // Wait for WLFW and upload BDF/cal. Keep the process (and the
    // /dev/subsys_modem fd) alive on errors: exiting closes the PIL hold and
    // makes the modem subsystem drop off QRTR ("node 0 said bye") and reboot
    // in a loop, so no attempt can ever complete.
    let mut attempts = 0u32;
    loop {
        let Some(p) = wlfw_port() else {
            if attempts == 0 {
                eprintln!("nova-wifid: waiting for WLFW service (svc 69)...");
            }
            attempts = attempts.wrapping_add(1);
            std::thread::sleep(Duration::from_secs(1));
            continue;
        };
        println!("nova-wifid: wlfw port Some({p})");
        match nova_network::qrtr::wlfw_download_bdf(
            0,
            p,
            "/modem/image/bdwlan.bin",
            15,
            0x4e4f_5641,
        ) {
            Ok(ready) => {
                println!("nova-wifid: wlfw done ready={ready}");
                break;
            }
            Err(e) => {
                eprintln!("nova-wifid: wlfw error: {e}; retrying");
                std::thread::sleep(Duration::from_secs(2));
            }
        }
    }
    // Trigger qcacld and wait for wlan0. Retry in place like the legacy
    // wifi-up.sh; never drop the modem fd while the interface comes up.
    let mut wlan_tries = 0u32;
    while !Path::new("/sys/class/net/wlan0").exists() {
        if let Err(e) = std::fs::write("/dev/wlan", "ON\n") {
            eprintln!("nova-wifid: /dev/wlan: {e}");
        }
        if wait_path("/sys/class/net/wlan0", 25) {
            break;
        }
        wlan_tries += 1;
        eprintln!("nova-wifid: wlan0 missing, retry /dev/wlan ON #{wlan_tries}");
        std::thread::sleep(Duration::from_secs(1));
    }
    let _ = set_link("wlan0", true);

    let config = supplicant_config();
    let mut wpa: Option<Child> = None;
    loop {
        if !Path::new("/sys/class/net/wlan0").exists() {
            if let Some(mut c) = wpa.take() {
                let _ = c.kill();
                let _ = c.wait();
            }
            eprintln!("nova-wifid: wlan0 disappeared; waiting");
            std::thread::sleep(Duration::from_secs(2));
            continue;
        }
        if wpa.is_none() {
            println!("nova-wifid: wpa_supplicant -c {config}");
            wpa = Command::new("/usr/bin/wpa_supplicant")
                .args(["-D", "nl80211", "-i", "wlan0", "-c", config])
                .spawn()
                .ok();
            if wpa.is_none() {
                eprintln!("nova-wifid: cannot start wpa_supplicant");
                std::thread::sleep(Duration::from_secs(2));
                continue;
            }
            enable_saved_networks();
        }
        if carrier_up() {
            break;
        }
        if let Some(child) = wpa.as_mut() {
            if let Ok(Some(status)) = child.try_wait() {
                eprintln!("nova-wifid: wpa_supplicant exited: {status}");
                wpa = None;
                std::thread::sleep(Duration::from_millis(500));
                continue;
            }
        }
        std::thread::sleep(Duration::from_millis(500));
    }

    loop {
        match DhcpClient::bind("wlan0").and_then(|c| c.run()) {
            Ok(lease) => {
                println!("nova-wifid: lease {lease:?}");
                let _ = add_ipv4("wlan0", &lease.ip.to_string(), prefix_from_mask(lease.mask));
                if let Some(router) = lease.router {
                    if let Err(e) = set_default_route("wlan0", &router.to_string()) {
                        eprintln!("nova-wifid: default route via {router}: {e}");
                    }
                } else {
                    eprintln!("nova-wifid: DHCP lease has no router option");
                }
                let dns: Vec<String> = lease.dns.iter().map(|d| d.to_string()).collect();
                let refs: Vec<&str> = dns.iter().map(String::as_str).collect();
                let _ = write_resolv_conf_to(
                    "/etc/resolv.conf",
                    if refs.is_empty() { &["1.1.1.1"] } else { &refs },
                );
                // RTC starts at 1970 on every boot: sync the wall clock from
                // SNTP now that DHCP/DNS work, otherwise HTTPS fails with
                // "certificate is not yet valid".
                match sntp::sync_auto() {
                    Ok(Some((t, via))) => println!(
                        "nova-wifid: time {}",
                        sntp::describe(t, &via)
                    ),
                    Ok(None) => println!("nova-wifid: automatic time disabled"),
                    Err(e) => eprintln!("nova-wifid: time sync: {e}"),
                }
                break;
            }
            Err(e) => {
                eprintln!("nova-wifid: dhcp: {e}, retrying");
                std::thread::sleep(Duration::from_secs(5));
            }
        }
    }

    // Stay as the supervisor of the supplicant; respawn it in place if it
    // exits so the modem PIL hold and wlan0 firmware stay alive.
    let mut last_sync = Instant::now();
    loop {
        if last_sync.elapsed() >= Duration::from_secs(6 * 3600) {
            match sntp::sync_auto() {
                Ok(Some((t, via))) => println!("nova-wifid: time {}", sntp::describe(t, &via)),
                Ok(None) => {}
                Err(e) => eprintln!("nova-wifid: time sync: {e}"),
            }
            last_sync = Instant::now();
        }
        if let Some(child) = wpa.as_mut() {
            if let Ok(Some(status)) = child.try_wait() {
                eprintln!("nova-wifid: wpa_supplicant exited: {status}; respawning");
                wpa = None;
                std::thread::sleep(Duration::from_secs(1));
                if let Ok(child) = Command::new("/usr/bin/wpa_supplicant")
                    .args(["-D", "nl80211", "-i", "wlan0", "-c", config])
                    .spawn()
                {
                    wpa = Some(child);
                    enable_saved_networks();
                }
            }
        }
        if !Path::new("/sys/class/net/wlan0").exists() {
            eprintln!("nova-wifid: wlan0 disappeared");
            std::process::exit(1);
        }
        std::thread::sleep(Duration::from_secs(5));
    }
}
