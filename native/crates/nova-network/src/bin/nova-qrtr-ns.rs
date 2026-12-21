//! `nova-qrtr-ns` - Rust QRTR name service for the native Wi-Fi stack.
//!
//! Replaces the legacy C `qrtr-ns` binary. Keeps the same log lines
//! (`server svc=69 inst=1 node=0 port=...`) consumed by `nova-wifid`.

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-qrtr-ns {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if let Err(e) = nova_network::qrtr::run_nameserver() {
        eprintln!("nova-qrtr-ns: {e}");
        std::process::exit(1);
    }
}
