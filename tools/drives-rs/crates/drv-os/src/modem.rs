//! Modem QMI bring-up over QRTR.
//!
//! The HAL census reports voice/SMS/data as "QMI service not bound": the modem
//! firmware is up but nothing in NovaLinux ever resolves its QMI services on
//! the QRTR fabric.  This module does the binding half: find the modem's
//! services, open one, and speak the first request of each so the census can
//! prove the link works before SMS/WDS logic is built on top.

use std::time::Duration;

use drv_core::Error;
use drv_sensors::ssc::SscTransport;

use crate::qrtr::{Qrtr, Server};

/// QMI ids of the telephony services we care about.
pub const DMS: u32 = 0x02;
pub const NAS: u32 = 0x03;
pub const WDS: u32 = 0x01;
pub const WMS: u32 = 0x05;
pub const VOICE: u32 = 0x09;
pub const UIM: u32 = 0x0b;

/// One QMI request/response exchange on a resolved service.
pub struct Client {
    qrtr: Qrtr,
    server: Server,
    txn: u16,
}

impl Client {
    pub fn open(service: u32, instance: u32, wait: Duration) -> Result<Self, Error> {
        let qrtr = Qrtr::open()?;
        let servers = qrtr.lookup(service, instance, wait)?;
        let server = servers.first().copied().ok_or(Error::NotFound)?;
        qrtr.connect(server)?;
        Ok(Self {
            qrtr,
            server,
            txn: 1,
        })
    }

    pub fn server(&self) -> Server {
        self.server
    }

    /// Send a request with no TLVs and return the raw response.
    pub fn request(&mut self, message_id: u16, tlvs: &[u8]) -> Result<Vec<u8>, Error> {
        let mut frame = [0u8; 512];
        let len = tlvs.len() as u16;
        if frame.len() < 7 + tlvs.len() {
            return Err(Error::Overflow);
        }
        frame[0] = 0x00;
        frame[1..3].copy_from_slice(&self.txn.to_le_bytes());
        frame[3..5].copy_from_slice(&message_id.to_le_bytes());
        frame[5..7].copy_from_slice(&len.to_le_bytes());
        frame[7..7 + tlvs.len()].copy_from_slice(tlvs);
        self.txn = self.txn.wrapping_add(1).max(1);
        self.qrtr.send(&frame[..7 + tlvs.len()])?;

        let mut buf = [0u8; 4096];
        for _ in 0..8 {
            let n = self.qrtr.recv(&mut buf)?;
            if n >= 7 {
                return Ok(buf[..n].to_vec());
            }
        }
        Err(Error::Timeout)
    }
}

/// Parse the QMI result TLV (0x02) out of a response.
pub fn response_result(msg: &[u8]) -> Option<(bool, u16)> {
    if msg.len() < 7 {
        return None;
    }
    let body = &msg[7..];
    let mut at = 0;
    while at + 3 <= body.len() {
        let kind = body[at];
        let len = u16::from_le_bytes([body[at + 1], body[at + 2]]) as usize;
        let start = at + 3;
        let end = start + len;
        if end > body.len() {
            return None;
        }
        if kind == 0x02 && len >= 4 {
            let result = u16::from_le_bytes([body[start], body[start + 1]]);
            let error = u16::from_le_bytes([body[start + 2], body[start + 3]]);
            return Some((result == 0, error));
        }
        at = end;
    }
    None
}

/// List every telephony service the modem announces.
pub fn announce(wait: Duration) -> Result<Vec<(u32, u32, Server)>, Error> {
    let qrtr = Qrtr::open()?;
    let mut found = Vec::new();
    for (name, id) in [
        ("WDS", WDS),
        ("DMS", DMS),
        ("NAS", NAS),
        ("WMS", WMS),
        ("VOICE", VOICE),
        ("UIM", UIM),
    ] {
        for instance in [1u32, 0] {
            if let Ok(servers) = qrtr.lookup(id, instance, wait) {
                for server in servers {
                    found.push((id, instance, server));
                    let _ = name;
                }
            }
        }
    }
    Ok(found)
}


/// Iterate the TLVs of a QMI response body.
pub fn tlvs(msg: &[u8]) -> Vec<(u8, Vec<u8>)> {
    let mut out = Vec::new();
    if msg.len() < 7 {
        return out;
    }
    let body = &msg[7..];
    let mut at = 0;
    while at + 3 <= body.len() {
        let kind = body[at];
        let len = u16::from_le_bytes([body[at + 1], body[at + 2]]) as usize;
        let start = at + 3;
        let end = start + len;
        if end > body.len() {
            break;
        }
        out.push((kind, body[start..end].to_vec()));
        at = end;
    }
    out
}

