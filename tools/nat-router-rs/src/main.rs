//! `nova-router` — OS-native NAT router daemon for LinuxViolet.
//!
//! Hardware path implemented here:
//!   upstream   = wlan0 (existing Wi-Fi STA connection)
//!   downstream = usb0  (USB RNDIS gadget, 192.168.42.1/24)
//!   NAT        = Linux netfilter legacy iptables + ip_forward
//!   DHCP/DNS   = BusyBox udhcpd on the downstream interface
//!
//! The QEAPP `org.novalinux.natrouter` is the touch UI inside the QEAF
//! sandbox; it talks to this daemon over 127.0.0.1:8099 (ABI v9 outbound TCP).

use nat_router::{parse_leases, Config, CHAINS};
use std::fs;
use std::io::{Read, Write};
use std::net::{Ipv4Addr, SocketAddr, TcpListener, TcpStream};
use std::path::Path;
use std::process::Command;
use std::str::FromStr;
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

const CONF: &str = "/opt/state/nat_router.conf";
const PREV_FORWARD: &str = "/opt/state/nat_router.prev_ip_forward";
const UDHCPD_CONF: &str = "/run/udhcpd.conf";
const UDHCPD_PID: &str = "/run/udhcpd.pid";
const LEASES: &str = "/run/udhcpd.leases";
const IPTABLES: &str = "/usr/sbin/iptables-legacy";
const IP: &str = "/sbin/ip";
const CONTROL_ADDR: &str = "127.0.0.1:8099";

struct State {
    cfg: Config,
    applied: bool,
    error: String,
}

fn trim(s: String) -> String {
    s.trim().to_string()
}

fn run(program: &str, args: &[&str]) -> Result<String, String> {
    let out = Command::new(program)
        .args(args)
        .output()
        .map_err(|e| format!("{program}: {e}"))?;
    let stdout = String::from_utf8_lossy(&out.stdout).to_string();
    if out.status.success() {
        Ok(trim(stdout))
    } else {
        let stderr = String::from_utf8_lossy(&out.stderr).trim().to_string();
        Err(format!(
            "{program} {}: {}",
            args.join(" "),
            if stderr.is_empty() {
                format!("exit {:?}", out.status.code())
            } else {
                stderr
            }
        ))
    }
}

fn ipt(args: &[&str]) -> Result<String, String> {
    let bin = if Path::new(IPTABLES).exists() {
        IPTABLES
    } else {
        "iptables-legacy"
    };
    run(bin, args)
}

fn ipt_ignore(args: &[&str]) {
    let _ = ipt(args);
}

fn vec_refs(v: &[String]) -> Vec<&str> {
    v.iter().map(|s| s.as_str()).collect()
}

fn load_config() -> Config {
    fs::read_to_string(CONF)
        .ok()
        .and_then(|t| Config::parse(&t).ok())
        .unwrap_or_default()
}

fn save_config(cfg: &Config) {
    let text = cfg.to_text();
    let tmp = format!("{CONF}.tmp");
    if fs::write(&tmp, text).is_ok() {
        let _ = fs::rename(&tmp, CONF);
    }
}

fn iface_exists(name: &str) -> bool {
    Path::new(&format!("/sys/class/net/{name}")).exists()
}

fn iface_state(name: &str) -> String {
    fs::read_to_string(format!("/sys/class/net/{name}/operstate"))
        .map(|s| s.trim().to_string())
        .unwrap_or_else(|_| "missing".into())
}

fn iface_ipv4(name: &str) -> String {
    if let Ok(out) = run(IP, &["-4", "-o", "addr", "show", "dev", name]) {
        for tok in out.split_whitespace() {
            if tok.contains('.') && tok.contains('/') {
                return tok.split('/').next().unwrap_or("").to_string();
            }
        }
    }
    String::new()
}

fn iface_bytes(name: &str) -> (u64, u64) {
    if let Ok(s) = fs::read_to_string("/proc/net/dev") {
        for line in s.lines() {
            let Some((ifname, rest)) = line.split_once(':') else {
                continue;
            };
            if ifname.trim() != name {
                continue;
            }
            let nums: Vec<u64> = rest
                .split_whitespace()
                .filter_map(|x| x.parse().ok())
                .collect();
            if nums.len() >= 9 {
                return (nums[0], nums[8]);
            }
        }
    }
    (0, 0)
}

