//! SPMI register-access framing.
//!
//! SPMI (System Power Management Interface) moves 8-bit data bytes each
//! followed by an odd-parity bit.  The PMIC arbiter hardware generates and
//! checks the parity, so a software driver only builds the data bytes:
//!
//! * command byte: `opcode[7:5] | priority[4] | slave_id[3:0]`
//! * two address bytes: `peripheral_address[15:8]`, `register_offset[7:0]`
//! * payload bytes
//!
//! A register read inserts a bus turnaround before the data instead of a
//! payload.  This module encodes both directions and the parity function the
//! hardware uses.

use drv_core::{Error, Result};

/// SPMI slave id (4 bits).
pub const MAX_SLAVE: u8 = 0x0f;

/// Command opcodes.
pub mod opcode {
    pub const REGISTER_READ: u8 = 0b000;
    pub const REGISTER_WRITE: u8 = 0b001;
    pub const EXT_REGISTER_READ: u8 = 0b010;
    pub const EXT_REGISTER_WRITE: u8 = 0b011;
}

/// Owner priority bit: 0 = arbiter/master, 1 = secondary master.
pub const PRIORITY_MASTER: u8 = 0;

/// Build a command byte.
pub const fn command(opcode: u8, priority: u8, slave: u8) -> u8 {
    ((opcode & 0x7) << 5) | ((priority & 1) << 4) | (slave & MAX_SLAVE)
}

/// Odd parity bit of one byte: the number of set bits including the parity
/// bit is always odd.
pub const fn odd_parity(byte: u8) -> u8 {
    (byte.count_ones() as u8) & 1 ^ 1
}

/// One register access target.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct RegisterAccess {
    pub slave: u8,
    pub address: u16,
    pub register: u8,
}

impl RegisterAccess {
    pub const fn new(slave: u8, address: u16, register: u8) -> Self {
        Self { slave, address, register }
    }

    /// Header bytes shared by reads and writes.
    fn header(&self, opcode: u8, out: &mut [u8]) -> Result<usize> {
        if out.len() < 3 {
            return Err(Error::Overflow);
        }
        out[0] = command(opcode, PRIORITY_MASTER, self.slave);
        out[1] = (self.address >> 8) as u8;
        out[2] = self.register;
        Ok(3)
    }

    /// Encode a register write.  Returns the number of bytes written to `out`.
    pub fn encode_write(&self, data: &[u8], out: &mut [u8]) -> Result<usize> {
        let n = self.header(opcode::REGISTER_WRITE, out)?;
        if out.len() < n + data.len() {
            return Err(Error::Overflow);
        }
        out[n..n + data.len()].copy_from_slice(data);
        Ok(n + data.len())
    }

    /// Encode a register read request (master-to-slave phase only).
    pub fn encode_read(&self, out: &mut [u8]) -> Result<usize> {
        self.header(opcode::REGISTER_READ, out)
    }

    /// Decode a response frame from a read: the data follows the turnaround.
    pub fn decode_read<'a>(&self, frame: &'a [u8]) -> Result<&'a [u8]> {
        if frame.len() < 3 {
            return Err(Error::Protocol);
        }
        if frame[0] & 0x0f != self.slave || frame[1] != (self.address >> 8) as u8 || frame[2] != self.register {
            return Err(Error::Protocol);
        }
        Ok(&frame[3..])
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parity_is_odd() {
        for b in [0u8, 1, 2, 3, 0x55, 0xaa, 0xff, 0x0f] {
            let p = odd_parity(b);
            assert_eq!((b.count_ones() + p as u32) % 2, 1, "byte {b:#x} parity {p}");
        }
    }

    #[test]
    fn command_byte_layout() {
        assert_eq!(command(opcode::REGISTER_WRITE, 0, 5), 0x25);
        assert_eq!(command(opcode::REGISTER_READ, 0, 0), 0x00);
        assert_eq!(command(opcode::EXT_REGISTER_WRITE, 1, 0xf), 0x7f);
    }

    #[test]
    fn encodes_a_write() {
        let acc = RegisterAccess::new(5, 0xd800, 0x46);
        let mut out = [0u8; 5];
        let n = acc.encode_write(&[0x80, 0x01], &mut out).unwrap();
        assert_eq!(n, 5);
        assert_eq!(out, [0x25, 0xd8, 0x46, 0x80, 0x01]);
    }

    #[test]
    fn encodes_a_read() {
        let acc = RegisterAccess::new(0, 0x3100, 0x84);
        let mut out = [0u8; 3];
        assert_eq!(acc.encode_read(&mut out), Ok(3));
        assert_eq!(out, [0x00, 0x31, 0x84]);
        assert_eq!(acc.decode_read(&[0x00, 0x31, 0x84, 0xab, 0xcd]), Ok(&[0xab, 0xcd][..]));
        assert_eq!(acc.decode_read(&[0x00, 0x31, 0x85, 0xab]), Err(Error::Protocol));
        assert_eq!(acc.decode_read(&[0x00]), Err(Error::Protocol));
    }

    #[test]
    fn short_buffers_are_rejected() {
        let acc = RegisterAccess::new(0, 0, 0);
        let mut small = [0u8; 2];
        assert_eq!(acc.encode_read(&mut small), Err(Error::Overflow));
        let mut three = [0u8; 3];
        assert_eq!(acc.encode_write(&[1], &mut three), Err(Error::Overflow));
    }
}
