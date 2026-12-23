//! `nova-drives` - NovaLinux systems-programming bridge for violet drivers,
//! firmware images and protocol codecs.

use std::io::{self, BufRead, Write};
use std::path::Path;

use nova_drives::{firmware, hal, json, models, protocols};

fn usage() -> &'static str {
    "nova-drives [--json] <command> [args]\n\
\n\
Commands:\n\
  hal                                  read-only 27-feature driver census (drv-hal + Linux probe)\n\
  fw manifest                          violet firmware inventory\n\
  fw inspect <file>                    inspect ELF/MDT/BDF firmware image\n\
  fw verify <file.mdt>                 verify split image segments .b00.. .bNN\n\
  gnss <line> [...]                    parse NMEA GGA/RMC sentences\n\
  sms decode <pdu-hex>                 decode SMS-DELIVER PDU\n\
  sms encode <dest> <text...>          encode SMS-SUBMIT PDU to hex\n\
  ir <nec|rc5|samsung> <addr> <cmd> [toggle]  encode consumer-IR pattern\n\
  qmi <hex>                            decode QMI header/TLVs\n\
  battery [mv ma [dt_ms [capacity_mah]]]  battery model or live sysfs\n\
  charger <temp_c> [usb_type]          SMB5 JEITA/thermal policy\n\
  rotation <gx> <gy> [auto=1]          orientation policy from gravity (mg)\n\
  cpufreq <big|little> <khz> [temp_c]  OPP selection / thermal ceiling\n\
  storage                              eMMC CID/CSD from sysfs\n\
  restart-reason <magic>               decode IMEM boot reason magic\n\
  serve                                line-oriented JSON request/response server\n\
  version                              print API/CLI version\n\
\n\
Environment: NOVA_DRIVES_ROOT overrides the sysfs/proc root (tests/diagnostics).\n"
}

fn parse_u32(s: &str) -> Result<u32, String> {
    if let Some(hex) = s.strip_prefix("0x").or_else(|| s.strip_prefix("0X")) {
        u32::from_str_radix(hex, 16).map_err(|_| format!("invalid number: {s}"))
    } else {
        s.parse::<u32>().map_err(|_| format!("invalid number: {s}"))
    }
}

fn parse_i32(s: &str) -> Result<i32, String> {
    if let Some(hex) = s.strip_prefix("0x").or_else(|| s.strip_prefix("0X")) {
        u32::from_str_radix(hex, 16)
            .map(|v| v as i32)
            .map_err(|_| format!("invalid number: {s}"))
    } else {
        s.parse::<i32>().map_err(|_| format!("invalid number: {s}"))
    }
}

fn manifest_text() -> String {
    let mut out = String::from("name\tsource\tmount\trequired\tpurpose\n");
    for e in firmware::manifest_entries() {
        out.push_str(&format!(
            "{}\t{}\t{}\t{}\t{}\n",
            e.name,
            e.source,
            e.mount,
            if e.required { "required" } else { "optional" },
            e.purpose
        ));
    }
    out
}

fn manifest_json() -> String {
    let mut out = String::from("{\"firmware\":[");
    for (i, e) in firmware::manifest_entries().iter().enumerate() {
        if i > 0 {
            out.push(',');
        }
        out.push_str(&format!(
            "{{\"name\":{},\"source\":{},\"mount\":{},\"required\":{},\"purpose\":{}}}",
            json::s(e.name),
            json::s(e.source),
            json::s(e.mount),
            json::b(e.required),
            json::s(e.purpose)
        ));
    }
    out.push_str("]}");
    out
}