/// Decode the printable strings a DMS GET_DEVICE_INFO response carries.
pub fn device_info_strings(msg: &[u8]) -> Vec<(u8, String)> {
    let mut out = Vec::new();
    for (kind, value) in tlvs(msg) {
        if kind == 0x02 {
            continue;
        }
        if value.is_empty() || value.len() > 64 {
            continue;
        }
        if value.iter().all(|b| *b == 0 || (*b >= 0x20 && *b < 0x7f)) {
            let text: String = value
                .iter()
                .copied()
                .take_while(|b| *b != 0)
                .map(|b| b as char)
                .collect();
            if text.len() >= 3 {
                out.push((kind, text));
            }
        }
    }
    out
}

/// NAS GET_SERVING_SYSTEM (0x0024).
pub fn serving_system() -> Result<(bool, u16, Vec<(u8, Vec<u8>)>), Error> {
    let mut client = Client::open(NAS, 1, Duration::from_millis(500))?;
    let response = client.request(0x0024, &[])?;
    let (ok, error) = response_result(&response).unwrap_or((false, 0xffff));
    Ok((ok, error, tlvs(&response)))
}


/// Decode a 2-byte little-endian BCD MCC/MNC prefix into digits.
fn bcd_triplet(a: u8, b: u8) -> String {
    let mut out = String::new();
    for byte in [a, b] {
        let hi = byte & 0x0f;
        let lo = (byte >> 4) & 0x0f;
        if hi <= 9 {
            out.push((b'0' + hi) as char);
        }
        if lo <= 9 {
            out.push((b'0' + lo) as char);
        }
    }
    out
}

/// NAS SCAN (0x0021) with a complete scan, returning (plmn, status).
pub fn network_scan() -> Result<(bool, u16, Vec<(String, u8)>), Error> {
    let mut client = Client::open(NAS, 1, Duration::from_millis(500))?;
    /* TLV 0x01: network scan type, 1 = complete scan */
    let response = client.request(0x0021, &[0x01, 0x01, 0x00, 0x01])?;
    let (ok, error) = response_result(&response).unwrap_or((false, 0xffff));
    let mut networks = Vec::new();
    for (kind, value) in tlvs(&response) {
        /* TLV 0x10: network scan results, or 0x11/0x12 as older layouts */
        if (kind == 0x10 || kind == 0x11) && value.len() >= 3 {
            let mut at = 2; /* u16 length prefix of the array */
            while at + 5 <= value.len() {
                let mcc_mnc = bcd_triplet(value[at], value[at + 1]);
                let mnc = bcd_triplet(value[at + 2], value[at + 3]);
                let status = value[at + 4];
                let mut plmn = mcc_mnc;
                plmn.push('/');
                plmn.push_str(&mnc);
                networks.push((plmn, status));
                break;
            }
            if networks.is_empty() {
                let plmn = bcd_triplet(value[0], value[1]);
                networks.push((plmn, *value.get(2).unwrap_or(&0)));
            }
        }
    }
    Ok((ok, error, networks))
}

/// NAS INITIATE_NETWORK_REGISTER (0x0022). `action` 1 = automatic, 2 = manual.
pub fn register_network(mcc: &str, mnc: &str, manual: bool) -> Result<(bool, u16), Error> {
    let mut client = Client::open(NAS, 1, Duration::from_millis(500))?;
    let mut plmn = [0xffu8; 3];
    let digits: Vec<u8> = format!("{mcc}{mnc:0>2}")
        .bytes()
        .filter(|b| b.is_ascii_digit())
        .map(|b| b - b'0')
        .collect();
    for (i, pair) in digits.chunks(2).enumerate().take(3) {
        let hi = pair[0];
        let lo = pair.get(1).copied().unwrap_or(0x0f);
        plmn[i] = (lo << 4) | hi;
    }
    let mut tlvs = Vec::new();
    /* TLV 0x01: action */
    tlvs.extend_from_slice(&[0x01, 0x01, 0x00, if manual { 0x02 } else { 0x01 }]);
    /* TLV 0x02: PLMN (MCC/MNC as 3 BCD bytes) */
    tlvs.extend_from_slice(&[0x02, 0x03, 0x00]);
    tlvs.extend_from_slice(&plmn);
    let response = client.request(0x0022, &tlvs)?;
    let (ok, error) = response_result(&response).unwrap_or((false, 0xffff));
    Ok((ok, error))
}

/// Human wording for the NAS registration state byte.
pub fn registration_state_name(state: u8) -> &'static str {
    match state {
        0 => "not-registered",
        1 => "registered-home",
        2 => "searching",
        3 => "denied",
        4 => "unknown",
        5 => "registered-roaming",
        _ => "other",
    }
}

/// DMS GET_DEVICE_INFO (0x0025): the first request that proves a modem bind.
pub fn device_info() -> Result<(Server, bool, u16), Error> {
    let mut client = Client::open(DMS, 1, Duration::from_millis(500))?;
    let server = client.server();
    let response = client.request(0x0025, &[])?;
    let (ok, error) = response_result(&response).unwrap_or((false, 0xffff));
    Ok((server, ok, error))
}
