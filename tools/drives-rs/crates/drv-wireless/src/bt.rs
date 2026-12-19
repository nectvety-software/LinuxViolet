//! Bluetooth over the QUP UART (WCN3990, `0xa8c000`).
//!
//! The host speaks H4: one type byte, then the packet.  Firmware download to
//! the WCN3990 uses the QCA vendor commands with TLV-encoded segments
//! (`bdwlan`/`crbtfw` style), followed by a baud-rate change to the link speed
//! the board supports (up to 3.2 Mbaud on violet).

use drv_core::{Error, Result};

/// H4 packet types.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum H4 {
    Command = 0x01,
    Acl = 0x02,
    Sco = 0x03,
    Event = 0x04,
    Iso = 0x05,
}

impl H4 {
    pub const fn from_u8(v: u8) -> Option<Self> {
        match v {
            0x01 => Some(H4::Command),
            0x02 => Some(H4::Acl),
            0x03 => Some(H4::Sco),
            0x04 => Some(H4::Event),
            0x05 => Some(H4::Iso),
            _ => None,
        }
    }
}

/// Standard HCI opcodes used during bring-up.
pub mod opcode {
    /// OGF 0x03, OCF 0x0003.
    pub const HCI_RESET: u16 = 0x0c03;
    /// Read the local version.
    pub const HCI_READ_LOCAL_VERSION: u16 = 0x1001;
    /// QCA vendor opcode: change UART baud rate.
    pub const QCA_SET_BAUD_RATE: u16 = 0xfc48;
    /// QCA vendor opcode: download a firmware patch segment.
    pub const QCA_PATCH: u16 = 0xfc20;
}

/// Build an H4 command packet: `[0x01, opcode LE, len, params...]`.
pub fn encode_command(opcode: u16, params: &[u8], out: &mut [u8]) -> Result<usize> {
    let need = 4 + params.len();
    if out.len() < need || params.len() > u8::MAX as usize {
        return Err(Error::Overflow);
    }
    out[0] = H4::Command as u8;
    out[1..3].copy_from_slice(&opcode.to_le_bytes());
    out[3] = params.len() as u8;
    out[4..need].copy_from_slice(params);
    Ok(need)
}

/// Build an H4 ACL packet.
pub fn encode_acl(handle: u16, pb_flag: u8, payload: &[u8], out: &mut [u8]) -> Result<usize> {
    let need = 5 + payload.len();
    if out.len() < need || payload.len() > u16::MAX as usize {
        return Err(Error::Overflow);
    }
    let handle_and_flags = (handle & 0x0fff) | ((pb_flag as u16 & 0x3) << 12);
    out[0] = H4::Acl as u8;
    out[1..3].copy_from_slice(&handle_and_flags.to_le_bytes());
    out[3..5].copy_from_slice(&(payload.len() as u16).to_le_bytes());
    out[5..need].copy_from_slice(payload);
    Ok(need)
}

/// A parsed HCI event.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct HciEvent<'a> {
    pub code: u8,
    pub params: &'a [u8],
}

/// Event codes.
pub mod event {
    pub const COMMAND_COMPLETE: u8 = 0x0e;
    pub const COMMAND_STATUS: u8 = 0x0f;
    pub const HARDWARE_ERROR: u8 = 0x10;
    pub const DISCONNECTION_COMPLETE: u8 = 0x05;
    pub const INQUIRY_RESULT: u8 = 0x02;
}

impl<'a> HciEvent<'a> {
    /// For Command Complete: the opcode that finished.
    pub fn command_opcode(&self) -> Option<u16> {
        if self.code != event::COMMAND_COMPLETE || self.params.len() < 3 {
            return None;
        }
        Some(u16::from_le_bytes([self.params[1], self.params[2]]))
    }

    /// For Command Status: the opcode that was accepted.
    pub fn status_opcode(&self) -> Option<u16> {
        if self.code != event::COMMAND_STATUS || self.params.len() < 4 {
            return None;
        }
        Some(u16::from_le_bytes([self.params[2], self.params[3]]))
    }
}

/// Parse one H4 event from `buf`.  Returns the event and bytes consumed.
pub fn parse_event(buf: &[u8]) -> Result<Option<(HciEvent<'_>, usize)>> {
    if buf.len() < 3 {
        return Ok(None);
    }
    if buf[0] != H4::Event as u8 {
        return Err(Error::Protocol);
    }
    let len = buf[2] as usize;
    if buf.len() < 3 + len {
        return Ok(None);
    }
    Ok(Some((HciEvent { code: buf[1], params: &buf[3..3 + len] }, 3 + len)))
}

