//! LPASS audio front-end and macro register blocks.
//!
//! Addresses from the violet DT (vendor `sm6150-audio-overlay.dtsi` and the
//! mainline port):
//!
//! | block | address |
//! |---|---|
//! | tx macro | `0x62ec0000` (swr2 at `0x62ed0000`, IRQ 137) |
//! | rx macro | `0x62ee0000` (swr1 at `0x62ef0000`, IRQ 138) |
//! | va macro | `0x62f20000` |
//!
//! The AFE is on the ADSP; the AP only configures ports through APR/QMI.

use drv_core::{Error, Result};
use drv_soc::sm6150;

/// Register offsets inside a LPASS codec macro.
pub mod macro_regs {
    /// Master enable.
    pub const ENABLE: u32 = 0x0000;
    pub const ENABLE_BIT: u32 = 1 << 0;
    /// MCLK control.
    pub const MCLK_CTL: u32 = 0x0004;
    /// Digital core configuration.
    pub const DCO_CTL: u32 = 0x0008;
    /// RX/TX path enable.
    pub const PATH_EN: u32 = 0x000c;
    /// Interrupt status.
    pub const INT_STATUS: u32 = 0x0010;
}

/// Macro instances with their base addresses.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Macro {
    Tx,
    Rx,
    Va,
}

impl Macro {
    pub const fn base(self) -> u64 {
        match self {
            Macro::Tx => sm6150::LPASS_TX_MACRO,
            Macro::Rx => sm6150::LPASS_RX_MACRO,
            Macro::Va => sm6150::LPASS_VA_MACRO,
        }
    }

    pub const fn name(self) -> &'static str {
        match self {
            Macro::Tx => "tx_macro",
            Macro::Rx => "rx_macro",
            Macro::Va => "va_macro",
        }
    }
}

/// AFE port ids (from the mainline DT `q6afedai` children).
pub const PRIMARY_MI2S_RX: u16 = 16;
pub const SECONDARY_MI2S_RX: u16 = 18;
pub const QUATERNARY_MI2S_RX: u16 = 22;

/// Front-end DAI ids.
pub const MSM_FRONTEND_DAI_MULTIMEDIA1: u16 = 1;
pub const MSM_FRONTEND_DAI_MULTIMEDIA2: u16 = 2;
pub const MSM_FRONTEND_DAI_MULTIMEDIA3: u16 = 3;

/// Number of serial-data lines the AFE can drive.
pub const MAX_SD_LINES: u8 = 4;

/// Supported sample rates.
pub const SAMPLE_RATES: [u32; 8] = [8_000, 16_000, 32_000, 44_100, 48_000, 96_000, 192_000, 384_000];

/// One AFE port configuration.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct AfePort {
    pub id: u16,
    /// Bit mask of serial-data lines used.
    pub sd_lines: u8,
    pub channels: u8,
    pub bits: u8,
    pub rate_hz: u32,
}

impl AfePort {
    /// Validate against the hardware limits.
    pub fn validate(&self) -> Result<()> {
        if self.channels == 0 || self.channels > 8 {
            return Err(Error::InvalidArgument);
        }
        if !matches!(self.bits, 16 | 24 | 32) {
            return Err(Error::InvalidArgument);
        }
        if !SAMPLE_RATES.contains(&self.rate_hz) {
            return Err(Error::InvalidArgument);
        }
        if self.sd_lines == 0 || self.sd_lines & !((1 << MAX_SD_LINES) - 1) != 0 {
            return Err(Error::InvalidArgument);
        }
        Ok(())
    }

    /// Bit clock: rate * bits * channels.
    pub const fn bit_clock_hz(&self) -> u32 {
        self.rate_hz * self.bits as u32 * self.channels as u32
    }

    /// Number of serial-data lines needed for the channel count.
    pub const fn required_lines(&self) -> u8 {
        ((self.channels as u32 * self.bits as u32 + 31) / 32) as u8
    }

    /// True when the port is coherent (enough lines for its channels).
    pub fn is_coherent(&self) -> bool {
        self.required_lines() <= self.sd_lines.count_ones() as u8
    }

    /// Human-readable port name.
    pub fn name(&self) -> &'static str {
        match self.id {
            PRIMARY_MI2S_RX => "PRIMARY_MI2S_RX",
            SECONDARY_MI2S_RX => "SECONDARY_MI2S_RX",
            QUATERNARY_MI2S_RX => "QUATERNARY_MI2S_RX",
            _ => "AFE_PORT",
        }
    }
}

/// The macro register block.
pub struct LpassMacro {
    instance: Macro,
    enabled: bool,
}

impl LpassMacro {
    pub const fn new(instance: Macro) -> Self {
        Self { instance, enabled: false }
    }

    pub const fn instance(&self) -> Macro {
        self.instance
    }

    pub const fn base(&self) -> u64 {
        self.instance.base()
    }

    pub const fn is_enabled(&self) -> bool {
        self.enabled
    }

    /// Enable the macro.  Returns the value written to the ENABLE register.
    pub fn enable(&mut self) -> u32 {
        self.enabled = true;
        macro_regs::ENABLE_BIT
    }

    /// Disable it.
    pub fn disable(&mut self) -> u32 {
        self.enabled = false;
        0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn macro_addresses_come_from_the_dt() {
        assert_eq!(Macro::Tx.base(), 0x62ec_0000);
        assert_eq!(Macro::Rx.base(), 0x62ee_0000);
        assert_eq!(Macro::Va.base(), 0x62f2_0000);
        assert_eq!(Macro::Tx.name(), "tx_macro");
    }

    #[test]
    fn afe_port_validation() {
        let p = AfePort { id: PRIMARY_MI2S_RX, sd_lines: 1, channels: 2, bits: 16, rate_hz: 48_000 };
        assert_eq!(p.validate(), Ok(()));
        assert_eq!(p.bit_clock_hz(), 48_000 * 16 * 2);
        assert_eq!(p.required_lines(), 1);
        assert!(p.is_coherent());
        assert_eq!(p.name(), "PRIMARY_MI2S_RX");

        assert_eq!(AfePort { channels: 0, ..p }.validate(), Err(Error::InvalidArgument));
        assert_eq!(AfePort { bits: 20, ..p }.validate(), Err(Error::InvalidArgument));
        assert_eq!(AfePort { rate_hz: 12_345, ..p }.validate(), Err(Error::InvalidArgument));
        assert_eq!(AfePort { sd_lines: 0, ..p }.validate(), Err(Error::InvalidArgument));
        assert_eq!(AfePort { sd_lines: 0x10, ..p }.validate(), Err(Error::InvalidArgument));
        // 24-bit stereo needs 2 lines' worth of 32-bit words
        let p24 = AfePort { bits: 24, ..p };
        assert_eq!(p24.required_lines(), 2);
        assert!(!p24.is_coherent());
    }

    #[test]
    fn port_ids_match_the_dt() {
        assert_eq!(PRIMARY_MI2S_RX, 16);
        assert_eq!(SECONDARY_MI2S_RX, 18);
        assert_eq!(QUATERNARY_MI2S_RX, 22);
        assert_eq!(MSM_FRONTEND_DAI_MULTIMEDIA1, 1);
    }

    #[test]
    fn macro_enable_state() {
        let mut m = LpassMacro::new(Macro::Rx);
        assert!(!m.is_enabled());
        assert_eq!(m.enable(), macro_regs::ENABLE_BIT);
        assert!(m.is_enabled());
        assert_eq!(m.disable(), 0);
        assert!(!m.is_enabled());
        assert_eq!(m.base(), 0x62ee_0000);
    }
}
