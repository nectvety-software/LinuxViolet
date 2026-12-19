//! Wire-protocol codecs shared with distributed services and language runtimes.
//!
//! These are pure functions over borrowed/caller-owned buffers: NMEA 0183
//! location sentences, 3GPP SMS PDUs, consumer-IR timing patterns and QMI
//! framing.  The same code runs in the Linux kernel bridge, in the
//! `nova-drives` CLI / line server and through the C ABI.

use drv_core::qmi::{MessageHeader, MessageType, TlvIter};
use drv_gnss::{FixQuality, Gnss};
use drv_ir::{decode_nec, encode_nec, encode_rc5, encode_samsung, IrPattern};
use drv_telephony::{decode_deliver, encode_submit, Encoding, PhoneNumber, Timestamp};

fn err(e: drv_core::Error) -> String {
    format!("{e:?}")
}

pub fn parse_hex(s: &str) -> Result<Vec<u8>, String> {
    let clean: Vec<u8> = s
        .bytes()
        .filter(|b| !b.is_ascii_whitespace() && *b != b':' && *b != b'-')
        .collect();
    if clean.is_empty() || clean.len() % 2 != 0 {
        return Err("hex input must have an even number of digits".into());
    }
    let mut out = Vec::with_capacity(clean.len() / 2);
    for pair in clean.chunks(2) {
        let hi = (pair[0] as char).to_digit(16).ok_or("invalid hex digit")?;
        let lo = (pair[1] as char).to_digit(16).ok_or("invalid hex digit")?;
        out.push(((hi << 4) | lo) as u8);
    }
    Ok(out)
}

pub fn hex_string(data: &[u8]) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut out = String::with_capacity(data.len() * 2);
    for &b in data {
        out.push(HEX[(b >> 4) as usize] as char);
        out.push(HEX[(b & 0x0f) as usize] as char);
    }
    out
}

pub fn enc_name(e: Encoding) -> &'static str {
    match e {
        Encoding::Gsm7 => "gsm7",
        Encoding::Ucs2 => "ucs2",
        Encoding::Unknown(_) => "unknown",
    }
}

pub fn quality_name(q: u8) -> &'static str {
    match FixQuality::from_u8(q) {
        FixQuality::Invalid => "invalid",
        FixQuality::Gps => "gps",
        FixQuality::Dgps => "dgps",
        FixQuality::Rtk => "rtk",
    }
}

#[derive(Debug, Clone)]
pub struct GnssReport {
    pub sentences: u32,
    pub has_fix: bool,
    pub quality: &'static str,
    pub lat_e7: i32,
    pub lon_e7: i32,
    pub altitude_mm: i32,
    pub satellites: u8,
    pub hdop_centi: u16,
    pub utc_ms: u32,
    pub speed_mm_s: u32,
    pub course_cdeg: u16,
}

pub fn gnss_parse(lines: &[String]) -> Result<GnssReport, String> {
    let mut g = Gnss::new();
    g.start().map_err(err)?;
    for line in lines {
        let line = line.trim();
        if line.is_empty() {
            continue;
        }
        g.feed_nmea(line.as_bytes()).map_err(|e| format!("{e:?}"))?;
    }
    let f = *g.fix();
    Ok(GnssReport {
        sentences: g.sentences(),
        has_fix: f.has_fix(),
        quality: quality_name(f.quality),
        lat_e7: f.lat_e7,
        lon_e7: f.lon_e7,
        altitude_mm: f.altitude_mm,
        satellites: f.satellites,
        hdop_centi: f.hdop_centi,
        utc_ms: f.utc_ms,
        speed_mm_s: f.speed_mm_s,
        course_cdeg: f.course_cdeg,
    })
}

