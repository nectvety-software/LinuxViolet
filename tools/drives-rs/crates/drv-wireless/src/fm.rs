//! FM radio control channel.
//!
//! The WCN3990 integrates the FM receiver; the host controls it through a
//! small HCI-like channel with a 16-bit opcode, a length and a payload.
//! Responses are `opcode | status | data`.
//!
//! The state machine below is the part that is fully known: power, band
//! selection, tuning, seeking and RDS all have strict ordering.

use drv_core::{Error, Result};

/// FM command opcodes (control channel).
pub mod opcode {
    pub const POWER_UP: u16 = 0x0001;
    pub const POWER_DOWN: u16 = 0x0002;
    pub const SET_BAND: u16 = 0x0003;
    pub const TUNE: u16 = 0x0004;
    pub const SEEK: u16 = 0x0005;
    pub const SET_MUTE: u16 = 0x0006;
    pub const RDS_ENABLE: u16 = 0x0007;
    pub const GET_RSSI: u16 = 0x0008;
}

/// FM band limits.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Band {
    pub min_khz: u32,
    pub max_khz: u32,
    pub step_khz: u32,
}

/// European/US band: 87.5 - 108.0 MHz, 100 kHz steps.
pub const BAND_FM: Band = Band { min_khz: 87_500, max_khz: 108_000, step_khz: 100 };
/// Japanese band: 76 - 90 MHz.
pub const BAND_FM_JAPAN: Band = Band { min_khz: 76_000, max_khz: 90_000, step_khz: 100 };

impl Band {
    pub fn contains(&self, khz: u32) -> bool {
        khz >= self.min_khz && khz <= self.max_khz
    }

    /// Snap a frequency to the band's grid, clamped to the band.
    pub fn snap(&self, khz: u32) -> u32 {
        let k = khz.clamp(self.min_khz, self.max_khz);
        self.min_khz + ((k - self.min_khz) / self.step_khz) * self.step_khz
    }

    /// Next station frequency (with wrap) for seeking.
    pub fn next(&self, khz: u32) -> u32 {
        let n = self.snap(khz) + self.step_khz;
        if n > self.max_khz {
            self.min_khz
        } else {
            n
        }
    }
}

/// Driver state.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FmState {
    Off,
    Powered,
    Tuned { khz: u32 },
    Muted { khz: u32 },
}

/// FM receiver.
#[derive(Debug, Clone, Copy)]
pub struct FmRadio {
    state: FmState,
    band: Band,
    rds: bool,
}

impl FmRadio {
    pub const fn new() -> Self {
        Self { state: FmState::Off, band: BAND_FM, rds: false }
    }

    pub const fn state(&self) -> FmState {
        self.state
    }

    pub const fn band(&self) -> Band {
        self.band
    }

    pub const fn rds_enabled(&self) -> bool {
        self.rds
    }

    /// Power the receiver up.
    pub fn power_up(&mut self) -> Result<u16> {
        if self.state != FmState::Off {
            return Err(Error::Busy);
        }
        self.state = FmState::Powered;
        Ok(opcode::POWER_UP)
    }

    /// Power it down.
    pub fn power_down(&mut self) -> Result<u16> {
        if self.state == FmState::Off {
            return Err(Error::NotReady);
        }
        self.state = FmState::Off;
        self.rds = false;
        Ok(opcode::POWER_DOWN)
    }

    /// Select a band before tuning.
    pub fn set_band(&mut self, band: Band) -> Result<u16> {
        if self.state == FmState::Off {
            return Err(Error::NotReady);
        }
        if band.min_khz >= band.max_khz || band.step_khz == 0 {
            return Err(Error::InvalidArgument);
        }
        self.band = band;
        Ok(opcode::SET_BAND)
    }

    /// Tune to a frequency (snapped to the band grid).
    pub fn tune(&mut self, khz: u32) -> Result<(u16, u32)> {
        if self.state == FmState::Off {
            return Err(Error::NotReady);
        }
        if !self.band.contains(khz) {
            return Err(Error::InvalidArgument);
        }
        let f = self.band.snap(khz);
        self.state = FmState::Tuned { khz: f };
        Ok((opcode::TUNE, f))
    }

    /// Mute or unmute the current station.
    pub fn set_mute(&mut self, mute: bool) -> Result<u16> {
        match self.state {
            FmState::Tuned { khz } if mute => {
                self.state = FmState::Muted { khz };
                Ok(opcode::SET_MUTE)
            }
            FmState::Muted { khz } if !mute => {
                self.state = FmState::Tuned { khz };
                Ok(opcode::SET_MUTE)
            }
            FmState::Tuned { .. } | FmState::Muted { .. } => Ok(opcode::SET_MUTE),
            _ => Err(Error::NotReady),
        }
    }

