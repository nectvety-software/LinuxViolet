//! Pure configuration/firewall-planning core for `nova-router`.
//!
//! Ported in spirit from esp32_nat_router: upstream WAN interface, downstream LAN
//! interface + DHCP pool, NAT/masquerade, port forwarding and lease reporting.
//! The daemon in `main.rs` applies these plans with Linux tools; keeping the
//! planning here makes it testable on the host without touching the network.

use std::net::Ipv4Addr;
use std::str::FromStr;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PortForward {
    pub proto: String,
    pub ext_port: u16,
    pub dst_ip: String,
    pub dst_port: u16,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Config {
    pub enabled: bool,
    pub auto: bool,
    pub upstream: String,
    pub downstream: String,
    pub downstream_ip: String,
    pub subnet: String,
    pub lease_start: String,
    pub lease_end: String,
    pub max_leases: u32,
    pub dns: String,
    pub forwards: Vec<PortForward>,
}

impl Default for Config {
    fn default() -> Self {
        Config {
            enabled: false,
            auto: false,
            upstream: "wlan0".into(),
            downstream: "usb0".into(),
            downstream_ip: "192.168.42.1".into(),
            subnet: "255.255.255.0".into(),
            lease_start: "192.168.42.2".into(),
            lease_end: "192.168.42.50".into(),
            max_leases: 32,
            dns: "1.1.1.1".into(),
            forwards: Vec::new(),
        }
    }
}

fn valid_ifname(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 15
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'_' | b'-' | b'.'))
}

fn valid_ipv4(s: &str) -> bool {
    Ipv4Addr::from_str(s).is_ok()
}

impl PortForward {
    pub fn parse(s: &str) -> Result<Self, String> {
        let p: Vec<&str> = s.trim().split(':').collect();
        if p.len() != 4 {
            return Err(format!("forward must be proto:ext_port:dst_ip:dst_port: {s}"));
        }
        let proto = p[0].to_ascii_lowercase();
        if proto != "tcp" && proto != "udp" {
            return Err(format!("forward proto must be tcp or udp: {s}"));
        }
        let ext_port: u16 = p[1].parse().map_err(|_| format!("bad forward port: {s}"))?;
        let dst_port: u16 = p[3].parse().map_err(|_| format!("bad forward port: {s}"))?;
        if ext_port == 0 || dst_port == 0 {
            return Err(format!("forward port must be 1..65535: {s}"));
        }
        if !valid_ipv4(p[2]) {
            return Err(format!("bad forward destination IP: {s}"));
        }
        Ok(PortForward {
            proto,
            ext_port,
            dst_ip: p[2].into(),
            dst_port,
        })
    }

    pub fn text(&self) -> String {
        format!(
            "{}:{}:{}:{}",
            self.proto, self.ext_port, self.dst_ip, self.dst_port
        )
    }
}

impl Config {
    pub fn validate(&self) -> Result<(), String> {
        if !valid_ifname(&self.upstream) {
            return Err("invalid upstream interface".into());
        }
        if !valid_ifname(&self.downstream) {
            return Err("invalid downstream interface".into());
        }
        if self.upstream == self.downstream {
            return Err("upstream and downstream must differ".into());
        }
        for (name, v) in [
            ("downstream_ip", &self.downstream_ip),
            ("subnet", &self.subnet),
            ("lease_start", &self.lease_start),
            ("lease_end", &self.lease_end),
            ("dns", &self.dns),
        ] {
            if !valid_ipv4(v) {
                return Err(format!("invalid {name}: {v}"));
            }
        }
        if self.max_leases == 0 || self.max_leases > 253 {
            return Err("max_leases must be 1..253".into());
        }
        let mut seen = Vec::new();
        for f in &self.forwards {
            let key = (f.proto.clone(), f.ext_port);
            if seen.contains(&key) {
                return Err(format!("duplicate forward {}:{}", f.proto, f.ext_port));
            }
            if !valid_ipv4(&f.dst_ip) || f.ext_port == 0 || f.dst_port == 0 {
                return Err(format!("invalid forward {}", f.text()));
            }
            seen.push(key);
        }
        Ok(())
    }