pub fn gnss_json(r: &GnssReport) -> String {
    use crate::json::{b, s};
    format!(
        "{{\"sentences\":{},\"has_fix\":{},\"quality\":{},\"lat_e7\":{},\"lon_e7\":{},\"altitude_mm\":{},\"satellites\":{},\"hdop_centi\":{},\"utc_ms\":{},\"speed_mm_s\":{},\"course_cdeg\":{}}}",
        r.sentences, b(r.has_fix), s(r.quality), r.lat_e7, r.lon_e7, r.altitude_mm,
        r.satellites, r.hdop_centi, r.utc_ms, r.speed_mm_s, r.course_cdeg
    )
}

pub fn gnss_text(r: &GnssReport) -> String {
    format!(
        "sentences={} fix={} quality={} lat_e7={} lon_e7={} altitude_mm={} satellites={} hdop_centi={} utc_ms={} speed_mm_s={} course_cdeg={}\n",
        r.sentences, r.has_fix, r.quality, r.lat_e7, r.lon_e7, r.altitude_mm,
        r.satellites, r.hdop_centi, r.utc_ms, r.speed_mm_s, r.course_cdeg
    )
}

#[derive(Debug, Clone)]
pub struct SmsReport {
    pub sender: String,
    pub text: String,
    pub encoding: &'static str,
    pub year: u8,
    pub month: u8,
    pub day: u8,
    pub hour: u8,
    pub minute: u8,
    pub second: u8,
    pub tz_quarters: i8,
    pub concat_ref: u16,
    pub concat_total: u8,
    pub concat_seq: u8,
    pub is_concat: bool,
}

pub fn sms_decode_bytes(pdu: &[u8]) -> Result<SmsReport, String> {
    let sms = decode_deliver(pdu).map_err(err)?;
    let mut buf = [0u8; 32];
    let n = sms.sender.format(&mut buf).map_err(err)?;
    let sender = String::from_utf8_lossy(&buf[..n]).into_owned();
    let ts: Timestamp = sms.timestamp;
    Ok(SmsReport {
        sender,
        text: sms.text_str().to_string(),
        encoding: enc_name(sms.encoding),
        year: ts.year,
        month: ts.month,
        day: ts.day,
        hour: ts.hour,
        minute: ts.minute,
        second: ts.second,
        tz_quarters: ts.tz_quarters,
        concat_ref: sms.concat_ref,
        concat_total: sms.concat_total,
        concat_seq: sms.concat_seq,
        is_concat: sms.is_concat(),
    })
}

pub fn sms_decode_hex(hex: &str) -> Result<SmsReport, String> {
    let bytes = parse_hex(hex)?;
    sms_decode_bytes(&bytes)
}

pub fn sms_encode_bytes(dest: &str, text: &str, reference: u8) -> Result<Vec<u8>, String> {
    let num = PhoneNumber::parse(dest).map_err(err)?;
    let mut out = [0u8; 256];
    let n = encode_submit(&num, text, reference, &mut out).map_err(err)?;
    Ok(out[..n].to_vec())
}

pub fn sms_encode_hex(dest: &str, text: &str, reference: u8) -> Result<String, String> {
    Ok(hex_string(&sms_encode_bytes(dest, text, reference)?))
}

pub fn sms_json(r: &SmsReport) -> String {
    use crate::json::{b, s};
    format!(
        "{{\"sender\":{},\"text\":{},\"encoding\":{},\"timestamp\":{{\"year\":{},\"month\":{},\"day\":{},\"hour\":{},\"minute\":{},\"second\":{},\"tz_quarters\":{}}},\"concat\":{},\"concat_ref\":{},\"concat_total\":{},\"concat_seq\":{}}}",
        s(&r.sender), s(&r.text), s(r.encoding), r.year, r.month, r.day, r.hour,
        r.minute, r.second, r.tz_quarters, b(r.is_concat), r.concat_ref, r.concat_total, r.concat_seq
    )
}

pub fn sms_text(r: &SmsReport) -> String {
    format!(
        "sender={} text={} encoding={} timestamp={:02}-{:02}-{:02} {:02}:{:02}:{:02} tz_quarters={} concat={} ref={} total={} seq={}\n",
        r.sender, r.text, r.encoding, r.year, r.month, r.day, r.hour, r.minute,
        r.second, r.tz_quarters, r.is_concat, r.concat_ref, r.concat_total, r.concat_seq
    )
}

