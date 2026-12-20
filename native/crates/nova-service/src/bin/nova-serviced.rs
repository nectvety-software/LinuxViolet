//! `nova-serviced` - service manager daemon.
//!
//! Loads service files, supervises them and answers CLI requests over a
//! Unix socket using the `nova-ipc` framing. Foreground by default (useful
//! under `nova-init`); `--daemon` double-forks.

use std::io::{Read, Write};
use std::os::unix::net::{UnixListener, UnixStream};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;

use nova_ipc::Message;
use nova_logging::{Level, Logger};
use nova_service::{Manager, ServiceSpec};

static TERM: AtomicBool = AtomicBool::new(false);

extern "C" fn on_signal(sig: libc::c_int) {
    if sig == libc::SIGTERM || sig == libc::SIGINT {
        TERM.store(true, Ordering::SeqCst);
    }
}

fn install_signals() -> std::io::Result<()> {
    for sig in [libc::SIGTERM, libc::SIGINT] {
        // SAFETY: zeroed sigaction + extern "C" handler; sigemptyset fills mask.
        unsafe {
            let mut sa: libc::sigaction = std::mem::zeroed();
            let h: extern "C" fn(libc::c_int) = on_signal;
            sa.sa_sigaction = h as usize;
            libc::sigemptyset(&mut sa.sa_mask);
            sa.sa_flags = libc::SA_RESTART;
            if libc::sigaction(sig, &sa, std::ptr::null_mut()) != 0 {
                return Err(std::io::Error::last_os_error());
            }
        }
    }
    Ok(())
}

fn daemonize() -> std::io::Result<()> {
    // SAFETY: classic double fork; the parent and the intermediate exit so
    // the final process is reparented to init and has no controlling tty.
    unsafe {
        if libc::fork() != 0 {
            std::process::exit(0);
        }
        libc::setsid();
        if libc::fork() != 0 {
            std::process::exit(0);
        }
        let null = libc::open(b"/dev/null\0".as_ptr() as *const libc::c_char, libc::O_RDWR);
        if null >= 0 {
            libc::dup2(null, 0);
            libc::dup2(null, 1);
            libc::dup2(null, 2);
            if null > 2 {
                libc::close(null);
            }
        }
    }
    Ok(())
}

fn usage() -> &'static str {
    "nova-serviced 0.1.0\n\
     usage: nova-serviced [--config DIR|FILE] [--socket PATH] [--daemon]\n\
            [--log FILE] [--version]\n"
}

fn run_command(cmd: &str, manager: &mut Manager) -> String {
    let mut it = cmd.split_whitespace();
    let Some(verb) = it.next() else {
        return "error: empty command".into();
    };
    match verb {
        "list" => manager
            .statuses()
            .iter()
            .map(|s| s.line())
            .collect::<Vec<_>>()
            .join("\n"),
        "status" => match it.next() {
            Some(name) => manager
                .status(name)
                .map(|s| s.line())
                .unwrap_or_else(|| format!("unknown service: {name}")),
            None => "error: status needs a name".into(),
        },
        "start" | "stop" | "restart" => {
            let Some(name) = it.next() else {
                return format!("error: {verb} needs a name");
            };
            let result = match verb {
                "start" => manager.start(name),
                "stop" => manager.stop(name),
                _ => manager.restart(name),
            };
            match result {
                Ok(()) => format!("ok: {verb} {name}"),
                Err(e) => format!("error: {e}"),
            }
        }
        other => format!("error: unknown command {other}"),
    }
}

