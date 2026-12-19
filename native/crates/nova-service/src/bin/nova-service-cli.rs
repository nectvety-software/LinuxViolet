//! `nova-service-cli` - control and inspect `nova-serviced`.
//!
//! Talks to the daemon over its Unix socket with `nova-ipc` frames:
//!   nova-service-cli [--socket PATH] list
//!   nova-service-cli [--socket PATH] status|start|stop|restart NAME
//!   nova-service-cli check SERVICE.toml

use std::io::{Read, Write};
use std::os::unix::net::UnixStream;
use std::path::PathBuf;

use nova_ipc::Message;
use nova_service::ServiceSpec;

fn usage() -> &'static str {
    "nova-service-cli 0.1.0\n\
     usage: nova-service-cli [--socket PATH] <list|status|start|stop|restart> [NAME]\n\
            nova-service-cli check SERVICE.toml\n"
}

fn request(socket: &PathBuf, command: &str) -> Result<String, String> {
    let mut stream = UnixStream::connect(socket)
        .map_err(|e| format!("connect {}: {e}", socket.display()))?;
    let mut out = Vec::new();
    Message::Command(command.to_string()).encode(&mut out);
    stream.write_all(&out).map_err(|e| e.to_string())?;
    let mut buf = [0u8; 8192];
    let n = stream.read(&mut buf).map_err(|e| e.to_string())?;
    match Message::decode(&buf[..n]) {
        Some((Message::Reply(text), _)) => Ok(text),
        _ => Err("invalid reply from nova-serviced".into()),
    }
}

fn main() {
    // CLI convention: a closed stdout pipe (e.g. `| head`) should terminate
    // quietly, not panic inside println!.
    // SAFETY: resetting SIGPIPE to the default disposition takes no pointers.
    unsafe {
        libc::signal(libc::SIGPIPE, libc::SIG_DFL);
    }
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mut socket = PathBuf::from("/run/nova/service.sock");
    let mut rest = Vec::new();
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--version" | "-V" => {
                println!("nova-service-cli {}", env!("CARGO_PKG_VERSION"));
                return;
            }
            "--help" | "-h" => {
                print!("{}", usage());
                return;
            }
            "--socket" => {
                i += 1;
                match args.get(i) {
                    Some(p) => socket = p.into(),
                    None => {
                        eprintln!("nova-service-cli: --socket needs a path");
                        std::process::exit(2);
                    }
                }
            }
            other => rest.push(other.to_string()),
        }
        i += 1;
    }
    if rest.is_empty() {
        print!("{}", usage());
        return;
    }
    if rest[0] == "check" {
        let Some(path) = rest.get(1) else {
            eprintln!("usage: nova-service-cli check SERVICE.toml");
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
        return;
    }
    let command = rest.join(" ");
    match request(&socket, &command) {
        Ok(text) => println!("{text}"),
        Err(e) => {
            eprintln!("nova-service-cli: {e}");
            std::process::exit(1);
        }
    }
}
