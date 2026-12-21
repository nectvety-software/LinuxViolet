//! `wpa_cli` - Rust replacement for the wpa_supplicant control CLI used by
//! the Nova shell Wi-Fi page.
//!
//! Supports the command subset the shell calls (`status`, `scan`,
//! `scan_results`, `list_networks`, `remove_network`, `save_config`,
//! `disconnect`, ...) by speaking the wpa_supplicant control socket directly
//! (nova_network::wpa::WpaCtrl). The raw `STATUS` / `SCAN_RESULTS` /
//! `LIST_NETWORKS` replies already match wpa_cli's tab-separated output, so
//! no wpa_cli C binary is needed on the native image.

use nova_network::wpa::WpaCtrl;

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("wpa_cli {} (Nova Native)", env!("CARGO_PKG_VERSION"));
        return;
    }
    let mut iface = "wlan0".to_string();
    let mut cmd: Vec<String> = Vec::new();
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "-i" => {
                i += 1;
                if let Some(v) = args.get(i) {
                    iface = v.clone();
                }
            }
            "-p" => {
                i += 1;
            }
            other => cmd.push(other.to_string()),
        }
        i += 1;
    }
    if cmd.is_empty() {
        eprintln!("usage: wpa_cli [-i iface] <command> [args...]");
        std::process::exit(2);
    }
    let mut ctrl = match WpaCtrl::open_default(&iface) {
        Ok(c) => c,
        Err(e) => {
            eprintln!("wpa_cli: control socket {iface}: {e}");
            std::process::exit(1);
        }
    };
    // The shell calls commands in lowercase (`status`, `scan_results`, ...),
    // but wpa_supplicant's control interface compares command names with
    // os_strcmp against uppercase literals ("STATUS", "SCAN_RESULTS", ...).
    // Upstream wpa_cli dispatches through an uppercase command table; mirror
    // that by uppercasing only the command word and keeping arguments as-is.
    let mut line = cmd.join(" ");
    if let Some((first, rest)) = line.split_once(char::is_whitespace) {
        line = format!("{} {}", first.to_ascii_uppercase(), rest);
    } else {
        line.make_ascii_uppercase();
    }
    match ctrl.request_ok(&line) {
        Ok((ok, reply)) => {
            if !reply.is_empty() {
                print!("{reply}");
                if !reply.ends_with('\n') {
                    println!();
                }
            }
            if !ok {
                println!("FAIL");
                std::process::exit(1);
            }
            // Commands which return an informational text already printed it;
            // command-only requests print OK like the upstream client.
            let informational = matches!(
                cmd[0].as_str(),
                "status" | "scan_results" | "list_networks" | "get_network" | "ping"
            );
            if reply.is_empty() && !informational {
                println!("OK");
            }
        }
        Err(e) => {
            eprintln!("wpa_cli: {e}");
            std::process::exit(1);
        }
    }
}
