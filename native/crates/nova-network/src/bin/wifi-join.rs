//! `wifi-join` - join a Wi-Fi network and obtain a DHCP lease.
//!
//! Rust replacement for the Alpine shell script of the same name. The shell
//! calls `wifi-join <ssid> <password|->` and reads `WIFI-OK` / `WIFI-FAIL`.
//! It talks to wpa_supplicant's control socket directly (no wpa_cli/sed) and
//! uses the in-tree DHCP client.

use std::net::Ipv4Addr;
use std::time::{Duration, Instant};

use nova_network::dhcp::DhcpClient;
use nova_network::sntp;
use nova_network::wpa::WpaCtrl;
use nova_network::{add_ipv4, set_default_route, set_link, write_resolv_conf_to};

fn prefix(mask: Ipv4Addr) -> u8 {
    u32::from(mask).count_ones() as u8
}

fn join(ssid: &str, pass: &str) -> Result<(), String> {
    let _ = set_link("wlan0", true);
    let mut ctrl = WpaCtrl::open_default("wlan0").map_err(|e| format!("ctrl: {e}"))?;
    // Network currently in use, so a failed attempt can restore it below.
    let prev_id = ctrl
        .status()
        .ok()
        .and_then(|s| s.get("id").and_then(|v| v.parse::<u32>().ok()));
    // The UI calls `wifi-join <saved ssid> -` for saved networks: reuse the
    // stored credentials instead of adding an open (key_mgmt NONE) duplicate,
    // which can never associate with a secured AP.
    let existing = ctrl.find_network(ssid).ok().flatten();
    let mut added = false;
    let id = if let Some(net) = existing {
        if pass != "-" && !pass.is_empty() {
            let _ = ctrl.set_network_raw(net.id, "key_mgmt", "WPA-PSK");
            ctrl.set_network(net.id, "psk", pass)
                .map_err(|e| e.to_string())?;
        }
        net.id
    } else {
        let id = ctrl.add_network().map_err(|e| e.to_string())?;
        added = true;
        ctrl.set_network(id, "ssid", ssid)
            .map_err(|e| e.to_string())?;
        if pass == "-" || pass.is_empty() {
            let _ = ctrl.set_network_raw(id, "key_mgmt", "NONE");
        } else {
            let _ = ctrl.set_network_raw(id, "key_mgmt", "WPA-PSK");
            ctrl.set_network(id, "psk", pass)
                .map_err(|e| e.to_string())?;
        }
        id
    };
    ctrl.select_network(id).map_err(|e| e.to_string())?;

    let deadline = Instant::now() + Duration::from_secs(30);
    let mut state = String::new();
    while Instant::now() < deadline {
        state = ctrl
            .status()
            .unwrap_or_default()
            .get("wpa_state")
            .cloned()
            .unwrap_or_default();
        if state == "COMPLETED" {
            break;
        }
        std::thread::sleep(Duration::from_millis(500));
    }
    if state != "COMPLETED" {
        if added {
            let _ = ctrl.remove_network(id);
        }
        // SELECT_NETWORK disables every other profile. Restore the previous
        // link when there was one, then re-enable all profiles so one failed
        // saved-network attempt cannot make every saved AP stay disabled.
        if let Some(prev) = prev_id.filter(|p| *p != id) {
            let _ = ctrl.select_network(prev);
        }
        let _ = ctrl.enable_all_networks();
        let _ = ctrl.reconnect();
        let _ = ctrl.save_config();
        return Err(format!("state={state}"));
    }
    // Keep the selected AP connected while preserving the other saved
    // profiles as eligible fallback networks for the next disconnect/boot.
    let _ = ctrl.enable_all_networks();
    let _ = ctrl.save_config();

    let lease = DhcpClient::bind("wlan0")
        .and_then(|c| c.run())
        .map_err(|e| format!("dhcp: {e}"))?;
    let _ = add_ipv4("wlan0", &lease.ip.to_string(), prefix(lease.mask));
    if let Some(router) = lease.router {
        if let Err(e) = set_default_route("wlan0", &router.to_string()) {
            eprintln!("wifi-join: default route via {router}: {e}");
        }
    } else {
        eprintln!("wifi-join: DHCP lease has no router option");
    }
    let dns: Vec<String> = lease.dns.iter().map(|d| d.to_string()).collect();
    let refs: Vec<&str> = dns.iter().map(String::as_str).collect();
    let _ = write_resolv_conf_to(
        "/etc/resolv.conf",
        if refs.is_empty() { &["1.1.1.1"] } else { &refs },
    );
    // The RTC starts at 1970: without a real clock HTTPS fails certificate
    // validation ("certificate is not yet valid"). Best effort, non-fatal.
    match sntp::sync_auto() {
        Ok(Some((t, via))) => eprintln!("wifi-join: time {}", sntp::describe(t, &via)),
        Ok(None) => {}
        Err(e) => eprintln!("wifi-join: time sync: {e}"),
    }
    eprintln!("wifi-join: {} via {:?}", lease.ip, lease.router);
    Ok(())
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("wifi-join {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    let ssid = args.first().cloned().unwrap_or_default();
    let pass = args.get(1).cloned().unwrap_or_else(|| "-".into());
    if ssid.is_empty() {
        println!("WIFI-FAIL ssid");
        std::process::exit(1);
    }
    match join(&ssid, &pass) {
        Ok(()) => println!("WIFI-OK"),
        Err(e) => {
            println!("WIFI-FAIL {e}");
            std::process::exit(1);
        }
    }
}