fn default_upstream_dns(cfg: &Config) -> String {
    if let Ok(s) = fs::read_to_string("/etc/resolv.conf") {
        for line in s.lines() {
            let line = line.trim();
            if let Some(rest) = line.strip_prefix("nameserver") {
                let ip = rest.trim().split_whitespace().next().unwrap_or("");
                if Ipv4Addr::from_str(ip).is_ok() {
                    return ip.to_string();
                }
            }
        }
    }
    cfg.dns.clone()
}

fn ensure_udhcpd(cfg: &Config) {
    let text = cfg.render_udhcpd();
    let _ = fs::write(UDHCPD_CONF, &text);
    let alive = fs::read_to_string(UDHCPD_PID)
        .ok()
        .and_then(|s| s.trim().parse::<u32>().ok())
        .map(|pid| Path::new(&format!("/proc/{pid}")).exists())
        .unwrap_or(false);
    if alive {
        return;
    }
    // Existing OS init starts udhcpd for the USB tether; if it is absent
    // (e.g. after a crash) start the same BusyBox applet.
    let _ = Command::new("/bin/busybox-extras")
        .args(["udhcpd", UDHCPD_CONF])
        .spawn();
    thread::sleep(Duration::from_millis(120));
}

fn clear_chains() {
    for (table, chain) in CHAINS {
        match table {
            "nat" => {
                ipt_ignore(&["-t", "nat", "-D", "POSTROUTING", "-j", chain]);
                ipt_ignore(&["-t", "nat", "-D", "PREROUTING", "-j", chain]);
                ipt_ignore(&["-t", "nat", "-F", chain]);
                ipt_ignore(&["-t", "nat", "-X", chain]);
            }
            _ => {
                ipt_ignore(&["-D", "FORWARD", "-j", chain]);
                ipt_ignore(&["-F", chain]);
                ipt_ignore(&["-X", chain]);
            }
        }
    }
}

fn ensure_chain(table: &str, chain: &str) {
    let targs = ["-t", table, "-N", chain];
    let _ = ipt(&targs);
    let _ = ipt(&["-t", table, "-F", chain]);
}

fn ensure_jump(table: &str, parent: &str, chain: &str) -> Result<(), String> {
    match ipt(&["-t", table, "-C", parent, "-j", chain]) {
        Ok(_) => Ok(()),
        Err(_) => ipt(&["-t", table, "-A", parent, "-j", chain]).map(|_| ()),
    }
}

fn save_prev_forward() {
    if !Path::new(PREV_FORWARD).exists() {
        if let Ok(v) = fs::read_to_string("/proc/sys/net/ipv4/ip_forward") {
            let _ = fs::write(PREV_FORWARD, v.trim());
        }
    }
}

fn restore_forward() {
    if let Ok(v) = fs::read_to_string(PREV_FORWARD) {
        let v = v.trim();
        if v == "0" || v == "1" {
            let _ = fs::write("/proc/sys/net/ipv4/ip_forward", format!("{v}\n"));
        }
        let _ = fs::remove_file(PREV_FORWARD);
    }
}

fn apply(cfg: &Config) -> Result<(), String> {
    cfg.validate()?;
    if !iface_exists(&cfg.upstream) {
        return Err(format!(
            "upstream {} not found (connect Wi-Fi first)",
            cfg.upstream
        ));
    }
    if !iface_exists(&cfg.downstream) {
        return Err(format!(
            "downstream {} not found (USB must be in tether/RNDIS mode)",
            cfg.downstream
        ));
    }
    let _ = run(IP, &["link", "set", "dev", &cfg.downstream, "up"]);
    let addr = format!("{}/24", cfg.downstream_ip);
    let _ = run(IP, &["addr", "add", &addr, "dev", &cfg.downstream]);
    let mut dns_cfg = cfg.clone();
    dns_cfg.dns = default_upstream_dns(cfg);
    ensure_udhcpd(&dns_cfg);

    save_prev_forward();
    fs::write("/proc/sys/net/ipv4/ip_forward", "1\n")
        .map_err(|e| format!("enable ip_forward: {e}"))?;

    clear_chains();
    ensure_chain("nat", "NOVA_ROUTER_POST");
    ensure_chain("nat", "NOVA_ROUTER_PRE");
    ensure_chain("filter", "NOVA_ROUTER_FWD");
    for r in cfg.nat_post_rules() {
        let refs = vec_refs(&r);
        let mut args = vec!["-t", "nat"];
        args.extend(refs);
        ipt(&args)?;
    }
    for r in cfg.nat_pre_rules() {
        let refs = vec_refs(&r);
        let mut args = vec!["-t", "nat"];
        args.extend(refs);
        ipt(&args)?;
    }
    for r in cfg.filter_rules() {
        let refs = vec_refs(&r);
        ipt(&refs)?;
    }
    ensure_jump("nat", "POSTROUTING", "NOVA_ROUTER_POST")?;
    ensure_jump("nat", "PREROUTING", "NOVA_ROUTER_PRE")?;
    ensure_jump("filter", "FORWARD", "NOVA_ROUTER_FWD")?;
    Ok(())
}