    pub fn parse(text: &str) -> Result<Self, String> {
        let mut cfg = Config::default();
        for raw in text.lines() {
            let line = raw.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let Some((k, v)) = line.split_once('=') else {
                continue;
            };
            let v = v.trim();
            match k.trim() {
                "enabled" => cfg.enabled = matches!(v, "1" | "true" | "yes" | "on"),
                "auto" => cfg.auto = matches!(v, "1" | "true" | "yes" | "on"),
                "upstream" => cfg.upstream = v.into(),
                "downstream" => cfg.downstream = v.into(),
                "downstream_ip" => cfg.downstream_ip = v.into(),
                "subnet" => cfg.subnet = v.into(),
                "lease_start" => cfg.lease_start = v.into(),
                "lease_end" => cfg.lease_end = v.into(),
                "max_leases" => {
                    cfg.max_leases = v.parse().map_err(|_| format!("bad max_leases: {v}"))?
                }
                "dns" => cfg.dns = v.into(),
                "forward" => cfg.forwards.push(PortForward::parse(v)?),
                _ => {}
            }
        }
        cfg.validate()?;
        Ok(cfg)
    }

    pub fn to_text(&self) -> String {
        let mut s = String::new();
        s.push_str("# nova-router configuration\n");
        s.push_str(&format!("enabled={}\n", if self.enabled { 1 } else { 0 }));
        s.push_str(&format!("auto={}\n", if self.auto { 1 } else { 0 }));
        s.push_str(&format!("upstream={}\n", self.upstream));
        s.push_str(&format!("downstream={}\n", self.downstream));
        s.push_str(&format!("downstream_ip={}\n", self.downstream_ip));
        s.push_str(&format!("subnet={}\n", self.subnet));
        s.push_str(&format!("lease_start={}\n", self.lease_start));
        s.push_str(&format!("lease_end={}\n", self.lease_end));
        s.push_str(&format!("max_leases={}\n", self.max_leases));
        s.push_str(&format!("dns={}\n", self.dns));
        for f in &self.forwards {
            s.push_str(&format!("forward={}\n", f.text()));
        }
        s
    }

    /// Rules appended to the `NOVA_ROUTER_POST` NAT chain.
    pub fn nat_post_rules(&self) -> Vec<Vec<String>> {
        vec![vec![
            "-A".into(),
            "NOVA_ROUTER_POST".into(),
            "-o".into(),
            self.upstream.clone(),
            "-j".into(),
            "MASQUERADE".into(),
        ]]
    }

    /// Rules appended to the `NOVA_ROUTER_PRE` NAT chain (port forwards).
    pub fn nat_pre_rules(&self) -> Vec<Vec<String>> {
        let mut v = Vec::new();
        for f in &self.forwards {
            v.push(vec![
                "-A".into(),
                "NOVA_ROUTER_PRE".into(),
                "-i".into(),
                self.downstream.clone(),
                "-p".into(),
                f.proto.clone(),
                "--dport".into(),
                f.ext_port.to_string(),
                "-j".into(),
                "DNAT".into(),
                "--to-destination".into(),
                format!("{}:{}", f.dst_ip, f.dst_port),
            ]);
        }
        v
    }