/// Execute one command and return `(text, json)`.
fn run(parts: &[String]) -> Result<(String, String), String> {
    if parts.is_empty() {
        return Err("missing command (try help)".into());
    }
    match parts[0].as_str() {
        "help" | "--help" | "-h" => Ok((usage().to_string(), "{\"usage\":\"nova-drives\"}".into())),
        "version" | "--version" => Ok((
            format!("nova-drives {} (drv-os API v1)\n", env!("CARGO_PKG_VERSION")),
            format!("{{\"version\":{},\"api_version\":1}}", json::s(env!("CARGO_PKG_VERSION"))),
        )),
        "hal" => {
            let entries = hal::census();
            Ok((hal::report_text(&entries), hal::report_json(&entries)))
        }
        "fw" => {
            let sub = parts.get(1).map(String::as_str).ok_or("fw requires manifest|inspect|verify")?;
            match sub {
                "manifest" | "list" => Ok((manifest_text(), manifest_json())),
                "inspect" => {
                    let path = parts.get(2).ok_or("fw inspect requires a file path")?;
                    let info = firmware::inspect_path(Path::new(path))?;
                    Ok((firmware::info_text(&info), firmware::info_json(&info)))
                }
                "verify" => {
                    let path = parts.get(2).ok_or("fw verify requires a .mdt path")?;
                    let rep = firmware::verify_mdt_path(Path::new(path))?;
                    let mut text = format!(
                        "path={} ok={} segments={}\n",
                        rep.path, rep.ok, rep.segments
                    );
                    for i in &rep.issues {
                        text.push_str(&format!("issue={i}\n"));
                    }
                    let issues: Vec<String> = rep.issues.iter().map(|v| json::s(v)).collect();
                    let j = format!(
                        "{{\"path\":{},\"ok\":{},\"segments\":{},\"issues\":[{}]}}",
                        json::s(&rep.path),
                        json::b(rep.ok),
                        rep.segments,
                        issues.join(",")
                    );
                    Ok((text, j))
                }
                _ => Err(format!("unknown fw subcommand: {sub}")),
            }
        }
        "gnss" => {
            if parts.len() < 2 {
                return Err("gnss requires one or more NMEA lines".into());
            }
            let lines: Vec<String> = parts[1..].to_vec();
            let r = protocols::gnss_parse(&lines)?;
            Ok((protocols::gnss_text(&r), protocols::gnss_json(&r)))
        }
        "sms" => {
            let sub = parts.get(1).map(String::as_str).ok_or("sms requires decode|encode")?;
            match sub {
                "decode" => {
                    let hex: String = parts[2..].join("");
                    let r = protocols::sms_decode_hex(&hex)?;
                    Ok((protocols::sms_text(&r), protocols::sms_json(&r)))
                }
                "encode" => {
                    if parts.len() < 4 {
                        return Err("sms encode requires <dest> <text>".into());
                    }
                    let dest = &parts[2];
                    let text = parts[3..].join(" ");
                    let hex = protocols::sms_encode_hex(dest, &text, 0)?;
                    let text_out = format!("pdu_hex={hex}\n");
                    let j = format!("{{\"pdu_hex\":{}}}", json::s(&hex));
                    Ok((text_out, j))
                }
                _ => Err(format!("unknown sms subcommand: {sub}")),
            }
        }
        "ir" => {
            if parts.len() < 4 {
                return Err("ir requires <nec|rc5|samsung> <addr> <cmd> [toggle]".into());
            }
            let proto = &parts[1];
            let addr = parse_u32(&parts[2])? as u8;
            let cmd = parse_u32(&parts[3])? as u8;
            let toggle = parts.get(4).map(|s| s == "1" || s == "true").unwrap_or(false);
            let r = protocols::ir_encode(proto, addr, cmd, toggle)?;
            Ok((protocols::ir_text(&r), protocols::ir_json(&r)))
        }
        "net-scan" => {
            let (ok, error, networks) =
                nova_drives::modem::network_scan().map_err(|e| format!("net-scan: {e:?}"))?;
            let mut text = format!("NAS scan ok={ok} error=0x{error:04x}\n");
            for (plmn, status) in &networks {
                text.push_str(&format!("  plmn={plmn} status={status}\n"));
            }
            if networks.is_empty() {
                text.push_str("  no network listed\n");
            }
            Ok((text, format!("{{\"ok\":{ok},\"error\":{error}}}")))
        }
        "net-register" => {
            let plmn = parts.get(2).ok_or("modem net-register <mcc><mnc>")?;
            let digits: String = plmn.chars().filter(|c| c.is_ascii_digit()).collect();
            if digits.len() < 5 {
                return Err("plmn needs 5 or 6 digits, e.g. 452001".into());
            }
            let (mcc, mnc) = digits.split_at(3);
            let (ok, error) = nova_drives::modem::register_network(mcc, mnc, true)
                .map_err(|e| format!("net-register: {e:?}"))?;
            Ok((
                format!("NAS manual register mcc={mcc} mnc={mnc} ok={ok} error=0x{error:04x}\n"),
                format!("{{\"ok\":{ok},\"error\":{error}}}"),
            ))
        }
        "qmi" => {
            let hex = parts[1..].join("");
            if hex.is_empty() {
                return Err("qmi requires hex bytes".into());
            }
            let r = protocols::qmi_inspect_hex(&hex)?;
            Ok((protocols::qmi_text(&r), protocols::qmi_json(&r)))
        }
        "battery" => {
            let r = if parts.len() == 1 {
                models::battery_from_sysfs()?
            } else if parts.len() >= 3 {
                let mv = parse_u32(&parts[1])?.min(u16::MAX as u32) as u16;
                let ma = parse_i32(&parts[2])?;
                let dt = parts.get(3).map(|s| parse_u32(s)).transpose()?.unwrap_or(1000);
                let cap = parts.get(4).map(|s| parse_u32(s)).transpose()?.unwrap_or(4000);
                models::battery_from_measurement(mv, ma, dt, cap)
            } else {
                return Err("battery expects either no args (sysfs) or <mv> <ma> [dt_ms] [capacity_mah]".into());
            };
            Ok((models::battery_text(&r), models::battery_json(&r)))
        }
        "charger" => {
            let temp_c = parse_i32(parts.get(1).ok_or("charger requires <temp_c> [usb_type]")?)?;
            let usb = parts.get(2).map(String::as_str).unwrap_or("dcp");
            let r = models::charger_policy(temp_c, usb);
            Ok((models::charger_text(&r), models::charger_json(&r)))
        }
        "rotation" => {
            if parts.len() < 3 {
                return Err("rotation requires <gx> <gy> [auto]".into());
            }
            let gx = parse_i32(&parts[1])?;
            let gy = parse_i32(&parts[2])?;
            let auto = parts.get(3).map(|s| s != "0" && s != "false").unwrap_or(true);
            let r = models::rotation_decide(gx, gy, auto);
            Ok((models::rotation_text(&r), models::rotation_json(&r)))
        }
        "modem" => {
            #[cfg(unix)]
            {
                modem_cmd(&parts)
            }
            #[cfg(not(unix))]
            {
                Err("modem requires a Linux target".to_string())
            }
        }
        "sensors" => {
            #[cfg(unix)]
            {
                sensors_cmd(&parts)
            }
            #[cfg(not(unix))]
            {
                Err("sensors requires a Linux target".to_string())
            }
        }
        "cpufreq" => {
            if parts.len() < 3 {
                return Err("cpufreq requires <big|little> <khz> [temp_c]".into());
            }
            let big = match parts[1].as_str() {
                "big" | "gold" => true,
                "little" | "silver" | "small" => false,
                other => return Err(format!("unknown cluster: {other}")),
            };
            let want = parse_u32(&parts[2])?;
            let thermal = parts.get(3).map(|s| parse_i32(s)).transpose()?;
            let r = models::cpufreq_pick(big, want, thermal);
            Ok((models::cpufreq_text(&r), models::cpufreq_json(&r)))
        }
        "storage" => {
            let r = models::storage_from_sysfs()?;
            Ok((models::storage_text(&r), models::storage_json(&r)))
        }
        "restart-reason" => {
            let magic = parse_u32(parts.get(1).ok_or("restart-reason requires <magic>")?)?;
            let name = models::restart_reason(magic);
            Ok((
                format!("magic=0x{magic:08x} reason={name}\n"),
                format!("{{\"magic\":{},\"reason\":{}}}", magic, json::s(name)),
            ))
        }
        "serve" => Err("serve is handled by the top-level loop".into()),
        other => Err(format!("unknown command: {other}")),
    }
}

