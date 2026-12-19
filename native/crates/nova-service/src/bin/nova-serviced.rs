//! `nova-serviced` - service manager daemon (phase B scaffold).

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-serviced {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    eprintln!("nova-serviced {} (phase B scaffold)", env!("CARGO_PKG_VERSION"));
    eprintln!("service supervision loop is not implemented yet");
}
