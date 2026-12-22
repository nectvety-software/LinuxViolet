//! SSC wire protocol: protobuf payloads carried inside QMI control messages.
//!
//! The Snapdragon Sensor Core exposes one QMI service (`QMI_SERVICE_SSC`, id
//! 400) with a single request message, `Control` (0x0020).  Its only TLV
//! carries a protobuf `SscClientRequest`; the service answers with a client id
//! and later pushes protobuf `SscClientResponse` payloads as indications
//! 0x0021 (small) and 0x0022 (large).
//!
//! Everything here is pure encoding/decoding so it can be tested on a host
//! without a DSP: the socket lives in `drv-os`.

extern crate alloc;

use alloc::string::String;
use alloc::vec::Vec;

use drv_core::{Error, Result};

/// QMI service id of the Snapdragon Sensor Core service.
pub const SSC_SERVICE: u32 = 400;
/// QMI message id of the only request, carrying the protobuf envelope.
pub const SSC_MSG_CONTROL: u16 = 0x0020;
/// Indication for reports that fit in a single small packet.
pub const SSC_IND_REPORT_SMALL: u16 = 0x0021;
/// Indication for reports that overflow the small packet limit.
pub const SSC_IND_REPORT_LARGE: u16 = 0x0022;

/// TLV holding the protobuf payload in requests and indications.
pub const TLV_DATA: u8 = 0x01;
/// TLV holding the client id handed out by the service.
pub const TLV_CLIENT_ID: u8 = 0x01;

/// UID of the virtual sensor that resolves data-type names to sensor UIDs.
pub const SUID_LOOKUP_LOW: u64 = 0xABAB_ABAB_ABAB_ABAB;
pub const SUID_LOOKUP_HIGH: u64 = 0xABAB_ABAB_ABAB_ABAB;

/// Message ids understood by every sensor.
pub const MSG_REQUEST_SUID: u32 = 512;
pub const MSG_RESPONSE_SUID: u32 = 768;
pub const MSG_REQUEST_ENABLE_CONTINUOUS: u32 = 513;
pub const MSG_REQUEST_DISABLE: u32 = 10;
pub const MSG_REPORT_MEASUREMENT: u32 = 1025;

/// A 128-bit sensor UID, split as the SSC protocol requires.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Suid {
    pub low: u64,
    pub high: u64,
}

// ---------------------------------------------------------------- protobuf

#[derive(Debug, Default)]
struct Writer {
    out: Vec<u8>,
}

impl Writer {
    fn varint(&mut self, mut value: u64) {
        while value >= 0x80 {
            self.out.push((value as u8) | 0x80);
            value >>= 7;
        }
        self.out.push(value as u8);
    }

    fn tag(&mut self, field: u32, wire: u8) {
        self.varint(((field as u64) << 3) | wire as u64);
    }

    fn fixed64(&mut self, field: u32, value: u64) {
        self.tag(field, 1);
        self.out.extend_from_slice(&value.to_le_bytes());
    }

    fn fixed32(&mut self, field: u32, value: u32) {
        self.tag(field, 5);
        self.out.extend_from_slice(&value.to_le_bytes());
    }

    fn float(&mut self, field: u32, value: f32) {
        self.fixed32(field, value.to_bits());
    }

    fn int(&mut self, field: u32, value: i64) {
        self.tag(field, 0);
        self.varint(value as u64);
    }

    fn bytes(&mut self, field: u32, value: &[u8]) {
        self.tag(field, 2);
        self.varint(value.len() as u64);
        self.out.extend_from_slice(value);
    }

    fn message(&mut self, field: u32, body: &[u8]) {
        self.bytes(field, body);
    }
}

struct Reader<'a> {
    buf: &'a [u8],
    at: usize,
}

#[derive(Debug, Clone, Copy)]
enum Value<'a> {
    Int(u64),
    Bytes(&'a [u8]),
    Fixed64(u64),
    Fixed32(u32),
}

impl<'a> Reader<'a> {
    fn new(buf: &'a [u8]) -> Self {
        Self { buf, at: 0 }
    }

    fn varint(&mut self) -> Result<u64> {
        let mut value = 0u64;
        let mut shift = 0;
        loop {
            let byte = *self.buf.get(self.at).ok_or(Error::Protocol)?;
            self.at += 1;
            value |= ((byte & 0x7f) as u64) << shift;
            if byte & 0x80 == 0 {
                return Ok(value);
            }
            shift += 7;
            if shift >= 64 {
                return Err(Error::Protocol);
            }
        }
    }

