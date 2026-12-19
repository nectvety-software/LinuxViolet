//! `nova-service-cli` - validate service files and talk to nova-serviced.

use nova_service::ServiceSpec;

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-service-cli {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    match args.first().map(String::as_str) {
        Some("check") => {
            let Some(path) = args.get(1) else {
                eprintln!("usage: nova-service-cli check <service.toml>");
                std::process::exit(2);
            };
            match ServiceSpec::load(path) {
                Ok(s) => println!(
                    "ok: {} exec={} restart={} timeout={}ms",
                    s.name,
                    s.exec,
                    s.restart.as_str(),
                    s.timeout_ms
                ),
                Err(e) => {
                    eprintln!("error: {e}");
                    std::process::exit(1);
                }
            }
        }
        _ => {
            println!("nova-service-cli {}", env!("CARGO_PKG_VERSION"));
            println!("usage: nova-service-cli check <service.toml>");
        }
    }
}
