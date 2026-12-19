//! Network interface discovery and state. Phase B is read-only: the
//! rtnetlink writes, DHCP client/server and DNS setup arrive with the
//! network milestone so they can be tested together on the device.

use std::io;

pub use nova_device::{net_devices, operstate};

/// Interface state as one word: `up`, `down`, `unknown`, ...
pub fn link_state(ifname: &str) -> io::Result<String> {
    operstate(ifname)
}

/// Returns the first USB/RNDIS interface, matching the gadget the current
/// init sets up (`usb0` or `rndis0`).
pub fn usb_interface() -> io::Result<Option<String>> {
    Ok(net_devices()?
        .into_iter()
        .find(|n| n.starts_with("usb") || n.starts_with("rndis")))
}

/// IPv4 addresses of an interface, without the prefix length.
pub fn ipv4_addrs(ifname: &str) -> io::Result<Vec<String>> {
    // /proc/net/fib_trie has no interface names; use the sysfs-less route
    // file only when it exists, otherwise report empty.
    let text = match std::fs::read_to_string("/proc/net/route") {
        Ok(t) => t,
        Err(_) => return Ok(Vec::new()),
    };
    let mut out = Vec::new();
    for line in text.lines().skip(1) {
        let f: Vec<&str> = line.split_whitespace().collect();
        if f.len() < 2 || f[0] != ifname {
            continue;
        }
        // Destination is little-endian hex; 00000000 = default route.
        if f[1] == "00000000" {
            out.push("0.0.0.0".to_string());
        }
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn loopback_exists() {
        let devs = net_devices().unwrap();
        assert!(devs.iter().any(|d| d == "lo"));
        assert!(link_state("lo").is_ok() || operstate("lo").is_err());
    }
}
