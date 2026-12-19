//! SoundWire protocol: frame geometry, bank switching and device identity.
//!
//! The WCD9375 is a SoundWire slave on two masters on violet:
//! swr1 (RX, `0x62ef0000`, IRQ 138, slave address 4) and swr2 (TX,
//! `0x62ed0000`, IRQ 137, slave address 3).
//!
//! A SoundWire frame is a grid of rows x columns of 1..8 bit words driven by
//! the master clock; each slave owns data ports (DP0 = identity, DP1
//! interrupts, DP2..n audio) mapped into the frame.  Registers are banked:
//! write the bank to SCP_ADDR, then access the register.

use drv_core::Result;

/// Broadcast address every slave listens to.
pub const ADDR_BROADCAST: u8 = 0x0f;
/// First usable slave address (0 = unenumerated, 0xf = broadcast).
pub const ADDR_FIRST_SLAVE: u8 = 1;

/// Register addresses shared by all SoundWire devices.
pub mod regs {
    /// Device identity (hardware version, vendor, device, class).
    pub const DEVID_HI: u8 = 0x00;
    pub const DEVID_LO: u8 = 0x01;
    /// Device number, assigned by the master.
    pub const DEV_NUM: u8 = 0x02;
    /// Master control port.
    pub const MCP_CTRL: u8 = 0x40;
    pub const MCP_CONFIG: u8 = 0x41;
    pub const MCP_CLKCTRL: u8 = 0x42;
    pub const MCP_SYNC: u8 = 0x44;
    /// Slave control port.
    pub const SCP_CTRL: u8 = 0x40;
    pub const SCP_ADDR: u8 = 0x40;
    pub const SCP_INTSTAT: u8 = 0x41;
    /// Bank select bit inside SCP_CTRL.
    pub const BANK_BIT: u8 = 1 << 0;
    /// Frame shape programmed by the master.
    pub const FRAME_CTRL: u8 = 0x45;
    /// Data port 0: device identity string.
    pub const DP0: u8 = 0x60;
}

/// Frame geometry.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct FrameShape {
    pub rows: u8,
    pub cols: u8,
    /// Bits per word (1..8).
    pub word_bits: u8,
}

impl FrameShape {
    pub const fn new(rows: u8, cols: u8, word_bits: u8) -> Self {
        Self { rows, cols, word_bits }
    }

    /// 48 kHz audio with 2 channels at 24 bits fits in a 50-row frame with a
    /// 1250 kHz frame clock, which is what the LPASS uses for the codec.
    pub const AUDIO_48K_2CH: FrameShape = FrameShape::new(50, 2, 1);

    pub const fn is_valid(&self) -> bool {
        self.rows >= 1 && self.cols >= 1 && self.word_bits >= 1 && self.word_bits <= 8
    }

    /// Frame length in bits.
    pub const fn bit_len(&self) -> u32 {
        self.rows as u32 * self.cols as u32 * self.word_bits as u32
    }

    /// Bits reserved for a data port of `channels` x `width` bits.
    pub const fn port_bits(channels: u8, width: u8) -> u32 {
        channels as u32 * width as u32
    }
}

/// One SoundWire slave as seen on a master.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SlaveId {
    pub address: u8,
    pub vendor: u16,
    pub device: u16,
}

/// Enumerate slaves by pinging addresses 1..=14 and collecting those that
/// answer with a device id.
///
/// `read` is the master's slave-register read (DP0 identity).
pub fn enumerate(mut read: impl FnMut(u8, u8) -> Result<u16>, out: &mut [SlaveId]) -> Result<usize> {
    let mut n = 0;
    for address in ADDR_FIRST_SLAVE..=14 {
        if let Ok(id) = read(address, regs::DP0) {
            if n < out.len() {
                out[n] = SlaveId { address, vendor: id & 0xff, device: id >> 8 };
            }
            n += 1;
        }
    }
    Ok(n)
}

