//! Minimal QMI message codec (Qualcomm MSM Interface).
//!
//! A QMI message is `type u8 | transaction u16 | message u16 | length u16`
//! followed by TLVs. Responses insert a mandatory `result u16 | error u16`
//! before their TLVs. Everything is little-endian.

pub const QMI_REQUEST: u8 = 0;
pub const QMI_RESPONSE: u8 = 2;
pub const QMI_INDICATION: u8 = 4;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Tlv {
    pub kind: u8,
    pub value: Vec<u8>,
}

impl Tlv {
    pub fn new(kind: u8, value: impl Into<Vec<u8>>) -> Self {
        Tlv { kind, value: value.into() }
    }
}

pub fn encode_request(txn: u16, msg_id: u16, tlvs: &[Tlv]) -> Vec<u8> {
    let mut body = Vec::new();
    for t in tlvs {
        body.push(t.kind);
        body.extend_from_slice(&(t.value.len() as u16).to_le_bytes());
        body.extend_from_slice(&t.value);
    }
    let mut out = Vec::with_capacity(7 + body.len());
    out.push(QMI_REQUEST);
    out.extend_from_slice(&txn.to_le_bytes());
    out.extend_from_slice(&msg_id.to_le_bytes());
    out.extend_from_slice(&(body.len() as u16).to_le_bytes());
    out.extend_from_slice(&body);
    out
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Response {
    pub txn: u16,
    pub msg_id: u16,
    pub result: u16,
    pub error: u16,
    pub tlvs: Vec<Tlv>,
}

impl Response {
    pub fn tlv(&self, kind: u8) -> Option<&[u8]> {
        self.tlvs
            .iter()
            .find(|t| t.kind == kind)
            .map(|t| t.value.as_slice())
    }

    pub fn success(&self) -> bool {
        self.result == 0
    }
}

pub fn decode_response(buf: &[u8]) -> Option<Response> {
    if buf.len() < 11 || buf[0] != QMI_RESPONSE {
        return None;
    }
    let txn = u16::from_le_bytes([buf[1], buf[2]]);
    let msg_id = u16::from_le_bytes([buf[3], buf[4]]);
    let len = u16::from_le_bytes([buf[5], buf[6]]) as usize;
    let result = u16::from_le_bytes([buf[7], buf[8]]);
    let error = u16::from_le_bytes([buf[9], buf[10]]);
    let end = 7usize.saturating_add(len).min(buf.len());
    let mut tlvs = Vec::new();
    let mut i = 11;
    while i + 3 <= end {
        let kind = buf[i];
        let tlen = u16::from_le_bytes([buf[i + 1], buf[i + 2]]) as usize;
        let start = i + 3;
        if start + tlen > end {
            break;
        }
        tlvs.push(Tlv { kind, value: buf[start..start + tlen].to_vec() });
        i = start + tlen;
    }
    Some(Response { txn, msg_id, result, error, tlvs })
}

pub fn u8_at(v: &[u8], off: usize) -> Option<u8> {
    v.get(off).copied()
}

pub fn u16_at(v: &[u8], off: usize) -> Option<u16> {
    Some(u16::from_le_bytes(v.get(off..off + 2)?.try_into().ok()?))
}

pub fn u32_at(v: &[u8], off: usize) -> Option<u32> {
    Some(u32::from_le_bytes(v.get(off..off + 4)?.try_into().ok()?))
}

/// Decodes a 3-byte BCD PLMN (MCC/MNC) as used by QMI NAS.
/// MCC = d1*100 + d2*10 + d3, MNC is 2 or 3 digits when the third is not 0xF.
pub fn decode_plmn(b: &[u8]) -> Option<(u16, u16)> {
    if b.len() < 3 {
        return None;
    }
    let lo = |v: u8| (v & 0x0F) as u16;
    let hi = |v: u8| ((v >> 4) & 0x0F) as u16;
    let mcc = lo(b[0]) * 100 + hi(b[0]) * 10 + lo(b[1]);
    let mnc = if hi(b[2]) == 0x0F {
        hi(b[1]) * 10 + lo(b[2])
    } else {
        hi(b[1]) * 100 + lo(b[2]) * 10 + hi(b[2])
    };
    Some((mcc, mnc))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn request_roundtrip_header() {
        let msg = encode_request(7, 0x0025, &[Tlv::new(1, vec![0u8; 4])]);
        assert_eq!(msg[0], QMI_REQUEST);
        assert_eq!(&msg[1..3], &7u16.to_le_bytes());
        assert_eq!(&msg[3..5], &0x0025u16.to_le_bytes());
        assert_eq!(&msg[5..7], &7u16.to_le_bytes()); // TLV header 3 + value 4
    }

    #[test]
    fn decodes_response_tlvs() {
        let mut buf = vec![QMI_RESPONSE];
        buf.extend_from_slice(&3u16.to_le_bytes());
        buf.extend_from_slice(&0x002Fu16.to_le_bytes());
        let body = {
            let mut b = Vec::new();
            b.extend_from_slice(&0u16.to_le_bytes()); // result
            b.extend_from_slice(&0u16.to_le_bytes()); // error
            b.push(0x10); // TLV card status
            b.extend_from_slice(&4u16.to_le_bytes());
            b.extend_from_slice(&[1, 2, 3, 4]);
            b
        };
        buf.extend_from_slice(&(body.len() as u16).to_le_bytes());
        buf.extend_from_slice(&body);
        let r = decode_response(&buf).unwrap();
        assert_eq!(r.msg_id, 0x002F);
        assert!(r.success());
        assert_eq!(r.tlv(0x10).unwrap(), &[1, 2, 3, 4]);
        assert!(r.tlv(0x99).is_none());
    }

    #[test]
    fn rejects_bad_buffers() {
        assert!(decode_response(&[]).is_none());
        assert!(decode_response(&[QMI_REQUEST, 0, 0, 0, 0, 0, 0]).is_none());
        let mut buf = vec![QMI_RESPONSE, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0x10, 0xFF, 0xFF];
        assert!(decode_response(&mut buf).is_some()); // short TLV is dropped, not a panic
    }

    #[test]
    fn plmn_decoding() {
        // MCC 452, MNC 01 (2 digits).
        assert_eq!(decode_plmn(&[0x54, 0x02, 0xF1]), Some((452, 1)));
        // MCC 310, MNC 260 (3 digits): b1 high=2, b2 low=6, b2 high=0.
        assert_eq!(decode_plmn(&[0x13, 0x20, 0x06]), Some((310, 260)));
        assert_eq!(decode_plmn(&[0x54]), None);
    }
}