    /// Rules appended to the `NOVA_ROUTER_FWD` FORWARD chain.
    pub fn filter_rules(&self) -> Vec<Vec<String>> {
        let mut v = vec![
            vec![
                "-A".into(),
                "NOVA_ROUTER_FWD".into(),
                "-i".into(),
                self.downstream.clone(),
                "-o".into(),
                self.upstream.clone(),
                "-j".into(),
                "ACCEPT".into(),
            ],
            vec![
                "-A".into(),
                "NOVA_ROUTER_FWD".into(),
                "-i".into(),
                self.upstream.clone(),
                "-o".into(),
                self.downstream.clone(),
                "-m".into(),
                "conntrack".into(),
                "--ctstate".into(),
                "RELATED,ESTABLISHED".into(),
                "-j".into(),
                "ACCEPT".into(),
            ],
        ];
        for f in &self.forwards {
            v.push(vec![
                "-A".into(),
                "NOVA_ROUTER_FWD".into(),
                "-i".into(),
                self.downstream.clone(),
                "-o".into(),
                self.downstream.clone(),
                "-p".into(),
                f.proto.clone(),
                "-d".into(),
                f.dst_ip.clone(),
                "--dport".into(),
                f.dst_port.to_string(),
                "-j".into(),
                "ACCEPT".into(),
            ]);
        }
        v
    }

    /// BusyBox `udhcpd` configuration for the downstream pool.
    pub fn render_udhcpd(&self) -> String {
        format!(
            "start {}\nend {}\ninterface {}\nmax_leases {}\nopt dns {}\nopt router {}\noption subnet {}\nlease_file /run/udhcpd.leases\npidfile /run/udhcpd.pid\n",
            self.lease_start,
            self.lease_end,
            self.downstream,
            self.max_leases,
            self.dns,
            self.downstream_ip,
            self.subnet
        )
    }
}

/// Static iptables chains owned by the router; useful for cleanup.
pub const CHAINS: [(&str, &str); 3] = [
    ("nat", "NOVA_ROUTER_POST"),
    ("nat", "NOVA_ROUTER_PRE"),
    ("filter", "NOVA_ROUTER_FWD"),
];

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Lease {
    pub mac: String,
    pub ip: String,
    pub hostname: String,
}

fn mac_token(tok: &str) -> Option<String> {
    let t = tok.trim_matches(|c| c == ',' || c == ';');
    if t.len() == 17
        && t.as_bytes()
            .iter()
            .enumerate()
            .all(|(i, b)| if i % 3 == 2 { *b == b':' } else { b.is_ascii_hexdigit() })
    {
        return Some(t.to_ascii_lowercase());
    }
    if t.len() == 12 && t.bytes().all(|b| b.is_ascii_hexdigit()) {
        let u = t.to_ascii_lowercase();
        return Some(format!(
            "{}:{}:{}:{}:{}:{}",
            &u[0..2],
            &u[2..4],
            &u[4..6],
            &u[6..8],
            &u[8..10],
            &u[10..12]
        ));
    }
    None
}

