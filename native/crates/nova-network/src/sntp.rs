//! Minimal SNTP client and wall-clock sync.
//!
//! The phone has no RTC battery: the kernel clock starts at 1970 on every
//! boot, so TLS certificates look "not yet valid" and every HTTPS page fails
//! even with a working Wi-Fi link. The legacy image ran `time-sync` (a shell
//! script wrapping busybox ntpd) after Wi-Fi came up; with the native
//! userspace that script is gone, so the DHCP callers sync here instead and
//! persist `/opt/state/time` (read back by `/init` on the next boot).

use std::io;
use std::net::{SocketAddr, ToSocketAddrs, UdpSocket};
use std::time::Duration;

/// Seconds between the NTP epoch (1900-01-01) and the Unix epoch.
pub const NTP_UNIX_OFFSET: i64 = 2_208_988_800;

/// State files shared with the shell/settings UI.
const TIME_FILE: &str = "/opt/state/time";
const TIME_AUTO_FILE: &str = "/opt/state/time_auto";

/// Default servers tried in order (same list as the legacy `time-sync`).
pub const DEFAULT_SERVERS: &[&str] = &["pool.ntp.org", "time.google.com", "time.cloudflare.com"];

/// 48-byte SNTP client request: LI=0, VN=3, Mode=3 (client).
pub fn build_request() -> [u8; 48] {
    let mut b = [0u8; 48];
    b[0] = 0x1b;
    b
}

/// Extracts the transmit timestamp from a server reply as Unix seconds.
/// Returns `None` for short packets, non-server modes and stratum 0 (kiss-o'-
/// death) replies.
pub fn parse_reply(buf: &[u8]) -> Option<i64> {
    if buf.len() < 48 {
        return None;
    }
    let mode = buf[0] & 0x07;
    let stratum = buf[1];
    if mode != 4 || stratum == 0 {
        return None;
    }
    let secs = u32::from_be_bytes([buf[40], buf[41], buf[42], buf[43]]) as i64;
    let frac = u32::from_be_bytes([buf[44], buf[45], buf[46], buf[47]]);
    if secs == 0 {
        return None;
    }
    // Round to the nearest second (the fraction is a 32-bit binary fraction).
    let secs = secs + if frac >= 0x8000_0000 { 1 } else { 0 };
    Some(secs - NTP_UNIX_OFFSET)
}

/// Formats Unix seconds as `YYYY-MM-DD HH:MM:SS` in UTC (the format `/init`
/// feeds to `date -u -s` and the shell's clock settings use).
pub fn format_utc(unix: i64) -> String {
    let days = unix.div_euclid(86_400);
    let secs = unix.rem_euclid(86_400);
    // Howard Hinnant's civil_from_days.
    let z = days + 719_468;
    let era = if z >= 0 { z } else { z - 146_096 } / 146_097;
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1_460 + doe / 36_524 - doe / 146_096) / 365;
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = if m <= 2 { y + 1 } else { y };
    format!(
        "{:04}-{:02}-{:02} {:02}:{:02}:{:02}",
        y,
        m,
        d,
        secs / 3_600,
        (secs % 3_600) / 60,
        secs % 60
    )
}

/// Whether automatic date & time is enabled (settings UI writes this file).
pub fn auto_time_enabled() -> bool {
    std::fs::read_to_string(TIME_AUTO_FILE)
        .map(|s| s.trim() != "0")
        .unwrap_or(true)
}

/// Sets the system clock. Requires CAP_SYS_TIME (the callers run as root).
pub fn set_system_time(unix: i64) -> io::Result<()> {
    let ts = libc::timespec {
        tv_sec: unix as _,
        tv_nsec: 0,
    };
    let rc = unsafe { libc::clock_settime(libc::CLOCK_REALTIME, &ts) };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

/// Persists the wall clock for `/init` to restore on the next boot.
pub fn persist_time(path: &str, unix: i64) -> io::Result<()> {
    std::fs::write(path, format!("{}\n", format_utc(unix)))
}

/// Queries one server. Resolves the name through the system resolver (musl
/// reads `/etc/resolv.conf` written by the DHCP step), preferring IPv4.
pub fn query(server: &str, timeout: Duration) -> io::Result<(i64, SocketAddr)> {
    let addrs: Vec<SocketAddr> = (server, 123u16)
        .to_socket_addrs()
        .map_err(|e| io::Error::new(io::ErrorKind::Other, format!("resolve {server}: {e}")))?
        .collect();
    let addr = addrs
        .iter()
        .find(|a| a.is_ipv4())
        .or_else(|| addrs.first())
        .copied()
        .ok_or_else(|| io::Error::new(io::ErrorKind::Other, format!("resolve {server}: no address")))?;
    let bind = if addr.is_ipv4() { "0.0.0.0:0" } else { "[::]:0" };
    let sock = UdpSocket::bind(bind)?;
    sock.set_read_timeout(Some(timeout))?;
    sock.set_write_timeout(Some(timeout))?;
    sock.connect(addr)?;
    sock.send(&build_request())?;
    let mut buf = [0u8; 68];
    let n = sock.recv(&mut buf)?;
    let unix = parse_reply(&buf[..n])
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidData, format!("{server}: invalid SNTP reply")))?;
    Ok((unix, addr))
}

