//! `nova-audiod` - OS audio service for the violet sound card.
//!
//! Owns the sm6150 LPASS/ADSP sound card (Bolero + WCD9375 + TAS2563) and
//! exposes playback/capture streams, routing and the central media volume on
//! `/run/nova/audio.sock`. The QEAF runtime (ABI v11) and native clients use
//! this service instead of opening `/dev/snd` directly. See
//! `docs/audio.md` and `native/crates/nova-device/src/audio_service.rs`.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;

use nova_device::audio_service::{self, ServerConfig};

static SHUTDOWN: AtomicBool = AtomicBool::new(false);

extern "C" fn on_signal(_sig: libc::c_int) {
    SHUTDOWN.store(true, Ordering::Release);
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let config = match ServerConfig::parse(&args) {
        Ok(Some(cfg)) => cfg,
        Ok(None) => return,
        Err(e) => {
            eprintln!("nova-audiod: {e}");
            std::process::exit(2);
        }
    };
    // SAFETY: the handler only stores to an AtomicBool (async-signal-safe).
    unsafe {
        let handler: extern "C" fn(libc::c_int) = on_signal;
        libc::signal(libc::SIGTERM, handler as usize as libc::sighandler_t);
        libc::signal(libc::SIGINT, handler as usize as libc::sighandler_t);
    }
    let shutdown = Arc::new(AtomicBool::new(false));
    {
        // Mirror process signals into the Arc flag polled by the accept loop.
        let flag = shutdown.clone();
        std::thread::spawn(move || loop {
            if SHUTDOWN.load(Ordering::Acquire) {
                flag.store(true, Ordering::Release);
                return;
            }
            std::thread::sleep(std::time::Duration::from_millis(50));
        });
    }
    if let Err(e) = audio_service::run_server(config, shutdown) {
        eprintln!("nova-audiod: {e}");
        std::process::exit(1);
    }
}