/// Parse BusyBox `udhcpd.leases`-style text into unique client entries.
/// The parser is token based because BusyBox versions vary between one-line
/// and multi-line lease layouts.
pub fn parse_leases(text: &str) -> Vec<Lease> {
    let toks: Vec<&str> = text.split_whitespace().collect();
    let mut out: Vec<Lease> = Vec::new();
    let mut i = 0;
    while i + 1 < toks.len() {
        if let Some(mac) = mac_token(toks[i]) {
            let mut ip_idx = None;
            for j in i + 1..(i + 4).min(toks.len()) {
                if Ipv4Addr::from_str(toks[j]).is_ok() {
                    ip_idx = Some(j);
                    break;
                }
            }
            if let Some(j) = ip_idx {
                let mut host = String::new();
                if j + 1 < toks.len() {
                    let h = toks[j + 1].trim_matches('"');
                    if mac_token(h).is_none()
                        && Ipv4Addr::from_str(h).is_err()
                        && !h.starts_with("0x")
                        && h.bytes().all(|b| b >= 0x20 && b < 0x7f)
                        && h != "*"
                    {
                        host = h.chars().take(64).collect();
                    }
                }
                if let Some(existing) = out.iter_mut().find(|l| l.mac == mac) {
                    existing.ip = toks[j].into();
                    if !host.is_empty() {
                        existing.hostname = host;
                    }
                } else {
                    out.push(Lease {
                        mac,
                        ip: toks[j].into(),
                        hostname: host,
                    });
                }
                i = j;
            }
        }
        i += 1;
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn default_config_is_valid() {
        let c = Config::default();
        assert!(c.validate().is_ok());
        assert_eq!(c.upstream, "wlan0");
        assert_eq!(c.downstream, "usb0");
    }

    #[test]
    fn round_trip_config_with_forward() {
        let mut c = Config::default();
        c.enabled = true;
        c.forward_parse("tcp:8080:192.168.42.2:80").unwrap();
        let text = c.to_text();
        let p = Config::parse(&text).unwrap();
        assert_eq!(p, c);
        assert_eq!(p.forwards[0].ext_port, 8080);
        assert_eq!(p.forwards[0].dst_ip, "192.168.42.2");
    }

    impl Config {
        fn forward_parse(&mut self, s: &str) -> Result<(), String> {
            self.forwards.push(PortForward::parse(s)?);
            Ok(())
        }
    }

    #[test]
    fn rejects_bad_interface_and_forward() {
        let mut c = Config::default();
        c.upstream = "bad iface".into();
        assert!(c.validate().is_err());
        assert!(PortForward::parse("icmp:1:192.168.42.2:2").is_err());
        assert!(PortForward::parse("tcp:0:192.168.42.2:80").is_err());
        assert!(PortForward::parse("tcp:80:999.1.1.1:80").is_err());
    }

    #[test]
    fn plan_contains_nat_and_forward_rules() {
        let mut c = Config::default();
        c.forwards.push(PortForward::parse("tcp:8080:192.168.42.2:80").unwrap());
        let post = c.nat_post_rules();
        assert!(post[0].contains(&"MASQUERADE".to_string()));
        assert!(post[0].contains(&"wlan0".to_string()));
        let pre = c.nat_pre_rules();
        assert!(pre[0].contains(&"DNAT".to_string()));
        assert!(pre[0].contains(&"8080".to_string()));
        assert!(pre[0].contains(&"192.168.42.2:80".to_string()));
        let fwd = c.filter_rules();
        assert!(fwd.iter().any(|r| r.contains(&"RELATED,ESTABLISHED".to_string())));
        assert!(fwd.iter().any(|r| r.contains(&"8080".to_string()) == false
            && r.contains(&"80".to_string())
            && r.contains(&"192.168.42.2".to_string())));
    }

    #[test]
    fn udhcpd_config_uses_interfaces_and_range() {
        let c = Config::default();
        let u = c.render_udhcpd();
        assert!(u.contains("interface usb0"));
        assert!(u.contains("start 192.168.42.2"));
        assert!(u.contains("end 192.168.42.50"));
        assert!(u.contains("opt router 192.168.42.1"));
        assert!(u.contains("opt dns 1.1.1.1"));
    }

    #[test]
    fn parses_busybox_lease_lines() {
        let text = "00000000 02:11:22:33:44:55 192.168.42.2 laptop 0x0\n\
                    00000001 02:aa:bb:cc:dd:ee 192.168.42.3 phone\n";
        let leases = parse_leases(text);
        assert_eq!(leases.len(), 2);
        assert_eq!(leases[0].mac, "02:11:22:33:44:55");
        assert_eq!(leases[0].ip, "192.168.42.2");
        assert_eq!(leases[0].hostname, "laptop");
        assert_eq!(leases[1].ip, "192.168.42.3");
    }

    #[test]
    fn parses_colonless_mac_leases() {
        let text = "00000000 021122334455 192.168.42.2 *\n";
        let leases = parse_leases(text);
        assert_eq!(leases.len(), 1);
        assert_eq!(leases[0].mac, "02:11:22:33:44:55");
        assert_eq!(leases[0].hostname, "");
    }
}
