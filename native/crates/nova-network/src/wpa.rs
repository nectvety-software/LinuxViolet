//! Client for the wpa_supplicant control interface (Unix DGRAM socket, text
//! protocol). Lets the native userspace join Wi-Fi networks without wpa_cli,
//! wpa_passphrase or shell scripts.
//!
//! wpa_supplicant's Unix control interface is a `SOCK_DGRAM` socket: the
//! client binds a private local socket, connects it to the supplicant socket
//! and exchanges one command/reply datagram at a time. Using a stream socket
//! (the previous implementation) fails with EPROTOTYPE against the real
//! supplicant.

use std::collections::BTreeMap;
use std::io;
use std::os::unix::net::UnixDatagram;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU32, Ordering};
use std::time::Duration;

static LOCAL_SEQ: AtomicU32 = AtomicU32::new(1);

pub struct WpaCtrl {
    sock: UnixDatagram,
    local_path: PathBuf,
}

fn quote_value(value: &str) -> String {
    format!("\"{}\"", value.replace('\\', "\\\\").replace('"', "\\\""))
}

pub fn parse_status(text: &str) -> BTreeMap<String, String> {
    let mut map = BTreeMap::new();
    for line in text.lines() {
        if let Some((k, v)) = line.split_once('=') {
            map.insert(k.to_string(), v.to_string());
        }
    }
    map
}

pub struct Network {
    pub id: u32,
    pub ssid: String,
    pub flags: String,
}

/// Parses a `LIST_NETWORKS` reply (tab separated, with a header line).
pub fn parse_list_networks(text: &str) -> Vec<Network> {
    let mut out = Vec::new();
    for line in text.lines() {
        let mut parts = line.split('\t');
        let Some(id) = parts.next().and_then(|s| s.trim().parse::<u32>().ok()) else {
            continue;
        };
        let ssid = parts.next().unwrap_or("").to_string();
        let _bssid = parts.next();
        let flags = parts.next().unwrap_or("").trim().to_string();
        out.push(Network { id, ssid, flags });
    }
    out
}

fn parse_reply(raw: &str) -> (bool, String) {
    let trimmed = raw.trim_end_matches(['\r', '\n']);
    if trimmed == "FAIL" {
        return (false, String::new());
    }
    if trimmed == "OK" {
        return (true, String::new());
    }
    (true, raw.to_string())
}

impl WpaCtrl {
    pub fn connect(path: &str) -> io::Result<Self> {
        let seq = LOCAL_SEQ.fetch_add(1, Ordering::Relaxed);
        let local_path = PathBuf::from(format!("/tmp/nova-wpa-{}-{}", std::process::id(), seq));
        let _ = std::fs::remove_file(&local_path);
        let sock = UnixDatagram::bind(&local_path)?;
        if let Err(e) = sock.connect(path) {
            let _ = std::fs::remove_file(&local_path);
            return Err(e);
        }
        sock.set_read_timeout(Some(Duration::from_secs(2)))?;
        sock.set_write_timeout(Some(Duration::from_secs(2)))?;
        Ok(WpaCtrl { sock, local_path })
    }

    /// Tries the conventional control directories.
    pub fn open_default(iface: &str) -> io::Result<Self> {
        let mut last = None;
        for dir in ["/var/run/wpa_supplicant", "/run/wpa_supplicant"] {
            match Self::connect(&format!("{dir}/{iface}")) {
                Ok(c) => return Ok(c),
                Err(e) => last = Some(e),
            }
        }
        Err(last.unwrap_or_else(|| io::Error::from(io::ErrorKind::NotFound)))
    }

    /// Sends one command and returns its response text (without OK/FAIL).
    pub fn request(&mut self, cmd: &str) -> io::Result<String> {
        Ok(self.request_ok(cmd)?.1)
    }