    fn next(&mut self) -> Result<Option<(u32, Value<'a>)>> {
        if self.at >= self.buf.len() {
            return Ok(None);
        }
        let key = self.varint()?;
        let field = (key >> 3) as u32;
        let value = match (key & 7) as u8 {
            0 => Value::Int(self.varint()?),
            1 => {
                let end = self.at + 8;
                let slice = self.buf.get(self.at..end).ok_or(Error::Protocol)?;
                self.at = end;
                Value::Fixed64(u64::from_le_bytes(slice.try_into().unwrap()))
            }
            2 => {
                let len = self.varint()? as usize;
                let end = self.at + len;
                let slice = self.buf.get(self.at..end).ok_or(Error::Protocol)?;
                self.at = end;
                Value::Bytes(slice)
            }
            5 => {
                let end = self.at + 4;
                let slice = self.buf.get(self.at..end).ok_or(Error::Protocol)?;
                self.at = end;
                Value::Fixed32(u32::from_le_bytes(slice.try_into().unwrap()))
            }
            _ => return Err(Error::Protocol),
        };
        Ok(Some((field, value)))
    }
}

/// Build the `SscClientRequest` envelope for one sensor message.
pub fn encode_client_request(uid: Suid, msg_id: u32, payload: Option<&[u8]>) -> Vec<u8> {
    let mut uid_msg = Writer::default();
    uid_msg.fixed64(1, uid.low);
    uid_msg.fixed64(2, uid.high);

    let mut config = Writer::default();
    config.int(1, 1); /* processor: APPS */
    config.int(2, 0); /* suspend mode: wakeup */

    let mut body = Writer::default();
    if let Some(payload) = payload {
        body.bytes(2, payload);
    }

    let mut out = Writer::default();
    out.message(1, &uid_msg.out);
    out.fixed32(2, msg_id);
    out.message(3, &config.out);
    out.message(4, &body.out);
    out.out
}

/// One response element inside an `SscClientResponse`.
#[derive(Debug, Clone, PartialEq)]
pub struct ResponseElement {
    pub msg_id: u32,
    pub timestamp: u64,
    pub msg: Vec<u8>,
}

/// Decoded `SscClientResponse` indication/response body.
#[derive(Debug, Clone, PartialEq)]
pub struct ClientResponse {
    pub uid: Suid,
    pub responses: Vec<ResponseElement>,
}

fn decode_uid(buf: &[u8]) -> Result<Suid> {
    let mut reader = Reader::new(buf);
    let mut uid = Suid { low: 0, high: 0 };
    while let Some((field, value)) = reader.next()? {
        match (field, value) {
            (1, Value::Fixed64(v)) => uid.low = v,
            (2, Value::Fixed64(v)) => uid.high = v,
            _ => {}
        }
    }
    Ok(uid)
}

/// Decode a `SscClientResponse` (the payload of a 0x0021/0x0022 indication).
pub fn decode_client_response(buf: &[u8]) -> Result<ClientResponse> {
    let mut reader = Reader::new(buf);
    let mut uid = Suid { low: 0, high: 0 };
    let mut responses = Vec::new();
    while let Some((field, value)) = reader.next()? {
        match (field, value) {
            (1, Value::Bytes(body)) => uid = decode_uid(body)?,
            (2, Value::Bytes(body)) => {
                let mut inner = Reader::new(body);
                let mut element = ResponseElement {
                    msg_id: 0,
                    timestamp: 0,
                    msg: Vec::new(),
                };
                while let Some((f, v)) = inner.next()? {
                    match (f, v) {
                        (1, Value::Fixed32(id)) => element.msg_id = id,
                        (2, Value::Fixed64(ts)) => element.timestamp = ts,
                        (3, Value::Bytes(msg)) => element.msg = msg.to_vec(),
                        _ => {}
                    }
                }
                responses.push(element);
            }
            _ => {}
        }
    }
    Ok(ClientResponse { uid, responses })
}

/// Build the `SscSuidRequest` that asks for the UID of a data type.
pub fn encode_suid_request(data_type: &str) -> Vec<u8> {
    encode_suid_query(data_type, false, false)
}

/// Build a `SscSuidRequest` with the discovery flags the vendor HAL uses:
/// `only_default_values` asks for the default sensor of a data type and
/// `enable_updates` asks the service to push later registry changes.
pub fn encode_suid_query(data_type: &str, only_default_values: bool, enable_updates: bool) -> Vec<u8> {
    let mut out = Writer::default();
    out.bytes(1, data_type.as_bytes());
    if enable_updates {
        out.int(2, 1);
    }
    if only_default_values {
        out.int(3, 1);
    }
    out.out
}

/// Decoded `SscSuidResponse`.
#[derive(Debug, Clone, PartialEq)]
pub struct SuidResponse {
    pub data_type: String,
    pub uids: Vec<Suid>,
}

