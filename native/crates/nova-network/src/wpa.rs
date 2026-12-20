//! Client for the wpa_supplicant control interface (Unix socket, text
//! protocol). Lets the native userspace join Wi-Fi networks without the
//! Alpine shell scripts (`wifi-join`, `wpa_passphrase`, `sed`...).

use std::collections::BTreeMap;
use std::io::{Read, Write};
use std::os::unix::net::UnixStream;
use std::time::Duration;

pub struct WpaCtrl {
    stream: UnixStream,
    pending: Vec<u8>,
}

fn quote_value(value: &str) -> String {
    format!(
        "\"{}\"",
        value.replace('\\', "\\\\").replace('"', "\\\"")
    )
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

impl WpaCtrl {
    pub fn connect(path: &str) -> std::io::Result<Self> {
        let stream = UnixStream::connect(path)?;
        stream.set_read_timeout(Some(Duration::from_millis(400)))?;
        Ok(WpaCtrl { stream, pending: Vec::new() })
    }

    /// Tries the two conventional control directories.
    pub fn open_default(iface: &str) -> std::io::Result<Self> {
        let mut last = None;
        for dir in ["/var/run/wpa_supplicant", "/run/wpa_supplicant"] {
            match Self::connect(&format!("{dir}/{iface}")) {
                Ok(c) => return Ok(c),
                Err(e) => last = Some(e),
            }
        }
        Err(last.unwrap_or_else(|| std::io::Error::from(std::io::ErrorKind::NotFound)))
    }

    /// Sends one command and returns its response text (without OK/FAIL or
    /// the terminating blank line).
    pub fn request(&mut self, cmd: &str) -> std::io::Result<String> {
        self.stream.write_all(cmd.as_bytes())?;
        self.stream.write_all(b"\n")?;
        self.stream.flush()?;
        let mut reply = String::new();
        let mut chunk = [0u8; 1024];
        loop {
            // Consume complete lines already buffered.
            while let Some(pos) = self.pending.iter().position(|b| *b == b'\n') {
                let line: Vec<u8> = self.pending.drain(..=pos).collect();
                let text = String::from_utf8_lossy(&line);
                let text = text.trim_end();
                if text == "OK" || text == "FAIL" {
                    return Ok(reply);
                }
                if text.is_empty() {
                    return Ok(reply);
                }
                reply.push_str(text);
                reply.push('\n');
            }
            match self.stream.read(&mut chunk) {
                Ok(0) => break,
                Ok(n) => self.pending.extend_from_slice(&chunk[..n]),
                Err(e)
                    if e.kind() == std::io::ErrorKind::WouldBlock
                        || e.kind() == std::io::ErrorKind::TimedOut =>
                {
                    break
                }
                Err(e) => return Err(e),
            }
        }
        Ok(reply)
    }

    pub fn status(&mut self) -> std::io::Result<BTreeMap<String, String>> {
        Ok(parse_status(&self.request("STATUS")?))
    }

    pub fn add_network(&mut self) -> std::io::Result<u32> {
        let reply = self.request("ADD_NETWORK")?;
        reply
            .split_whitespace()
            .next()
            .and_then(|s| s.parse().ok())
            .ok_or_else(|| std::io::Error::new(std::io::ErrorKind::InvalidData, "ADD_NETWORK"))
    }

    pub fn set_network(&mut self, id: u32, key: &str, value: &str) -> std::io::Result<()> {
        self.request(&format!("SET_NETWORK {id} {key} {}", quote_value(value)))?;
        Ok(())
    }

    pub fn set_network_raw(&mut self, id: u32, key: &str, value: &str) -> std::io::Result<()> {
        self.request(&format!("SET_NETWORK {id} {key} {value}"))?;
        Ok(())
    }

    pub fn remove_network(&mut self, id: u32) -> std::io::Result<()> {
        self.request(&format!("REMOVE_NETWORK {id}"))?;
        Ok(())
    }

    pub fn select_network(&mut self, id: u32) -> std::io::Result<()> {
        self.request(&format!("SELECT_NETWORK {id}"))?;
        Ok(())
    }

    pub fn save_config(&mut self) -> std::io::Result<()> {
        self.request("SAVE_CONFIG")?;
        Ok(())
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
        let text = "bssid=01:02:03:04:05:06\nssid=Test\nwpa_state=COMPLETED\nip_address=192.168.1.5\n";
        let m = parse_status(text);
        assert_eq!(m.get("ssid").map(String::as_str), Some("Test"));
        assert_eq!(m.get("wpa_state").map(String::as_str), Some("COMPLETED"));
        assert!(parse_status("").is_empty());
    }
}
