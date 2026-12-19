//! `nova-init` - PID 1 supervisor for LinuxViolet.
//!
//! Phase B is a safe scaffold: it can print diagnostics (`--check`) but it
//! refuses to supervise unless explicitly allowed, and the supervision loop
//! is not implemented yet. Phase C adds mounts, service ordering, signal
//! handling, child reaping, shutdown/reboot and the recovery fallback.
//!
//! This binary never touches the running system: `--check` is read-only.

use nova_config::Config;
use nova_logging::{Level, Logger};

const CONFIG: &str = "/etc/nova/native.toml";

fn usage() -> &'static str {
    "nova-init 0.1.0 (phase B scaffold)\n\
     usage: nova-init [--check] [--version] [--allow-pid1]\n\
     \n\
     --check      print read-only environment diagnostics and exit\n\
     --allow-pid1 permit running as PID 1 (loop still not implemented)\n"
}

fn check() -> i32 {
    let logger = Logger::new(Level::Info);
    logger.info("nova-init --check (read-only)");
    println!("pid={}", std::process::id());
    println!("pid1={}", nova_process::is_pid1());
    println!("proc={}", std::path::Path::new("/proc/self/mountinfo").exists());
    println!("sys={}", std::path::Path::new("/sys").exists());
    println!("dev={}", std::path::Path::new("/dev").exists());
    match nova_mount::mountinfo() {
        Ok(m) => println!("mounts={}", m.len()),
        Err(e) => println!("mounts=error({e})"),
    }
    match Config::load(CONFIG) {
        Ok(c) => {
            println!("config={CONFIG}");
            if let Some(level) = c.get("logging", "level") {
                println!("logging.level={level}");
            }
            if let Some(recovery) = c.get("init", "recovery") {
                println!("init.recovery={recovery}");
            }
        }
        Err(e) => println!("config=absent({e})"),
    }
    match nova_process::cmdline(std::process::id()) {
        Ok(argv) => println!("argv={argv:?}"),
        Err(e) => println!("argv=error({e})"),
    }
    0
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-init {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if args.iter().any(|a| a == "--check") {
        std::process::exit(check());
    }
    if nova_process::is_pid1() && !args.iter().any(|a| a == "--allow-pid1") {
        eprintln!("nova-init: refusing to supervise as PID 1 in phase B");
        eprintln!("(the real init loop lands in phase C; pass --allow-pid1 to override)");
        std::process::exit(2);
    }
    print!("{}", usage());
}