#[derive(Debug, Clone)]
pub struct IrReport {
    pub protocol: &'static str,
    pub addr: u8,
    pub cmd: u8,
    pub durations_us: Vec<u32>,
    pub total_us: u32,
    pub decoded: Option<(u8, u8)>,
}

pub fn ir_protocol(name: &str) -> Result<&'static str, String> {
    match name.to_ascii_lowercase().as_str() {
        "nec" => Ok("nec"),
        "rc5" => Ok("rc5"),
        "samsung" => Ok("samsung"),
        _ => Err("protocol must be nec, rc5 or samsung".into()),
    }
}

pub fn ir_encode(protocol: &str, addr: u8, cmd: u8, toggle: bool) -> Result<IrReport, String> {
    let proto = ir_protocol(protocol)?;
    let p: IrPattern = match proto {
        "nec" => encode_nec(addr, cmd),
        "rc5" => encode_rc5(addr, cmd, toggle),
        _ => encode_samsung(addr, cmd),
    }
    .map_err(err)?;
    Ok(IrReport {
        protocol: proto,
        addr,
        cmd,
        durations_us: p.durations().to_vec(),
        total_us: p.total_us(),
        decoded: if proto == "nec" { decode_nec(&p) } else { None },
    })
}

pub fn ir_json(r: &IrReport) -> String {
    use crate::json::s;
    let durs: Vec<String> = r.durations_us.iter().map(|v| v.to_string()).collect();
    format!(
        "{{\"protocol\":{},\"addr\":{},\"cmd\":{},\"edges\":{},\"total_us\":{},\"durations_us\":[{}],\"decoded\":{}}}",
        s(r.protocol), r.addr, r.cmd, r.durations_us.len(), r.total_us, durs.join(","),
        match r.decoded {
            Some((a, c)) => format!("{{\"addr\":{a},\"cmd\":{c}}}"),
            None => "null".into(),
        }
    )
}

pub fn ir_text(r: &IrReport) -> String {
    let durs: Vec<String> = r.durations_us.iter().map(|v| v.to_string()).collect();
    format!(
        "protocol={} addr={} cmd={} edges={} total_us={} durations_us={}\n",
        r.protocol, r.addr, r.cmd, r.durations_us.len(), r.total_us, durs.join(",")
    )
}

#[derive(Debug, Clone)]
pub struct QmiTlv {
    pub kind: u8,
    pub len: usize,
    pub value_hex: String,
}

#[derive(Debug, Clone)]
pub struct QmiReport {
    pub msg_type: &'static str,
    pub transaction: u16,
    pub message_id: u16,
    pub length: u16,
    pub tlvs: Vec<QmiTlv>,
}

fn qmi_type_name(t: MessageType) -> &'static str {
    match t {
        MessageType::Request => "request",
        MessageType::Response => "response",
        MessageType::Indication => "indication",
    }
}

pub fn qmi_inspect_bytes(data: &[u8]) -> Result<QmiReport, String> {
    let h = MessageHeader::parse(data).map_err(err)?;
    let payload = h.payload(data).map_err(err)?;
    let tlvs = TlvIter::new(payload)
        .map(|(kind, val)| QmiTlv {
            kind,
            len: val.len(),
            value_hex: hex_string(val),
        })
        .collect();
    Ok(QmiReport {
        msg_type: qmi_type_name(h.msg_type),
        transaction: h.transaction,
        message_id: h.message_id,
        length: h.length,
        tlvs,
    })
}

pub fn qmi_inspect_hex(hex: &str) -> Result<QmiReport, String> {
    let bytes = parse_hex(hex)?;
    qmi_inspect_bytes(&bytes)
}

