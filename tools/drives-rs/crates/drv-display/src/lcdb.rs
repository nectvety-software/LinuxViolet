//! PM6150L LCD bias supply (the panel's AVDD/AVEE).
//!
//! Violet's panel takes both positive and negative bias from the PM6150L
//! LCDB block at SPMI address `0xec00` on slave 5.  The voltages themselves
//! are programmed by the bootloader and left alone; the OS only has to
//! enable the module before the panel powers on and disable it after the
//! panel is asleep.

use drv_core::bus::Spmi;
use drv_core::Result;
use drv_soc::pmic;

/// Register offsets inside the LCDB peripheral.
pub mod regs {
    /// Module enable.
    pub const MODULE_EN: u8 = 0x46;
    pub const MODULE_EN_BIT: u8 = 1 << 7;
    /// Positive-bias (LDO) enable.
    pub const LDO_EN: u8 = 0x48;
    pub const LDO_EN_BIT: u8 = 1 << 7;
    /// Negative-bias (NCP) enable.
    pub const NCP_EN: u8 = 0x4a;
    pub const NCP_EN_BIT: u8 = 1 << 7;
}

/// LCDB driver.
pub struct Lcdb<'a, S: Spmi> {
    spmi: &'a mut S,
    enabled: bool,
}

impl<'a, S: Spmi> Lcdb<'a, S> {
    pub fn new(spmi: &'a mut S) -> Self {
        Self { spmi, enabled: false }
    }

    pub fn is_enabled(&self) -> bool {
        self.enabled
    }

    fn write(&mut self, reg: u8, value: u8) -> Result<()> {
        self.spmi.write_u8(
            pmic::slave::PM6150L_SECONDARY,
            pmic::pm6150l::LCDB,
            reg,
            value,
        )
    }

    /// Enable positive and negative bias, then the module.
    pub fn enable(&mut self) -> Result<()> {
        if self.enabled {
            return Ok(());
        }
        self.write(regs::LDO_EN, regs::LDO_EN_BIT)?;
        self.write(regs::NCP_EN, regs::NCP_EN_BIT)?;
        self.write(regs::MODULE_EN, regs::MODULE_EN_BIT)?;
        self.enabled = true;
        Ok(())
    }

    /// Disable the module and both bias rails.
    pub fn disable(&mut self) -> Result<()> {
        if !self.enabled {
            return Ok(());
        }
        self.write(regs::MODULE_EN, 0)?;
        self.write(regs::NCP_EN, 0)?;
        self.write(regs::LDO_EN, 0)?;
        self.enabled = false;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use drv_core::Result;

    #[derive(Default)]
    struct MockSpmi {
        mem: std::rc::Rc<std::cell::RefCell<std::collections::BTreeMap<(u8, u16, u8), u8>>>,
    }
    impl Spmi for MockSpmi {
        fn read(&mut self, s: u8, a: u16, r: u8, out: &mut [u8]) -> Result<()> {
            let mem = self.mem.borrow();
            for (i, b) in out.iter_mut().enumerate() {
                *b = *mem.get(&(s, a, r + i as u8)).unwrap_or(&0);
            }
            Ok(())
        }
        fn write(&mut self, s: u8, a: u16, r: u8, bytes: &[u8]) -> Result<()> {
            let mut mem = self.mem.borrow_mut();
            for (i, b) in bytes.iter().enumerate() {
                mem.insert((s, a, r + i as u8), *b);
            }
            Ok(())
        }
    }

    #[test]
    fn enable_disable_sequence() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut lcdb = Lcdb::new(&mut bus);
        assert!(!lcdb.is_enabled());
        lcdb.enable().unwrap();
        assert!(lcdb.is_enabled());
        assert_eq!(mem.borrow()[&(5, 0xec00, regs::LDO_EN)], regs::LDO_EN_BIT);
        assert_eq!(mem.borrow()[&(5, 0xec00, regs::NCP_EN)], regs::NCP_EN_BIT);
        assert_eq!(mem.borrow()[&(5, 0xec00, regs::MODULE_EN)], regs::MODULE_EN_BIT);
        // Enabling twice is a no-op, not an error.
        lcdb.enable().unwrap();
        lcdb.disable().unwrap();
        assert!(!lcdb.is_enabled());
        assert_eq!(mem.borrow()[&(5, 0xec00, regs::MODULE_EN)], 0);
        lcdb.disable().unwrap();
    }
}