pub fn decode_suid_response(buf: &[u8]) -> Result<SuidResponse> {
    let mut reader = Reader::new(buf);
    let mut out = SuidResponse {
        data_type: String::new(),
        uids: Vec::new(),
    };
    while let Some((field, value)) = reader.next()? {
        match (field, value) {
            (1, Value::Bytes(name)) => {
                out.data_type = String::from_utf8_lossy(name).into_owned();
            }
            (2, Value::Bytes(body)) => out.uids.push(decode_uid(body)?),
            _ => {}
        }
    }
    Ok(out)
}

/// Build the `SscEnableConfigRequest` that carries the sample rate in Hz.
pub fn encode_enable_config(sample_rate_hz: f32) -> Vec<u8> {
    let mut out = Writer::default();
    out.float(1, sample_rate_hz);
    out.out
}

/// Decode an `SscAccelerometerResponse`/`SscGyroscopeResponse` measurement.
pub fn decode_xyz_response(buf: &[u8]) -> Result<([f32; 3], i32)> {
    let mut reader = Reader::new(buf);
    let mut xyz = [0f32; 3];
    let mut n = 0usize;
    let mut accuracy = 0i32;
    while let Some((field, value)) = reader.next()? {
        match (field, value) {
            (1, Value::Fixed32(bits)) => {
                if n < 3 {
                    xyz[n] = f32::from_bits(bits);
                    n += 1;
                }
            }
            (2, Value::Int(v)) => accuracy = v as i32,
            _ => {}
        }
    }
    if n < 3 {
        return Err(Error::Protocol);
    }
    Ok((xyz, accuracy))
}

// ------------------------------------------------------------- QMI framing

/// Encode the QMI request that carries a protobuf envelope to the service.
pub fn encode_control_request(txn: u16, envelope: &[u8], out: &mut [u8]) -> Result<usize> {
    let tlv_len = envelope.len() + 2;
    let total = 7 + 3 + tlv_len;
    if out.len() < total {
        return Err(Error::Overflow);
    }
    out[0] = 0x00;
    out[1..3].copy_from_slice(&txn.to_le_bytes());
    out[3..5].copy_from_slice(&SSC_MSG_CONTROL.to_le_bytes());
    out[5..7].copy_from_slice(&((3 + tlv_len) as u16).to_le_bytes());
    out[7] = TLV_DATA;
    out[8..10].copy_from_slice(&(tlv_len as u16).to_le_bytes());
    out[10..12].copy_from_slice(&(envelope.len() as u16).to_le_bytes());
    out[12..12 + envelope.len()].copy_from_slice(envelope);
    Ok(total)
}

/// Strip the `uint16` size prefix QMI puts in front of array-valued TLVs.
fn array_body(value: &[u8]) -> &[u8] {
    if value.len() >= 2 {
        let declared = u16::from_le_bytes([value[0], value[1]]) as usize;
        if declared + 2 == value.len() {
            return &value[2..];
        }
    }
    value
}

/// Pull one TLV value out of a QMI message body.
fn find_tlv(body: &[u8], want: u8) -> Option<&[u8]> {
    let mut at = 0;
    while at + 3 <= body.len() {
        let kind = body[at];
        let len = u16::from_le_bytes([body[at + 1], body[at + 2]]) as usize;
        let start = at + 3;
        let end = start + len;
        if end > body.len() {
            return None;
        }
        if kind == want {
            return Some(&body[start..end]);
        }
        at = end;
    }
    None
}

/// Decode a QMI response: its QMI error (if any) and protobuf payload.
pub fn decode_control_response(msg: &[u8]) -> Result<(bool, Vec<u8>)> {
    if msg.len() < 7 {
        return Err(Error::Protocol);
    }
    let msg_id = u16::from_le_bytes([msg[3], msg[4]]);
    if msg_id != SSC_MSG_CONTROL {
        return Err(Error::Protocol);
    }
    let body = &msg[7..];
    let mut ok = true;
    let mut at = 0;
    while at + 3 <= body.len() {
        let kind = body[at];
        let len = u16::from_le_bytes([body[at + 1], body[at + 2]]) as usize;
        let start = at + 3;
        let end = start + len;
        if end > body.len() {
            break;
        }
        if kind == 0x02 && len >= 4 {
            let result = u16::from_le_bytes([body[start], body[start + 1]]);
            ok = result == 0;
        }
        at = end;
    }
    let data = array_body(find_tlv(body, 0x02).unwrap_or(&[]));
    Ok((ok, data.to_vec()))
}