    /// Sends one command and returns `(ok, response_text)`. `ok` is false
    /// when wpa_supplicant answered FAIL.
    pub fn request_ok(&mut self, cmd: &str) -> io::Result<(bool, String)> {
        self.sock.send(cmd.as_bytes())?;
        let mut buf = [0u8; 8192];
        loop {
            let n = self.sock.recv(&mut buf)?;
            if n == 0 {
                return Ok((false, String::new()));
            }
            // Skip unsolicited event/interface messages while waiting for the
            // command reply, like wpa_ctrl_request() does.
            if buf[0] == b'<' || (n > 7 && &buf[..7] == b"IFNAME=") {
                continue;
            }
            let text = String::from_utf8_lossy(&buf[..n]).into_owned();
            return Ok(parse_reply(&text));
        }
    }

    pub fn status(&mut self) -> io::Result<BTreeMap<String, String>> {
        Ok(parse_status(&self.request("STATUS")?))
    }

    pub fn add_network(&mut self) -> io::Result<u32> {
        let (ok, reply) = self.request_ok("ADD_NETWORK")?;
        if !ok {
            return Err(io::Error::new(io::ErrorKind::Other, "ADD_NETWORK failed"));
        }
        reply
            .split_whitespace()
            .next()
            .and_then(|s| s.parse().ok())
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidData, "ADD_NETWORK"))
    }

    pub fn set_network(&mut self, id: u32, key: &str, value: &str) -> io::Result<()> {
        let (ok, _) = self.request_ok(&format!("SET_NETWORK {id} {key} {}", quote_value(value)))?;
        if ok {
            Ok(())
        } else {
            Err(io::Error::new(io::ErrorKind::Other, "SET_NETWORK failed"))
        }
    }

    pub fn set_network_raw(&mut self, id: u32, key: &str, value: &str) -> io::Result<()> {
        let (ok, _) = self.request_ok(&format!("SET_NETWORK {id} {key} {value}"))?;
        if ok {
            Ok(())
        } else {
            Err(io::Error::new(io::ErrorKind::Other, "SET_NETWORK failed"))
        }
    }

    pub fn remove_network(&mut self, id: u32) -> io::Result<()> {
        let (ok, _) = self.request_ok(&format!("REMOVE_NETWORK {id}"))?;
        if ok {
            Ok(())
        } else {
            Err(io::Error::new(
                io::ErrorKind::Other,
                "REMOVE_NETWORK failed",
            ))
        }
    }

    pub fn select_network(&mut self, id: u32) -> io::Result<()> {
        let (ok, _) = self.request_ok(&format!("SELECT_NETWORK {id}"))?;
        if ok {
            Ok(())
        } else {
            Err(io::Error::new(
                io::ErrorKind::Other,
                "SELECT_NETWORK failed",
            ))
        }
    }

    /// Enables every saved profile. `SELECT_NETWORK` disables all other
    /// networks, so callers must use this before persisting a connection if
    /// the phone should reconnect to any previously saved AP after a reboot.
    pub fn enable_all_networks(&mut self) -> io::Result<()> {
        let (ok, _) = self.request_ok("ENABLE_NETWORK all")?;
        if ok {
            Ok(())
        } else {
            Err(io::Error::new(
                io::ErrorKind::Other,
                "ENABLE_NETWORK all failed",
            ))
        }
    }

    /// Asks wpa_supplicant to associate with the best enabled saved profile.
    pub fn reconnect(&mut self) -> io::Result<()> {
        let (ok, _) = self.request_ok("RECONNECT")?;
        if ok {
            Ok(())
        } else {
            Err(io::Error::new(io::ErrorKind::Other, "RECONNECT failed"))
        }
    }

    pub fn save_config(&mut self) -> io::Result<()> {
        let (ok, _) = self.request_ok("SAVE_CONFIG")?;
        if ok {
            Ok(())
        } else {
            Err(io::Error::new(io::ErrorKind::Other, "SAVE_CONFIG failed"))
        }
    }

    /// Lists the saved networks in supplicant priority order.
    pub fn list_networks(&mut self) -> io::Result<Vec<Network>> {
        Ok(parse_list_networks(&self.request("LIST_NETWORKS")?))
    }

    /// Finds a saved network by SSID.
    pub fn find_network(&mut self, ssid: &str) -> io::Result<Option<Network>> {
        Ok(self
            .list_networks()?
            .into_iter()
            .find(|n| n.ssid == ssid))
    }
}