/// Syncs the wall clock from the first reachable server, sets the kernel
/// clock and persists the result. Returns `Ok(None)` when automatic time is
/// disabled in settings, `Err` when no server answered.
pub fn sync_auto() -> io::Result<Option<(i64, String)>> {
    if !auto_time_enabled() {
        return Ok(None);
    }
    sync_servers(DEFAULT_SERVERS).map(Some)
}

/// Same as [`sync_auto`] with an explicit server list (used by tests/tools).
pub fn sync_servers(servers: &[&str]) -> io::Result<(i64, String)> {
    let mut last = String::from("no servers");
    for server in servers {
        match query(server, Duration::from_secs(4)) {
            Ok((unix, addr)) => {
                if let Err(e) = set_system_time(unix) {
                    return Err(io::Error::new(e.kind(), format!("clock_settime: {e}")));
                }
                let _ = persist_time(TIME_FILE, unix);
                return Ok((unix, format!("{server} ({addr})")));
            }
            Err(e) => last = format!("{server}: {e}"),
        }
    }
    Err(io::Error::new(io::ErrorKind::Other, last))
}

/// Human-readable one-line summary for logs.
pub fn describe(unix: i64, via: &str) -> String {
    format!("{} UTC via {via}", format_utc(unix))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn request_layout() {
        let r = build_request();
        assert_eq!(r.len(), 48);
        assert_eq!(r[0], 0x1b);
        assert!(r[1..].iter().all(|&b| b == 0));
    }

    #[test]
    fn reply_parsing() {
        let mut r = [0u8; 48];
        r[0] = 0x24; // LI=0 VN=4 Mode=4 (server)
        r[1] = 2;
        // 2026-12-21 03:30:00 UTC = 1797823800 Unix + offset
        let secs = 1_797_823_800u32 + NTP_UNIX_OFFSET as u32;
        r[40..44].copy_from_slice(&secs.to_be_bytes());
        assert_eq!(parse_reply(&r), Some(1_797_823_800));
        // Fraction rounds up.
        r[44..48].copy_from_slice(&0xC000_0000u32.to_be_bytes());
        assert_eq!(parse_reply(&r), Some(1_797_823_801));
        // Reject client-mode / kiss-of-death / short packets.
        let mut bad = r;
        bad[0] = 0x23;
        assert_eq!(parse_reply(&bad), None);
        let mut kod = r;
        kod[1] = 0;
        assert_eq!(parse_reply(&kod), None);
        assert_eq!(parse_reply(&r[..40]), None);
        let mut zero = [0u8; 48];
        zero[0] = 0x24;
        assert_eq!(parse_reply(&zero), None);
    }

    #[test]
    fn utc_formatting() {
        assert_eq!(format_utc(0), "1970-01-01 00:00:00");
        assert_eq!(format_utc(1_797_823_800), "2026-12-21 03:30:00");
        assert_eq!(format_utc(951_782_400), "2000-02-29 00:00:00");
        assert_eq!(format_utc(1_709_164_800), "2024-02-29 00:00:00");
        assert_eq!(format_utc(4_102_444_800), "2100-01-01 00:00:00");
    }

    #[test]
    fn persist_format() {
        let path = std::env::temp_dir().join(format!("nova-time-test-{}.txt", std::process::id()));
        persist_time(path.to_str().unwrap(), 1_797_823_800).unwrap();
        assert_eq!(std::fs::read_to_string(&path).unwrap(), "2026-12-21 03:30:00\n");
        let _ = std::fs::remove_file(path);
    }
}