/// Banked register access on a slave.
#[derive(Debug, Clone, Copy)]
pub struct BankedAccess {
    pub address: u8,
    pub bank: u8,
}

impl BankedAccess {
    pub const fn new(address: u8, bank: u8) -> Self {
        Self { address, bank }
    }

    /// Byte that selects this bank in SCP_ADDR.
    pub const fn bank_select(&self) -> u8 {
        (self.bank & 1) << 0
    }

    /// Validate a register address (0x40..0x7f is the control space,
    /// 0x60.. is the data port space).
    pub const fn is_control(reg: u8) -> bool {
        reg >= 0x40 && reg <= 0x5f
    }

    pub const fn is_data_port(reg: u8) -> bool {
        reg >= 0x60
    }

    /// The banked register address: data ports ignore banking.
    pub fn effective_reg(&self, reg: u8) -> u8 {
        if Self::is_control(reg) {
            reg
        } else {
            reg
        }
    }
}

/// A frame slot assignment for one data port.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PortConfig {
    pub port: u8,
    pub offset: u16,
    pub block_group_count: u8,
    pub hstart: u8,
    pub hstop: u8,
    pub lane_ctrl: u8,
    pub block_pack_mode: u8,
    pub word_length: u8,
}

impl PortConfig {
    /// Number of bits one block of this port occupies.
    pub const fn block_bits(&self, word_bits: u8) -> u32 {
        self.block_group_count as u32 * word_bits as u32
    }

    /// Validate the port fits the frame.
    pub fn fits(&self, frame: &FrameShape) -> bool {
        (self.offset as u32) + self.block_bits(frame.word_bits) <= frame.bit_len()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn frame_geometry() {
        let f = FrameShape::AUDIO_48K_2CH;
        assert!(f.is_valid());
        assert_eq!(f.bit_len(), 100);
        assert_eq!(FrameShape::port_bits(2, 24), 48);
        assert!(!FrameShape::new(0, 1, 1).is_valid());
        assert!(!FrameShape::new(1, 1, 9).is_valid());
    }

    #[test]
    fn enumeration_collects_answering_slaves() {
        use drv_core::Error;
        // Slaves 3 and 4 answer, everything else NAKs.
        let mut ids = [SlaveId { address: 0, vendor: 0, device: 0 }; 8];
        let n = enumerate(
            |addr, reg| {
                assert_eq!(reg, regs::DP0);
                match addr {
                    3 => Ok(0x0217),
                    4 => Ok(0x0218),
                    _ => Err(Error::Io),
                }
            },
            &mut ids,
        )
        .unwrap();
        assert_eq!(n, 2);
        assert_eq!(ids[0].address, 3);
        assert_eq!(ids[0].vendor, 0x17);
        assert_eq!(ids[0].device, 0x02);
        assert_eq!(ids[1].address, 4);
    }

    #[test]
    fn banked_access() {
        assert!(BankedAccess::is_control(0x40));
        assert!(!BankedAccess::is_control(0x60));
        assert!(BankedAccess::is_data_port(0x60));
        let a = BankedAccess::new(4, 1);
        assert_eq!(a.bank_select(), 1);
        assert_eq!(BankedAccess::new(4, 0).bank_select(), 0);
        assert_eq!(a.effective_reg(0x46), 0x46);
    }

    #[test]
    fn port_must_fit_the_frame() {
        let frame = FrameShape::AUDIO_48K_2CH;
        let p = PortConfig {
            port: 1,
            offset: 0,
            block_group_count: 2,
            hstart: 0,
            hstop: 0,
            lane_ctrl: 0,
            block_pack_mode: 0,
            word_length: 0,
        };
        assert_eq!(p.block_bits(1), 2);
        assert!(p.fits(&frame));
        let p = PortConfig { offset: 98, ..p };
        assert!(p.fits(&frame)); // 98 + 2 <= 100
        let p = PortConfig { offset: 99, ..p };
        assert!(!p.fits(&frame));
    }
}
