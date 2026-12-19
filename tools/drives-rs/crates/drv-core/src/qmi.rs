//! QMI message framing and TLV codec.
//!
//! QMI is the control protocol between the AP and the modem/DSPs (and, over
//! QRTR, the WLAN and sensor services).  A message is
//!
//! ```text
//! type(1) | transaction(2, LE) | message id(2, LE) | length(2, LE) | TLVs
//! TLV: type(1) | length(2, LE) | value(length)
//! ```
//!
//! This module only handles the framing - service-specific message ids live
//! in the drivers that use them.

use crate::{Error, Result};

/// Size of the QMI message header.
pub const HEADER_LEN: usize = 7;
/// Size of a TLV header.
pub const TLV_HEADER_LEN: usize = 3;

/// QMI message type.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MessageType {
    Request,
    Response,
    Indication,
}

impl MessageType {
    pub const fn to_u8(self) -> u8 {
        match self {
            MessageType::Request => 0,
            MessageType::Response => 2,
            MessageType::Indication => 4,
        }
    }

    pub const fn from_u8(v: u8) -> Option<Self> {
        match v {
            0 => Some(MessageType::Request),
            2 => Some(MessageType::Response),
            4 => Some(MessageType::Indication),
            _ => None,
        }
    }
}

/// Parsed QMI message header.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct MessageHeader {
    pub msg_type: MessageType,
    pub transaction: u16,
    pub message_id: u16,
    pub length: u16,
}

impl MessageHeader {
    pub fn parse(buf: &[u8]) -> Result<Self> {
        if buf.len() < HEADER_LEN {
            return Err(Error::Protocol);
        }
        let msg_type = MessageType::from_u8(buf[0]).ok_or(Error::Protocol)?;
        Ok(Self {
            msg_type,
            transaction: u16::from_le_bytes([buf[1], buf[2]]),
            message_id: u16::from_le_bytes([buf[3], buf[4]]),
            length: u16::from_le_bytes([buf[5], buf[6]]),
        })
    }

    pub fn encode(&self, out: &mut [u8]) -> Result<usize> {
        if out.len() < HEADER_LEN {
            return Err(Error::Overflow);
        }
        out[0] = self.msg_type.to_u8();
        out[1..3].copy_from_slice(&self.transaction.to_le_bytes());
        out[3..5].copy_from_slice(&self.message_id.to_le_bytes());
        out[5..7].copy_from_slice(&self.length.to_le_bytes());
        Ok(HEADER_LEN)
    }

    /// Payload of the message inside `buf`, after the header.
    pub fn payload<'a>(&self, buf: &'a [u8]) -> Result<&'a [u8]> {
        let end = HEADER_LEN + self.length as usize;
        buf.get(HEADER_LEN..end).ok_or(Error::Protocol)
    }
}

/// Encode one TLV into `out`, returning the bytes written.
pub fn encode_tlv(kind: u8, value: &[u8], out: &mut [u8]) -> Result<usize> {
    if value.len() > u16::MAX as usize {
        return Err(Error::Overflow);
    }
    let need = TLV_HEADER_LEN + value.len();
    if out.len() < need {
        return Err(Error::Overflow);
    }
    out[0] = kind;
    out[1..3].copy_from_slice(&(value.len() as u16).to_le_bytes());
    out[3..need].copy_from_slice(value);
    Ok(need)
}

/// Iterator over the TLVs of a QMI payload.
#[derive(Debug, Clone)]
pub struct TlvIter<'a> {
    buf: &'a [u8],
}

impl<'a> TlvIter<'a> {
    pub fn new(buf: &'a [u8]) -> Self {
        Self { buf }
    }
}

impl<'a> Iterator for TlvIter<'a> {
    type Item = (u8, &'a [u8]);

    fn next(&mut self) -> Option<Self::Item> {
        if self.buf.len() < TLV_HEADER_LEN {
            return None;
        }
        let kind = self.buf[0];
        let len = u16::from_le_bytes([self.buf[1], self.buf[2]]) as usize;
        let rest = &self.buf[TLV_HEADER_LEN..];
        if rest.len() < len {
            self.buf = &[];
            return None;
        }
        let value = &rest[..len];
        self.buf = &rest[len..];
        Some((kind, value))
    }
}

/// Find the first TLV of a given type.
pub fn find_tlv<'a>(payload: &'a [u8], kind: u8) -> Option<&'a [u8]> {
    TlvIter::new(payload).find(|(k, _)| *k == kind).map(|(_, v)| v)
}