fn serve() -> i32 {
    let stdin = io::stdin();
    let mut stdout = io::stdout();
    for line in stdin.lock().lines() {
        let line = match line {
            Ok(l) => l,
            Err(_) => break,
        };
        let line = line.trim();
        if line.is_empty() {
            continue;
        }
        let parts: Vec<String> = line.split_whitespace().map(String::from).collect();
        if parts[0] == "quit" || parts[0] == "exit" {
            let _ = writeln!(stdout, "{{\"ok\":true,\"bye\":true}}");
            let _ = stdout.flush();
            break;
        }
        let resp = match run(&parts) {
            Ok((_text, js)) => format!("{{\"ok\":true,\"result\":{js}}}"),
            Err(e) => format!("{{\"ok\":false,\"error\":{}}}", json::s(&e)),
        };
        let _ = writeln!(stdout, "{resp}");
        let _ = stdout.flush();
    }
    0
}

/// `sensors suid|stream|rotate`: talk to the Sensor Service on the ADSP.
#[cfg(unix)]
fn sensor_live(sub: &str, parts: &[String]) -> Result<(String, String), String> {
    use nova_drives::sensors::Session;
    use nova_drives::qrtr::Qrtr;
    use std::time::{Duration, Instant};

    let socket = Qrtr::open().map_err(|e| format!("qrtr socket: {e:?}"))?;
    let drives = socket
        .lookup(400, 1, Duration::from_millis(400))
        .map_err(|e| format!("lookup ssc: {e:?}"))?;
    if drives.is_empty() {
        return Err("sensor service not announced on QRTR".into());
    }
    let mut session = Session::open(Duration::from_millis(400))
        .map_err(|e| format!("open ssc: {e:?}"))?;

    match sub {
        "suid" => {
            let data_type = parts.get(2).map(String::as_str).unwrap_or("accel");
            let uid = session
                .lookup_suid(data_type)
                .map_err(|e| format!("suid {data_type}: {e:?}"))?;
            Ok((
                format!("{data_type} uid low=0x{:016x} high=0x{:016x}\n", uid.low, uid.high),
                format!("{{\"data_type\":\"{data_type}\",\"low\":{},\"high\":{}}}", uid.low, uid.high),
            ))
        }
        "provision" => {
            /* One session, one client: query the registry and every sensor of
             * interest before anything else touches the service. */
            let mut text = String::new();
            let deadline = Instant::now() + Duration::from_secs(4);
            session
                .request_registry("registry")
                .map_err(|e| format!("registry request: {e:?}"))?;
            let mut registry_seen = false;
            while Instant::now() < deadline && !registry_seen {
                if let Some(report) = session.next_report().map_err(|e| format!("{e:?}"))? {
                    for element in report.responses {
                        if element.msg_id != 768 {
                            continue;
                        }
                        if let Ok(suid) = drv_sensors::ssc_proto::decode_suid_response(&element.msg) {
                            text.push_str(&format!(
                                "registry response data_type={:?} uids={}\n",
                                suid.data_type,
                                suid.uids.len()
                            ));
                            for uid in &suid.uids {
                                text.push_str(&format!(
                                    "  uid low=0x{:016x} high=0x{:016x}\n",
                                    uid.low, uid.high
                                ));
                            }
                            if !suid.uids.is_empty() {
                                registry_seen = true;
                            }
                        }
                    }
                }
            }
            for data_type in ["accel", "gyro", "mag", "als", "prox"] {
                match session.lookup_suid(data_type) {
                    Ok(uid) => text.push_str(&format!(
                        "{data_type}: low=0x{:016x} high=0x{:016x}\n",
                        uid.low, uid.high
                    )),
                    Err(e) => text.push_str(&format!("{data_type}: {e:?}\n")),
                }
            }
            Ok((text, "{}".into()))
        }
        "registry" => {
            let seconds: u64 = parts.get(2).and_then(|s| s.parse().ok()).unwrap_or(3);
            session
                .request_registry("")
                .map_err(|e| format!("registry request: {e:?}"))?;
            let deadline = Instant::now() + Duration::from_secs(seconds);
            let mut text = String::new();
            while Instant::now() < deadline {
                if let Some(report) = session.next_report().map_err(|e| format!("{e:?}"))? {
                    for element in report.responses {
                        if element.msg_id != 768 {
                            continue;
                        }
                        let suid = match drv_sensors::ssc_proto::decode_suid_response(&element.msg) {
                            Ok(v) => v,
                            Err(_) => continue,
                        };
                        for uid in &suid.uids {
                            text.push_str(&format!(
                                "{} low=0x{:016x} high=0x{:016x}\n",
                                suid.data_type, uid.low, uid.high
                            ));
                        }
                    }
                }
            }
            Ok((text, "{}".into()))
        }
        "stream" => {
            let data_type = parts.get(2).map(String::as_str).unwrap_or("accel");
            let seconds: u64 = parts.get(3).and_then(|s| s.parse().ok()).unwrap_or(5);
            let rate: f32 = parts.get(4).and_then(|s| s.parse().ok()).unwrap_or(10.0);
            let uid = session
                .lookup_suid(data_type)
                .map_err(|e| format!("suid {data_type}: {e:?}"))?;
            session
                .enable_continuous(uid, rate)
                .map_err(|e| format!("enable {data_type}: {e:?}"))?;
            let deadline = Instant::now() + Duration::from_secs(seconds);
            let mut text = String::new();
            let mut count = 0;
            while Instant::now() < deadline {
                if let Some(report) = session.next_report().map_err(|e| format!("{e:?}"))? {
                    for element in report.responses {
                        if element.msg_id != 1025 {
                            continue;
                        }
                        let (xyz, accuracy) = match drv_sensors::ssc_proto::decode_xyz_response(&element.msg) {
                                Ok(v) => v,
                                Err(_) => continue,
                            };
                        text.push_str(&format!(
                            "t={} x={:.3} y={:.3} z={:.3} acc={}\n",
                            element.timestamp, xyz[0], xyz[1], xyz[2], accuracy
                        ));
                        count += 1;
                    }
                }
            }
            Ok((text, format!("{{\"samples\":{count}}}")))
        }
        "rotate" => {
            let seconds: u64 = parts.get(2).and_then(|s| s.parse().ok()).unwrap_or(30);
            let rate: f32 = parts.get(3).and_then(|s| s.parse().ok()).unwrap_or(10.0);
            let uid = session
                .lookup_suid("accel")
                .map_err(|e| format!("suid accel: {e:?}"))?;
            session
                .enable_continuous(uid, rate)
                .map_err(|e| format!("enable accel: {e:?}"))?;
            let mut policy = drv_sensors::OrientationPolicy::new();
            policy.set_auto_rotate(true);
            let deadline = Instant::now() + Duration::from_secs(seconds);
            let mut text = String::new();
            while Instant::now() < deadline {
                if let Some(report) = session.next_report().map_err(|e| format!("{e:?}"))? {
                    for element in report.responses {
                        if element.msg_id != 1025 {
                            continue;
                        }
                        let (xyz, _) = match drv_sensors::ssc_proto::decode_xyz_response(&element.msg) {
                            Ok(v) => v,
                            Err(_) => continue,
                        };
                        /* m/s^2 -> milli-g, screen axes */
                        let gx = (xyz[0] * 1000.0 / 9.80665) as i32;
                        let gy = (xyz[1] * 1000.0 / 9.80665) as i32;
                        policy.feed(gx, gy);
                        if let Some(orientation) = policy.poll() {
                            let deg = orientation.degrees();
                            std::fs::write("/opt/state/rotation", format!("{deg}\n")).ok();
                            text.push_str(&format!(
                                "gx={gx} gy={gy} -> {} ({deg})\n",
                                orientation.name()
                            ));
                        }
                    }
                }
            }
            Ok((text, "{\"ok\":true}".into()))
        }
        _ => Err(format!("unknown sensors subcommand: {sub}")),
    }
}

