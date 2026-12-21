//! `nova-klog` - persists kernel messages to userdata for post-mortem.
//!
//! `/dev/kmsg` blocks until new kernel output; every line is appended to
//! `/opt/state/kmsg.log` (rotated at 1 MiB to `kmsg.log.1`). This survives the
//! reboot loop and shows why the kernel reset the device.

use std::collections::VecDeque;
use std::fs::OpenOptions;
use std::io::{BufRead, BufReader, Write};
use std::time::Duration;

const MAX_BYTES: u64 = 1024 * 1024;
/// Lines kept for the previous boot, dumped when a new boot starts.
const RING_LINES: usize = 150;

fn main() {
    let path = std::env::args()
        .nth(1)
        .unwrap_or_else(|| "/opt/state/kmsg.log".into());
    let kmsg = match OpenOptions::new().read(true).open("/dev/kmsg") {
        Ok(f) => f,
        Err(e) => {
            eprintln!("nova-klog: /dev/kmsg: {e}");
            std::process::exit(1);
        }
    };
    let mut out = match OpenOptions::new().create(true).append(true).open(&path) {
        Ok(f) => f,
        Err(e) => {
            eprintln!("nova-klog: {path}: {e}");
            std::process::exit(1);
        }
    };
    let mut reader = BufReader::new(kmsg);
    let mut line = String::new();
    let mut written: u64 = std::fs::metadata(&path).map(|m| m.len()).unwrap_or(0);
    let mut ring: VecDeque<String> = VecDeque::with_capacity(RING_LINES + 1);
    let prev_path = format!("{path}.prev");
    loop {
        line.clear();
        match reader.read_line(&mut line) {
            Ok(0) => std::thread::sleep(Duration::from_millis(100)),
            Ok(n) => {
                // A new boot boundary: keep the previous boot's last lines,
                // which are the ones right before a reset.
                if line.contains("Booting Linux") {
                    let mut prev: String = ring.iter().map(String::as_str).collect();
                    prev.push_str(&line);
                    let _ = std::fs::write(&prev_path, prev);
                    ring.clear();
                }
                ring.push_back(line.clone());
                while ring.len() > RING_LINES {
                    ring.pop_front();
                }
                if out.write_all(line.as_bytes()).is_err() {
                    std::thread::sleep(Duration::from_millis(200));
                    continue;
                }
                let _ = out.flush();
                written += n as u64;
                if written > MAX_BYTES {
                    let _ = std::fs::rename(&path, format!("{path}.1"));
                    match OpenOptions::new().create(true).append(true).open(&path) {
                        Ok(f) => out = f,
                        Err(e) => {
                            eprintln!("nova-klog: rotate: {e}");
                            std::thread::sleep(Duration::from_secs(1));
                        }
                    }
                    written = 0;
                }
            }
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => {}
            Err(e) => {
                eprintln!("nova-klog: read: {e}");
                std::thread::sleep(Duration::from_millis(500));
            }
        }
    }
}