fn stop() {
    clear_chains();
    restore_forward();
}

fn now_secs() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}

fn status_text(st: &State) -> String {
    let cfg = &st.cfg;
    let (rx, tx) = iface_bytes(&cfg.downstream);
    let (urx, utx) = iface_bytes(&cfg.upstream);
    let mut s = String::new();
    s.push_str("NOVA-ROUTER 1\n");
    s.push_str(&format!("enabled={}\n", if cfg.enabled { 1 } else { 0 }));
    s.push_str(&format!("applied={}\n", if st.applied { 1 } else { 0 }));
    s.push_str(&format!("error={}\n", if st.error.is_empty() { "-" } else { &st.error }));
    s.push_str(&format!("upstream={}\n", cfg.upstream));
    s.push_str(&format!("upstream_state={}\n", iface_state(&cfg.upstream)));
    s.push_str(&format!("upstream_ip={}\n", iface_ipv4(&cfg.upstream)));
    s.push_str(&format!("upstream_rx={urx}\nupstream_tx={utx}\n"));
    s.push_str(&format!("downstream={}\n", cfg.downstream));
    s.push_str(&format!("downstream_state={}\n", iface_state(&cfg.downstream)));
    s.push_str(&format!("downstream_ip={}\n", cfg.downstream_ip));
    s.push_str(&format!("downstream_rx={rx}\ndownstream_tx={tx}\n"));
    s.push_str(&format!("gateway={}\n", cfg.downstream_ip));
    s.push_str(&format!("dns={}\n", default_upstream_dns(cfg)));
    s.push_str(&format!("max_leases={}\n", cfg.max_leases));
    s.push_str(&format!("forward_count={}\n", cfg.forwards.len()));
    for f in &cfg.forwards {
        s.push_str(&format!("forward={}\n", f.text()));
    }
    let leases = fs::read_to_string(LEASES)
        .map(|t| parse_leases(&t))
        .unwrap_or_default();
    s.push_str(&format!("lease_count={}\n", leases.len()));
    for l in leases.iter().take(32) {
        s.push_str(&format!("lease={}|{}|{}\n", l.mac, l.ip, l.hostname));
    }
    s.push_str(&format!("uptime={}\n", now_secs()));
    s.push_str("END\n");
    s
}

fn handle_command(st: &mut State, cmd: &str) -> String {
    let cmd = cmd.trim().to_ascii_uppercase();
    match cmd.as_str() {
        "STATUS" | "PING" => {}
        "START" => {
            st.cfg.enabled = true;
            save_config(&st.cfg);
            match apply(&st.cfg) {
                Ok(()) => {
                    st.applied = true;
                    st.error.clear();
                }
                Err(e) => {
                    st.applied = false;
                    st.error = e;
                }
            }
        }
        "STOP" => {
            st.cfg.enabled = false;
            save_config(&st.cfg);
            stop();
            st.applied = false;
            st.error.clear();
        }
        "RELOAD" => {
            let cfg = load_config();
            st.cfg = cfg;
            if st.cfg.enabled {
                match apply(&st.cfg) {
                    Ok(()) => {
                        st.applied = true;
                        st.error.clear();
                    }
                    Err(e) => {
                        st.applied = false;
                        st.error = e;
                    }
                }
            }
        }
        _ => return "ERROR unknown-command\nEND\n".into(),
    }
    status_text(st)
}

fn handle_client(mut stream: TcpStream, state: Arc<Mutex<State>>) {
    let _ = stream.set_read_timeout(Some(Duration::from_secs(2)));
    let _ = stream.set_write_timeout(Some(Duration::from_secs(2)));
    let mut buf = [0u8; 64];
    let n = match stream.read(&mut buf) {
        Ok(n) if n > 0 => n,
        _ => return,
    };
    let cmd = String::from_utf8_lossy(&buf[..n]);
    let reply = {
        let mut st = state.lock().unwrap();
        handle_command(&mut st, &cmd)
    };
    let _ = stream.write_all(reply.as_bytes());
}