/// `sensors lookup|scan`: find the sensor service on the QRTR fabric.
#[cfg(unix)]
fn sensors_cmd(parts: &[String]) -> Result<(String, String), String> {
    use nova_drives::qrtr::{Qrtr, Server};
    use std::time::Duration;

    let sub = parts.get(1).map(String::as_str).unwrap_or("scan");
    let mut text = String::new();
    let mut json_servers = String::from("[");
    let mut first_item = true;

    let mut push = |text: &mut String, json_servers: &mut String, first: &mut bool, s: Server| {
        text.push_str(&format!(
            "service=0x{:04x} instance=0x{:04x} node={} port={} (0x{:x})\n",
            s.service, s.instance, s.node, s.port, s.port
        ));
        if !*first {
            json_servers.push(',');
        }
        *first = false;
        json_servers.push_str(&format!(
            "{{\"service\":{},\"instance\":{},\"node\":{},\"port\":{}}}",
            s.service, s.instance, s.node, s.port
        ));
    };

    let socket = Qrtr::open().map_err(|e| format!("qrtr socket: {e:?}"))?;
    let wait = Duration::from_millis(
        parts
            .last()
            .and_then(|s| s.parse::<u64>().ok())
            .filter(|_| parts.len() > 3)
            .unwrap_or(150),
    );

    match sub {
        "suid" | "stream" | "rotate" | "registry" | "provision" => return sensor_live(sub, parts),
        "lookup" => {
            let service = parse_u32(parts.get(2).ok_or("sensors lookup <service> [instance] [wait_ms]")?)?;
            let instance = match parts.get(3).map(String::as_str) {
                Some(v) if !v.is_empty() && v.chars().all(|c| c.is_ascii_digit() || c == 'x') => {
                    parse_u32(v)?
                }
                _ => 0,
            };
            let servers = socket
                .lookup(service, instance, wait)
                .map_err(|e| format!("lookup: {e:?}"))?;
            for s in servers {
                push(&mut text, &mut json_servers, &mut first_item, s);
            }
            if text.is_empty() {
                text.push_str("no service answered\n");
            }
        }
        "scan" => {
            let first = parts.get(2).map(|s| parse_u32(s)).transpose()?.unwrap_or(0x0001);
            let last = parts.get(3).map(|s| parse_u32(s)).transpose()?.unwrap_or(0x0200);
            for service in first..=last {
                let servers = socket.lookup(service, 0, wait).unwrap_or_default();
                for s in servers {
                    push(&mut text, &mut json_servers, &mut first_item, s);
                }
            }
            if text.is_empty() {
                text.push_str("no services announced\n");
            }
        }
        other => return Err(format!("unknown sensors subcommand: {other} (lookup|scan)")),
    }

    json_servers.push(']');
    Ok((
        text,
        format!("{{\"servers\":{json_servers}}}"),
    ))
}