/// Build a QMI message around a set of already-encoded TLVs.
pub fn build_message(
    msg_type: MessageType,
    transaction: u16,
    message_id: u16,
    tlvs: &[u8],
    out: &mut [u8],
) -> Result<usize> {
    let hdr = MessageHeader {
        msg_type,
        transaction,
        message_id,
        length: tlvs.len() as u16,
    };
    let n = hdr.encode(out)?;
    if out.len() < n + tlvs.len() {
        return Err(Error::Overflow);
    }
    out[n..n + tlvs.len()].copy_from_slice(tlvs);
    Ok(n + tlvs.len())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn type_mapping() {
        assert_eq!(MessageType::Request.to_u8(), 0);
        assert_eq!(MessageType::Response.to_u8(), 2);
        assert_eq!(MessageType::Indication.to_u8(), 4);
        assert_eq!(MessageType::from_u8(2), Some(MessageType::Response));
        assert_eq!(MessageType::from_u8(1), None);
    }

    #[test]
    fn header_roundtrip() {
        let h = MessageHeader {
            msg_type: MessageType::Request,
            transaction: 7,
            message_id: 0x22,
            length: 5,
        };
        let mut buf = [0u8; 16];
        assert_eq!(h.encode(&mut buf), Ok(7));
        assert_eq!(&buf[..7], &[0, 7, 0, 0x22, 0, 5, 0]);
        assert_eq!(MessageHeader::parse(&buf), Ok(h));
        assert_eq!(MessageHeader::parse(&buf[..3]), Err(Error::Protocol));
        buf[0] = 9;
        assert_eq!(MessageHeader::parse(&buf), Err(Error::Protocol));
    }

    #[test]
    fn payload_is_bounds_checked() {
        let h = MessageHeader { msg_type: MessageType::Indication, transaction: 0, message_id: 0, length: 100 };
        assert_eq!(h.payload(&[0u8; 7]), Err(Error::Protocol));
    }

    #[test]
    fn tlv_roundtrip() {
        let mut buf = [0u8; 32];
        let n = encode_tlv(0x01, &[1, 2, 3], &mut buf).unwrap();
        assert_eq!(n, 6);
        let n2 = encode_tlv(0x10, &[], &mut buf[n..]).unwrap();
        assert_eq!(n2, 3);
        let all = &buf[..n + n2];
        let mut it = TlvIter::new(all);
        assert_eq!(it.next(), Some((0x01, &[1, 2, 3][..])));
        assert_eq!(it.next(), Some((0x10, &[][..])));
        assert_eq!(it.next(), None);
        assert_eq!(find_tlv(all, 0x01), Some(&[1, 2, 3][..]));
        assert_eq!(find_tlv(all, 0x99), None);
    }

    #[test]
    fn truncated_tlv_is_rejected() {
        let buf = [0x01u8, 0x10, 0x00, 0xaa]; // claims 16 bytes, has 1
        assert_eq!(TlvIter::new(&buf).next(), None);
        let mut out = [0u8; 4];
        assert_eq!(encode_tlv(1, &[1, 2, 3], &mut out), Err(Error::Overflow));
    }

    #[test]
    fn builds_a_full_message() {
        let mut tlvs = [0u8; 16];
        let n = encode_tlv(0x02, &[0xde, 0xad], &mut tlvs).unwrap();
        let mut out = [0u8; 32];
        let total = build_message(MessageType::Request, 42, 0x1234, &tlvs[..n], &mut out).unwrap();
        assert_eq!(total, 7 + 5);
        let h = MessageHeader::parse(&out).unwrap();
        assert_eq!(h.transaction, 42);
        assert_eq!(h.message_id, 0x1234);
        assert_eq!(find_tlv(h.payload(&out).unwrap(), 0x02), Some(&[0xde, 0xad][..]));
        let mut small = [0u8; 8];
        assert_eq!(build_message(MessageType::Request, 0, 0, &tlvs[..n], &mut small), Err(Error::Overflow));
    }
}