    /// Enable/disable RDS decoding (only while tuned).
    pub fn set_rds(&mut self, on: bool) -> Result<u16> {
        if !matches!(self.state, FmState::Tuned { .. } | FmState::Muted { .. }) {
            return Err(Error::NotReady);
        }
        self.rds = on;
        Ok(opcode::RDS_ENABLE)
    }

    /// Seek upward from the current frequency, wrapping at the band edge.
    pub fn seek(&mut self) -> Result<(u16, u32)> {
        let cur = match self.state {
            FmState::Tuned { khz } | FmState::Muted { khz } => khz,
            _ => return Err(Error::NotReady),
        };
        let next = self.band.next(cur);
        self.state = FmState::Tuned { khz: next };
        Ok((opcode::SEEK, next))
    }

    /// Encode a command frame: `opcode LE | len | payload`.
    pub fn encode(opcode: u16, payload: &[u8], out: &mut [u8]) -> Result<usize> {
        let need = 3 + payload.len();
        if out.len() < need || payload.len() > u8::MAX as usize {
            return Err(Error::Overflow);
        }
        out[0..2].copy_from_slice(&opcode.to_le_bytes());
        out[2] = payload.len() as u8;
        out[3..need].copy_from_slice(payload);
        Ok(need)
    }

    /// Encode a tune frame with the 32-bit frequency.
    pub fn encode_tune(khz: u32, out: &mut [u8]) -> Result<usize> {
        Self::encode(opcode::TUNE, &khz.to_le_bytes(), out)
    }
}

impl Default for FmRadio {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn band_math() {
        assert!(BAND_FM.contains(100_000));
        assert!(!BAND_FM.contains(76_500));
        assert!(BAND_FM_JAPAN.contains(76_500));
        assert_eq!(BAND_FM.snap(98_123), 98_100);
        assert_eq!(BAND_FM.snap(120_000), 108_000);
        assert_eq!(BAND_FM.snap(10_000), 87_500);
        assert_eq!(BAND_FM.next(108_000), 87_500);
        assert_eq!(BAND_FM.next(98_000), 98_100);
    }

    #[test]
    fn state_machine_order() {
        let mut fm = FmRadio::new();
        assert_eq!(fm.tune(98_000), Err(Error::NotReady));
        assert_eq!(fm.power_up(), Ok(opcode::POWER_UP));
        assert_eq!(fm.power_up(), Err(Error::Busy));
        assert_eq!(fm.set_band(BAND_FM_JAPAN), Ok(opcode::SET_BAND));
        assert_eq!(fm.band(), BAND_FM_JAPAN);
        assert_eq!(fm.set_band(Band { min_khz: 100, max_khz: 50, step_khz: 0 }), Err(Error::InvalidArgument));
        assert_eq!(fm.tune(80_000), Ok((opcode::TUNE, 80_000)));
        assert_eq!(fm.state(), FmState::Tuned { khz: 80_000 });
        assert_eq!(fm.tune(100_000), Err(Error::InvalidArgument));
        assert_eq!(fm.set_mute(true), Ok(opcode::SET_MUTE));
        assert_eq!(fm.state(), FmState::Muted { khz: 80_000 });
        assert_eq!(fm.set_mute(true), Ok(opcode::SET_MUTE)); // already muted, still ok
        assert_eq!(fm.set_mute(false), Ok(opcode::SET_MUTE));
        assert_eq!(fm.state(), FmState::Tuned { khz: 80_000 });
        assert_eq!(fm.set_rds(true), Ok(opcode::RDS_ENABLE));
        assert!(fm.rds_enabled());
        assert_eq!(fm.seek(), Ok((opcode::SEEK, 80_100)));
        assert_eq!(fm.power_down(), Ok(opcode::POWER_DOWN));
        assert_eq!(fm.state(), FmState::Off);
        assert!(!fm.rds_enabled());
        assert_eq!(fm.power_down(), Err(Error::NotReady));
    }

    #[test]
    fn seek_wraps() {
        let mut fm = FmRadio::new();
        fm.power_up().unwrap();
        fm.tune(108_000).unwrap();
        assert_eq!(fm.seek(), Ok((opcode::SEEK, 87_500)));
    }

    #[test]
    fn rds_needs_a_station() {
        let mut fm = FmRadio::new();
        assert_eq!(fm.set_rds(true), Err(Error::NotReady));
        fm.power_up().unwrap();
        assert_eq!(fm.set_rds(true), Err(Error::NotReady));
    }

    #[test]
    fn frame_encoding() {
        let mut out = [0u8; 16];
        let n = FmRadio::encode(opcode::POWER_UP, &[], &mut out).unwrap();
        assert_eq!(&out[..n], &[0x01, 0x00, 0x00]);
        let n = FmRadio::encode_tune(98_700, &mut out).unwrap();
        assert_eq!(&out[..n], &[0x04, 0x00, 0x04, 0x8c, 0x81, 0x01, 0x00]);
        let mut small = [0u8; 2];
        assert_eq!(FmRadio::encode(1, &[], &mut small), Err(Error::Overflow));
    }
}