/// Decode an indication: (client id, protobuf payload).
pub fn decode_indication(msg: &[u8]) -> Result<Option<(u64, Vec<u8>)>> {
    if msg.len() < 7 {
        return Err(Error::Protocol);
    }
    let msg_id = u16::from_le_bytes([msg[3], msg[4]]);
    if msg_id != SSC_IND_REPORT_SMALL && msg_id != SSC_IND_REPORT_LARGE {
        return Ok(None);
    }
    let body = &msg[7..];
    let client_id = find_tlv(body, TLV_CLIENT_ID)
        .filter(|v| v.len() >= 8)
        .map(|v| u64::from_le_bytes(v[..8].try_into().unwrap()))
        .unwrap_or(0);
    let data = array_body(find_tlv(body, 0x02).unwrap_or(&[])).to_vec();
    Ok(Some((client_id, data)))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn client_request_roundtrip_fields() {
        let uid = Suid {
            low: 0x1122_3344_5566_7788,
            high: 0x99aa_bbcc_ddee_ff00,
        };
        let payload = encode_enable_config(10.0);
        let buf = encode_client_request(uid, MSG_REQUEST_ENABLE_CONTINUOUS, Some(&payload));

        let mut reader = Reader::new(&buf);
        let mut seen_uid = None;
        let mut seen_msg_id = 0;
        let mut seen_msg = Vec::new();
        while let Some((field, value)) = reader.next().unwrap() {
            match (field, value) {
                (1, Value::Bytes(body)) => seen_uid = Some(decode_uid(body).unwrap()),
                (2, Value::Fixed32(id)) => seen_msg_id = id,
                (4, Value::Bytes(body)) => {
                    let mut inner = Reader::new(body);
                    while let Some((f, v)) = inner.next().unwrap() {
                        if let (2, Value::Bytes(msg)) = (f, v) {
                            seen_msg = msg.to_vec();
                        }
                    }
                }
                _ => {}
            }
        }
        assert_eq!(seen_uid, Some(uid));
        assert_eq!(seen_msg_id, MSG_REQUEST_ENABLE_CONTINUOUS);
        assert_eq!(seen_msg, payload);
    }

    #[test]
    fn suid_request_is_a_string_field() {
        let buf = encode_suid_request("accel");
        let mut reader = Reader::new(&buf);
        match reader.next().unwrap() {
            Some((1, Value::Bytes(name))) => assert_eq!(name, b"accel"),
            other => panic!("unexpected {other:?}"),
        }
    }

    #[test]
    fn suid_response_decodes_uids() {
        let mut uid = Writer::default();
        uid.fixed64(1, 7);
        uid.fixed64(2, 9);
        let mut out = Writer::default();
        out.bytes(1, b"accel");
        out.message(2, &uid.out);
        let decoded = decode_suid_response(&out.out).unwrap();
        assert_eq!(decoded.data_type, "accel");
        assert_eq!(decoded.uids, vec![Suid { low: 7, high: 9 }]);
    }

    #[test]
    fn accelerometer_response_decodes_xyz() {
        let mut out = Writer::default();
        out.float(1, 0.25);
        out.float(1, -0.5);
        out.float(1, 9.81);
        out.int(2, 3);
        let (xyz, accuracy) = decode_xyz_response(&out.out).unwrap();
        assert_eq!(xyz, [0.25, -0.5, 9.81]);
        assert_eq!(accuracy, 3);
    }

    #[test]
    fn control_request_has_qmi_header_and_tlv() {
        let envelope = encode_suid_request("accel");
        let mut buf = [0u8; 128];
        let n = encode_control_request(7, &envelope, &mut buf).unwrap();
        assert_eq!(buf[0], 0x00);
        assert_eq!(u16::from_le_bytes([buf[1], buf[2]]), 7);
        assert_eq!(u16::from_le_bytes([buf[3], buf[4]]), SSC_MSG_CONTROL);
        assert_eq!(buf[7], TLV_DATA);
        assert_eq!(n, 12 + envelope.len());
    }

    #[test]
    fn client_response_decodes_measurement() {
        let mut uid = Writer::default();
        uid.fixed64(1, 1);
        uid.fixed64(2, 2);
        let mut measurement = Writer::default();
        measurement.float(1, 1.0);
        measurement.float(1, 2.0);
        measurement.float(1, 3.0);
        measurement.int(2, 2);
        let mut element = Writer::default();
        element.fixed32(1, MSG_REPORT_MEASUREMENT);
        element.fixed64(2, 4242);
        element.bytes(3, &measurement.out);
        let mut out = Writer::default();
        out.message(1, &uid.out);
        out.message(2, &element.out);
        let decoded = decode_client_response(&out.out).unwrap();
        assert_eq!(decoded.uid, Suid { low: 1, high: 2 });
        assert_eq!(decoded.responses.len(), 1);
        assert_eq!(decoded.responses[0].msg_id, MSG_REPORT_MEASUREMENT);
        assert_eq!(decoded.responses[0].timestamp, 4242);
        let (xyz, _) = decode_xyz_response(&decoded.responses[0].msg).unwrap();
        assert_eq!(xyz, [1.0, 2.0, 3.0]);
    }
}