fn client(command: &str) -> Result<String, String> {
    let addr: SocketAddr = CONTROL_ADDR.parse().map_err(|e| format!("{e}"))?;
    let mut s = TcpStream::connect_timeout(&addr, Duration::from_secs(2))
        .map_err(|e| format!("nova-router daemon not reachable: {e}"))?;
    let _ = s.set_read_timeout(Some(Duration::from_secs(3)));
    s.write_all(command.as_bytes()).map_err(|e| e.to_string())?;
    s.write_all(b"\n").map_err(|e| e.to_string())?;
    let mut out = String::new();
    s.read_to_string(&mut out).map_err(|e| e.to_string())?;
    Ok(out)
}

fn daemon() -> i32 {
    let cfg = load_config();
    let state = Arc::new(Mutex::new(State {
        cfg,
        applied: false,
        error: String::new(),
    }));
    // Reconcile immediately if the user previously enabled the router.
    {
        let mut st = state.lock().unwrap();
        if st.cfg.enabled {
            match apply(&st.cfg) {
                Ok(()) => {
                    st.applied = true;
                    st.error.clear();
                }
                Err(e) => {
                    st.applied = false;
                    st.error = e;
                }
            }
        } else {
            stop();
        }
    }
    let listener = match TcpListener::bind(CONTROL_ADDR) {
        Ok(l) => l,
        Err(e) => {
            eprintln!("nova-router: bind {CONTROL_ADDR}: {e}");
            return 1;
        }
    };
    {
        let st = state.clone();
        thread::spawn(move || {
            for conn in listener.incoming() {
                match conn {
                    Ok(s) => {
                        let st = st.clone();
                        thread::spawn(move || handle_client(s, st));
                    }
                    Err(_) => thread::sleep(Duration::from_millis(100)),
                }
            }
        });
    }
    eprintln!("nova-router: control on {CONTROL_ADDR}");
    let mut last_reconcile = Instant::now();
    loop {
        thread::sleep(Duration::from_secs(1));
        let due = last_reconcile.elapsed() > Duration::from_secs(4);
        if due {
            last_reconcile = Instant::now();
            let mut st = state.lock().unwrap();
            if st.cfg.enabled && !st.applied {
                match apply(&st.cfg) {
                    Ok(()) => {
                        st.applied = true;
                        st.error.clear();
                    }
                    Err(e) => st.error = e,
                }
            }
        }
    }
}

fn print_status_direct() -> i32 {
    let cfg = load_config();
    let st = State {
        cfg,
        applied: false,
        error: String::new(),
    };
    print!("{}", status_text(&st));
    0
}

fn main() {
    let cmd = std::env::args().nth(1).unwrap_or_else(|| "status".into());
    match cmd.as_str() {
        "daemon" => std::process::exit(daemon()),
        "status" => match client("STATUS") {
            Ok(s) => print!("{s}"),
            Err(_) => std::process::exit(print_status_direct()),
        },
        "start" | "stop" | "reload" => match client(&cmd.to_ascii_uppercase()) {
            Ok(s) => {
                print!("{s}");
                if s.contains("error=-") || s.starts_with("ERROR") {
                    std::process::exit(0);
                }
                std::process::exit(0);
            }
            Err(e) => {
                eprintln!("{e}");
                if cmd == "start" {
                    let mut cfg = load_config();
                    cfg.enabled = true;
                    save_config(&cfg);
                    match apply(&cfg) {
                        Ok(()) => {
                            println!("applied (daemon not running)");
                            std::process::exit(0);
                        }
                        Err(e) => {
                            eprintln!("apply failed: {e}");
                            std::process::exit(1);
                        }
                    }
                } else {
                    std::process::exit(1);
                }
            }
        },
        "apply" => {
            let cfg = load_config();
            match apply(&cfg) {
                Ok(()) => {
                    println!("applied");
                    std::process::exit(0);
                }
                Err(e) => {
                    eprintln!("apply failed: {e}");
                    std::process::exit(1);
                }
            }
        }
        "-h" | "--help" | "help" => {
            println!("usage: nova-router daemon|status|start|stop|reload|apply");
            std::process::exit(0);
        }
        _ => {
            eprintln!("unknown command: {cmd}");
            std::process::exit(2);
        }
    }
}