/// `modem services|dms`: bind the modem's QMI services over QRTR.
#[cfg(unix)]
fn modem_cmd(parts: &[String]) -> Result<(String, String), String> {
    use nova_drives::modem;
    use std::time::Duration;
    use nova_drives::modem as modem_impl;
    let _ = &modem_impl::DMS;

    let sub = parts.get(1).map(String::as_str).unwrap_or("services");
    match sub {
        "services" => {
            let found = modem::announce(Duration::from_millis(250))
                .map_err(|e| format!("qrtr: {e:?}"))?;
            let mut text = String::new();
            let mut json = String::from("[");
            for (i, (service, instance, server)) in found.iter().enumerate() {
                text.push_str(&format!(
                    "svc=0x{service:02x} instance={instance} node={} port={}\n",
                    server.node, server.port
                ));
                if i > 0 {
                    json.push(',');
                }
                json.push_str(&format!(
                    "{{\"service\":{service},\"instance\":{instance},\"node\":{},\"port\":{}}}",
                    server.node, server.port
                ));
            }
            if text.is_empty() {
                text.push_str("no telephony service announced\n");
            }
            json.push(']');
            Ok((text, format!("{{\"services\":{json}}}")))
        }
        "dms" => {
            use nova_drives::modem::{Client, DMS};
            let mut client =
                Client::open(DMS, 1, Duration::from_millis(500)).map_err(|e| format!("dms: {e:?}"))?;
            let server = client.server();
            let response = client.request(0x0025, &[]).map_err(|e| format!("dms: {e:?}"))?;
            let (ok, error) = nova_drives::modem::response_result(&response).unwrap_or((false, 0xffff));
            let mut text = format!(
                "DMS node={} port={} get_device_info ok={ok} error=0x{error:04x}\n",
                server.node, server.port
            );
            for (kind, value) in nova_drives::modem::device_info_strings(&response) {
                text.push_str(&format!("  tlv 0x{kind:02x}: {value}\n"));
            }
            Ok((text, format!("{{\"ok\":{ok},\"error\":{error}}}")))
        }
        "qmi" => {
            use nova_drives::modem::Client;
            let service = parts.get(2).ok_or("modem qmi <service> <message-id>")?;
            let service = u32::from_str_radix(service.trim_start_matches("0x"), 16)
                .map_err(|_| "service must be hex".to_string())?;
            let msg_id = parts.get(3).ok_or("modem qmi <service> <message-id>")?;
            let msg_id = u32::from_str_radix(msg_id.trim_start_matches("0x"), 16)
                .map_err(|_| "message id must be hex".to_string())?;
            let mut client =
                Client::open(service, 1, Duration::from_millis(400)).map_err(|e| format!("{e:?}"))?;
            let response = client.request(msg_id as u16, &[]).map_err(|e| format!("{e:?}"))?;
            let (ok, error) =
                nova_drives::modem::response_result(&response).unwrap_or((false, 0xffff));
            let listed = nova_drives::modem::tlvs(&response);
            let mut text = format!(
                "svc=0x{service:02x} msg=0x{msg_id:04x} ok={ok} error=0x{error:04x} tlvs="
            );
            for (kind, value) in &listed {
                text.push_str(&format!("0x{kind:02x}({}) ", value.len()));
            }
            text.push('\n');
            Ok((text, format!("{{\"ok\":{ok},\"error\":{error}}}")))
        }
        "nas" => {
            let (ok, error, tlvs) = modem::serving_system().map_err(|e| format!("nas: {e:?}"))?;
            let mut text = format!("NAS get_serving_system ok={ok} error=0x{error:04x}\n");
            for (kind, value) in &tlvs {
                if *kind == 0x01 && value.len() >= 4 {
                    text.push_str(&format!(
                        "  registration={} cs={} ps={} selected={} radio_ifaces={}\n",
                        modem::registration_state_name(value[0]),
                        value[1],
                        value[2],
                        value[3],
                        value.get(4).copied().unwrap_or(0)
                    ));
                } else {
                    text.push_str(&format!("  tlv 0x{kind:02x} len={}\n", value.len()));
                }
            }
            Ok((text, format!("{{\"ok\":{ok},\"error\":{error}}}")))
        }
        "net-scan" => {
            let (ok, error, networks) =
                modem::network_scan().map_err(|e| format!("net-scan: {e:?}"))?;
            let mut text = format!("NAS scan ok={ok} error=0x{error:04x}\n");
            for (plmn, status) in &networks {
                text.push_str(&format!("  plmn={plmn} status={status}\n"));
            }
            if networks.is_empty() {
                text.push_str("  no network listed\n");
            }
            Ok((text, format!("{{\"ok\":{ok},\"error\":{error}}}")))
        }
        "net-register" => {
            let plmn = parts.get(2).ok_or("modem net-register <mcc><mnc>")?;
            let digits: String = plmn.chars().filter(|c| c.is_ascii_digit()).collect();
            if digits.len() < 5 {
                return Err("plmn needs 5 or 6 digits, e.g. 452001".into());
            }
            let (mcc, mnc) = digits.split_at(3);
            let (ok, error) = modem::register_network(mcc, mnc, true)
                .map_err(|e| format!("net-register: {e:?}"))?;
            Ok((
                format!("NAS manual register mcc={mcc} mnc={mnc} ok={ok} error=0x{error:04x}\n"),
                format!("{{\"ok\":{ok},\"error\":{error}}}"),
            ))
        }
        other => Err(format!(
            "unknown modem subcommand: {other} (services|dms|nas|qmi|net-scan|net-register)"
        )),
    }
}

fn main() {
    let mut args: Vec<String> = std::env::args().skip(1).collect();
    let mut want_json = false;
    args.retain(|a| {
        if a == "--json" {
            want_json = true;
            false
        } else {
            true
        }
    });
    if args.is_empty() {
        print!("{}", usage());
        return;
    }
    if args[0] == "serve" {
        std::process::exit(serve());
    }
    match run(&args) {
        Ok((text, js)) => {
            if want_json {
                println!("{js}");
            } else {
                print!("{text}");
            }
        }
        Err(e) => {
            if want_json {
                println!("{{\"ok\":false,\"error\":{}}}", json::s(&e));
            } else {
                eprintln!("nova-drives: {e}");
            }
            std::process::exit(1);
        }
    }
}