fn handle_client(mut stream: UnixStream, manager: &mut Manager) {
    let _ = stream.set_read_timeout(Some(Duration::from_millis(500)));
    let mut buf = [0u8; 4096];
    let n = match stream.read(&mut buf) {
        Ok(n) if n > 0 => n,
        _ => return,
    };
    let Some((msg, _)) = Message::decode(&buf[..n]) else {
        return;
    };
    let reply = match msg {
        Message::Command(cmd) => run_command(&cmd, manager),
        _ => "error: expected command".to_string(),
    };
    let mut out = Vec::new();
    Message::Reply(reply).encode(&mut out);
    let _ = stream.write_all(&out);
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mut config = PathBuf::from("/etc/nova/services");
    let mut socket = PathBuf::from("/run/nova/service.sock");
    let mut daemon = false;
    let mut log_file: Option<PathBuf> = None;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--version" | "-V" => {
                println!("nova-serviced {}", env!("CARGO_PKG_VERSION"));
                return;
            }
            "--help" | "-h" => {
                print!("{}", usage());
                return;
            }
            "--daemon" => daemon = true,
            "--config" => {
                i += 1;
                match args.get(i) {
                    Some(p) => config = p.into(),
                    None => {
                        eprintln!("nova-serviced: --config needs a path");
                        std::process::exit(2);
                    }
                }
            }
            "--socket" => {
                i += 1;
                match args.get(i) {
                    Some(p) => socket = p.into(),
                    None => {
                        eprintln!("nova-serviced: --socket needs a path");
                        std::process::exit(2);
                    }
                }
            }
            "--log" => {
                i += 1;
                if let Some(p) = args.get(i) {
                    log_file = Some(p.into());
                }
            }
            other => {
                eprintln!("nova-serviced: unknown argument {other}");
                std::process::exit(2);
            }
        }
        i += 1;
    }

    let specs: Vec<ServiceSpec> = if config.is_dir() {
        match ServiceSpec::load_dir(&config) {
            Ok(v) => v,
            Err(e) => {
                eprintln!("nova-serviced: {e}");
                std::process::exit(1);
            }
        }
    } else {
        match ServiceSpec::load(&config) {
            Ok(v) => vec![v],
            Err(e) => {
                eprintln!("nova-serviced: {e}");
                std::process::exit(1);
            }
        }
    };

    let level = Level::Info;
    let logger = match &log_file {
        Some(p) => Logger::to_file(level, p).unwrap_or_else(|_| Logger::new(level)),
        None => Logger::new(level),
    };
    if daemon {
        if let Err(e) = daemonize() {
            eprintln!("nova-serviced: daemonize: {e}");
            std::process::exit(1);
        }
    }
    if let Some(dir) = socket.parent() {
        let _ = std::fs::create_dir_all(dir);
    }
    let _ = std::fs::remove_file(&socket);
    let listener = match UnixListener::bind(&socket) {
        Ok(l) => l,
        Err(e) => {
            logger.error(&format!("bind {}: {e}", socket.display()));
            std::process::exit(1);
        }
    };
    if let Err(e) = listener.set_nonblocking(true) {
        logger.error(&format!("nonblocking: {e}"));
        std::process::exit(1);
    }
    if let Err(e) = install_signals() {
        logger.error(&format!("signals: {e}"));
        std::process::exit(1);
    }
    let mut manager = match Manager::new(logger, specs, Duration::from_millis(3000)) {
        Ok(m) => m,
        Err(e) => {
            eprintln!("nova-serviced: {e}");
            std::process::exit(1);
        }
    };
    manager
        .logger()
        .info(&format!("nova-serviced: {} services, socket {}",
                       manager.names().len(), socket.display()));
    manager.start_all();
    loop {
        if TERM.load(Ordering::SeqCst) {
            manager.logger().info("SIGTERM: shutting down");
            manager.shutdown();
            break;
        }
        manager.tick();
        loop {
            match listener.accept() {
                Ok((stream, _)) => handle_client(stream, &mut manager),
                Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => break,
                Err(e) => {
                    manager.logger().warn(&format!("accept: {e}"));
                    break;
                }
            }
        }
        if manager.critical_failed() {
            manager
                .logger()
                .error("critical service failed, stopping nova-serviced");
            manager.shutdown();
            break;
        }
        std::thread::sleep(Duration::from_millis(40));
    }
    let _ = std::fs::remove_file(&socket);
}