pub fn qmi_json(r: &QmiReport) -> String {
    use crate::json::s;
    let tlvs: Vec<String> = r
        .tlvs
        .iter()
        .map(|t| {
            format!(
                "{{\"kind\":{},\"len\":{},\"value_hex\":{}}}",
                t.kind,
                t.len,
                s(&t.value_hex)
            )
        })
        .collect();
    format!(
        "{{\"msg_type\":{},\"transaction\":{},\"message_id\":{},\"length\":{},\"tlvs\":[{}]}}",
        s(r.msg_type),
        r.transaction,
        r.message_id,
        r.length,
        tlvs.join(",")
    )
}

pub fn qmi_text(r: &QmiReport) -> String {
    let mut out = format!(
        "msg_type={} transaction={} message_id=0x{:04x} length={}\n",
        r.msg_type, r.transaction, r.message_id, r.length
    );
    for t in &r.tlvs {
        out.push_str(&format!("tlv 0x{:02x} len={} {}\n", t.kind, t.len, t.value_hex));
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn nmea(body: &str) -> String {
        let sum = drv_gnss::checksum(body.as_bytes());
        format!("${body}*{sum:02X}")
    }

    #[test]
    fn gnss_gga_and_rmc_assemble_a_fix() {
        let lines = vec![
            nmea("GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,"),
            nmea("GNRMC,123519,A,4807.038,N,01131.000,E,22.0,84.4,230394,003.1,W"),
        ];
        let r = gnss_parse(&lines).unwrap();
        assert!(r.has_fix);
        assert_eq!(r.quality, "gps");
        assert_eq!(r.lat_e7, 481_173_000);
        assert_eq!(r.lon_e7, 115_166_667);
        assert_eq!(r.satellites, 8);
        assert_eq!(r.hdop_centi, 90);
        assert!(r.speed_mm_s > 11_000);
    }

    #[test]
    fn sms_deliver_decode_and_submit_encode() {
        let pdu = [
            0x00u8, 0x04, 0x0b, 0x91, 0x48, 0x19, 0x32, 0x54, 0x76, 0xf8, 0x00, 0x00,
            0x41, 0x60, 0x10, 0x21, 0x00, 0x70, 0x12, 0x05, 0xe8, 0x32, 0x9b, 0xfd, 0x06,
        ];
        let r = sms_decode_bytes(&pdu).unwrap();
        assert_eq!(r.sender, "+84912345678");
        assert_eq!(r.text, "hello");
        assert_eq!(r.encoding, "gsm7");
        assert_eq!(r.hour, 12);
        assert!(!r.is_concat);

        let hex = sms_encode_hex("+84912345678", "hello", 7).unwrap();
        let raw = parse_hex(&hex).unwrap();
        assert_eq!(raw[1], 0x11 | 0x01);
        assert_eq!(raw[2], 7);
        assert!(raw.len() > 10);
    }

    #[test]
    fn ir_nec_roundtrip_and_rc5_samsung() {
        let r = ir_encode("nec", 0x04, 0x08, false).unwrap();
        assert_eq!(r.decoded, Some((0x04, 0x08)));
        assert!(r.durations_us.len() > 60);
        assert!(ir_encode("rc5", 5, 12, true).is_ok());
        assert!(ir_encode("samsung", 7, 2, false).is_ok());
        assert!(ir_encode("nec", 1, 2, false).unwrap().total_us > 0);
    }

    #[test]
    fn qmi_header_and_tlv_inspect() {
        let mut tlvs = [0u8; 8];
        let n = drv_core::qmi::encode_tlv(0x01, &[7, 0, 0, 0], &mut tlvs).unwrap();
        let mut msg = [0u8; 32];
        let total = drv_core::qmi::build_message(
            MessageType::Request,
            3,
            0x0026,
            &tlvs[..n],
            &mut msg,
        )
        .unwrap();
        let r = qmi_inspect_bytes(&msg[..total]).unwrap();
        assert_eq!(r.msg_type, "request");
        assert_eq!(r.transaction, 3);
        assert_eq!(r.message_id, 0x0026);
        assert_eq!(r.tlvs.len(), 1);
        assert_eq!(r.tlvs[0].kind, 1);
        assert_eq!(r.tlvs[0].len, 4);
    }
}