/// Iterate over TLV firmware segments: `type(1) | length(1) | value`.
pub struct TlvSegments<'a> {
    data: &'a [u8],
}

impl<'a> TlvSegments<'a> {
    pub fn new(data: &'a [u8]) -> Self {
        Self { data }
    }
}

impl<'a> Iterator for TlvSegments<'a> {
    type Item = (u8, &'a [u8]);

    fn next(&mut self) -> Option<Self::Item> {
        if self.data.len() < 2 {
            return None;
        }
        let kind = self.data[0];
        let len = self.data[1] as usize;
        let rest = &self.data[2..];
        if rest.len() < len {
            self.data = &[];
            return None;
        }
        self.data = &rest[len..];
        Some((kind, &rest[..len]))
    }
}

/// Parameters of the QCA baud-rate command: the rate as a little-endian u32.
pub fn baud_rate_params(baud: u32) -> [u8; 4] {
    baud.to_le_bytes()
}

/// Maximum UART speed the WCN3990 supports on violet.
pub const MAX_BAUD: u32 = 3_200_000;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn h4_types() {
        assert_eq!(H4::from_u8(1), Some(H4::Command));
        assert_eq!(H4::from_u8(4), Some(H4::Event));
        assert_eq!(H4::from_u8(9), None);
    }

    #[test]
    fn command_encoding() {
        let mut out = [0u8; 16];
        let n = encode_command(opcode::HCI_RESET, &[], &mut out).unwrap();
        assert_eq!(n, 4);
        assert_eq!(&out[..4], &[0x01, 0x03, 0x0c, 0x00]);
        let n = encode_command(opcode::QCA_SET_BAUD_RATE, &baud_rate_params(3_200_000), &mut out).unwrap();
        assert_eq!(n, 8);
        assert_eq!(out[0], H4::Command as u8);
        assert_eq!(&out[1..3], &0xfc48u16.to_le_bytes());
        assert_eq!(u32::from_le_bytes(out[4..8].try_into().unwrap()), 3_200_000);
        let mut small = [0u8; 2];
        assert_eq!(encode_command(1, &[], &mut small), Err(Error::Overflow));
    }

    #[test]
    fn acl_encoding() {
        let mut out = [0u8; 16];
        let n = encode_acl(0x0042, 2, &[1, 2, 3], &mut out).unwrap();
        assert_eq!(n, 8);
        assert_eq!(out[0], H4::Acl as u8);
        assert_eq!(u16::from_le_bytes([out[1], out[2]]), 0x2042);
        assert_eq!(u16::from_le_bytes([out[3], out[4]]), 3);
        assert_eq!(&out[5..8], &[1, 2, 3]);
    }

    #[test]
    fn event_parsing() {
        // Command Complete for HCI_Reset: [04, 0e, 04, 01, 03, 0c, 00]
        let buf = [0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00];
        let (ev, used) = parse_event(&buf).unwrap().unwrap();
        assert_eq!(used, 7);
        assert_eq!(ev.code, event::COMMAND_COMPLETE);
        assert_eq!(ev.command_opcode(), Some(opcode::HCI_RESET));
        // A truncated event waits for more bytes.
        assert_eq!(parse_event(&buf[..5]).unwrap(), None);
        // Command Status: [04, 0f, 04, 00, 01, 03, 0c]
        let buf = [0x04, 0x0f, 0x04, 0x00, 0x01, 0x03, 0x0c];
        let (ev, _) = parse_event(&buf).unwrap().unwrap();
        assert_eq!(ev.status_opcode(), Some(opcode::HCI_RESET));
        assert_eq!(ev.command_opcode(), None);
        // Wrong H4 type.
        assert_eq!(parse_event(&[0x02, 0x0e, 0x00]).err(), Some(Error::Protocol));
    }

    #[test]
    fn tlv_segments_walk() {
        let data = [0x01, 3, 0xaa, 0xbb, 0xcc, 0x02, 1, 0xdd, 0x03, 0];
        let segs: std::vec::Vec<_> = TlvSegments::new(&data).collect();
        assert_eq!(segs, std::vec![(1, &[0xaa, 0xbb, 0xcc][..]), (2, &[0xdd][..]), (3, &[][..])]);
        // truncated segment stops the iterator
        let data = [0x01, 9, 0xaa];
        assert_eq!(TlvSegments::new(&data).count(), 0);
    }
}