impl Drop for WpaCtrl {
    fn drop(&mut self) {
        let _ = std::fs::remove_file(&self.local_path);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn quoting_escapes() {
        assert_eq!(quote_value("My Wifi"), "\"My Wifi\"");
        assert_eq!(quote_value("a\"b"), "\"a\\\"b\"");
        assert_eq!(quote_value("a\\b"), "\"a\\\\b\"");
    }

    #[test]
    fn status_parsing() {
        let text =
            "bssid=01:02:03:04:05:06\nssid=Test\nwpa_state=COMPLETED\nip_address=192.168.1.5\n";
        let m = parse_status(text);
        assert_eq!(m.get("ssid").map(String::as_str), Some("Test"));
        assert_eq!(m.get("wpa_state").map(String::as_str), Some("COMPLETED"));
        assert!(parse_status("").is_empty());
    }

    #[test]
    fn reply_classification() {
        assert_eq!(parse_reply("OK\n"), (true, String::new()));
        assert_eq!(parse_reply("FAIL\n"), (false, String::new()));
        let (ok, text) = parse_reply("ssid=Test\nwpa_state=COMPLETED\n");
        assert!(ok);
        assert!(text.contains("wpa_state=COMPLETED"));
    }

    #[test]
    fn list_networks_parsing() {
        let text = "network id / ssid / bssid / flags\n\
                    0\tHoaiHien\tany\t[DISABLED]\n\
                    1\tTOTOLINK_A720R\tany\t[CURRENT]\n\
                    2\tMy Net\tany\t\n";
        let list = parse_list_networks(text);
        assert_eq!(list.len(), 3);
        assert_eq!(list[0].id, 0);
        assert_eq!(list[0].ssid, "HoaiHien");
        assert_eq!(list[0].flags, "[DISABLED]");
        assert_eq!(list[1].ssid, "TOTOLINK_A720R");
        assert_eq!(list[1].flags, "[CURRENT]");
        assert_eq!(list[2].ssid, "My Net");
        assert!(parse_list_networks("network id / ssid / bssid / flags").is_empty());
    }

    #[test]
    fn control_socket_request_ok() {
        let path = std::env::temp_dir().join(format!("nova-wpa-test-{}.sock", std::process::id()));
        let _ = std::fs::remove_file(&path);
        let server = UnixDatagram::bind(&path).unwrap();
        let worker = std::thread::spawn(move || {
            let mut buf = [0u8; 512];
            for _ in 0..5 {
                let (n, peer) = match server.recv_from(&mut buf) {
                    Ok(x) => x,
                    Err(_) => break,
                };
                let cmd = String::from_utf8_lossy(&buf[..n]);
                let reply: &[u8] = match cmd.trim() {
                    "STATUS" => b"ssid=Test\nwpa_state=COMPLETED\n",
                    "SCAN_RESULTS" => {
                        b"bssid / frequency / signal level / flags / ssid\n00:11:22:33:44:55\t2412\t-40\t[WPA2-PSK-CCMP]\tTest\n"
                    }
                    "ADD_NETWORK" => b"0\n",
                    "SET_NETWORK 0 ssid \"Test\"" => b"OK\n",
                    _ => b"FAIL\n",
                };
                if let Some(peer_path) = peer.as_pathname() {
                    let _ = server.send_to(reply, peer_path);
                }
            }
        });
        let mut c = WpaCtrl::connect(path.to_str().unwrap()).unwrap();
        let st = c.status().unwrap();
        assert_eq!(st.get("ssid").map(String::as_str), Some("Test"));
        let (ok, reply) = c.request_ok("SCAN_RESULTS").unwrap();
        assert!(ok);
        assert!(reply.contains("00:11:22:33:44:55\t2412"));
        assert_eq!(c.add_network().unwrap(), 0);
        c.set_network(0, "ssid", "Test").unwrap();
        let (ok, _) = c.request_ok("BOGUS").unwrap();
        assert!(!ok);
        let _ = worker.join();
        let _ = std::fs::remove_file(&path);
    }
}
