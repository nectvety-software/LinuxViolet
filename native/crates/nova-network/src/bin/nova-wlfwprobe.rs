//! `nova-wlfwprobe` - Rust QMI WLFW client for WCN3990 (QRTR svc 69).
//!
//! Same diagnostics as the legacy `wlfwprobe` helper:
//!   nova-wlfwprobe <node> <port> <none|cap|hostcap|bdf> <wait_s> [file] [cid]

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-wlfwprobe {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if let Err(e) = nova_network::qrtr::wlfwprobe_cli(&args) {
        eprintln!("nova-wlfwprobe: {e}");
        std::process::exit(1);
    }
}
