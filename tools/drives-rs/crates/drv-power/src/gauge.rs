//! PM6150 ADC (VADC5) battery measurements.
//!
//! The PM6150 SPMI ADC at `0x3100` exposes the pack sense channels listed in
//! [`drv_soc::pmic::adc_channel`].  VBAT_SNS is channel `0x84` - the channel
//! mainline had to add to `pm6150.dtsi` before userspace could read pack
//! voltage at all.
//!
//! ADC5 conversions are 15-bit results against a 1.875 V reference; the
//! per-channel voltage divider is described by the channel configuration.

use drv_core::bus::Spmi;
use drv_core::{Error, Result};
use drv_soc::pmic;

/// ADC5 reference voltage in microvolts.
pub const VREF_UV: u32 = 1_875_000;
/// Full-scale code of the 15-bit ADC.
pub const FULL_SCALE: u32 = 0x7fff;

/// Register offsets inside the VADC peripheral.
pub mod regs {
    /// Status register: conversion ready bit.
    pub const STATUS: u8 = 0x08;
    /// Channel select.
    pub const CHAN_SEL: u8 = 0x04;
    /// Conversion start.
    pub const CONV_REQ: u8 = 0x0a;
    /// Result, 16-bit little endian.
    pub const RESULT_LO: u8 = 0x0c;
    /// per-channel configuration block stride.
    pub const CHAN_STRIDE: u16 = 0x100;
    /// Offset inside a channel block: enable.
    pub const CHAN_ENABLE: u8 = 0x00;
    /// Offset inside a channel block: 1/3 divider for the battery channel.
    pub const CHAN_DIV3: u8 = 0x04;
}

/// Bit in `STATUS` signalling a finished conversion.
pub const STATUS_READY: u8 = 1 << 0;

/// ADC driver.
pub struct Vadc<'a, S: Spmi> {
    spmi: &'a mut S,
    slave: u8,
    base: u16,
}

impl<'a, S: Spmi> Vadc<'a, S> {
    /// PM6150's ADC.
    pub fn pm6150(spmi: &'a mut S) -> Self {
        Self { spmi, slave: pmic::slave::PM6150, base: pmic::pm6150::VADC }
    }

    /// PM6150L's ADC.
    pub fn pm6150l(spmi: &'a mut S) -> Self {
        Self { spmi, slave: pmic::slave::PM6150L, base: pmic::pm6150l::VADC }
    }

    fn read(&mut self, reg: u8) -> Result<u8> {
        self.spmi.read_u8(self.slave, self.base, reg)
    }

    fn write(&mut self, reg: u8, value: u8) -> Result<()> {
        self.spmi.write_u8(self.slave, self.base, reg, value)
    }

    fn chan_reg(&self, channel: u8, offset: u8) -> u16 {
        self.base + channel as u16 * regs::CHAN_STRIDE + offset as u16
    }

    /// Read the raw 15-bit code of a channel.
    pub fn read_raw(&mut self, channel: u8) -> Result<u16> {
        self.write(regs::CHAN_SEL, channel)?;
        self.write(regs::CONV_REQ, 0x01)?;
        // Bounded poll: a wedged ADC must not hang the caller.
        for _ in 0..10_000 {
            if self.read(regs::STATUS)? & STATUS_READY != 0 {
                let lo = self.read(regs::RESULT_LO)? as u16;
                let hi = self.read(regs::RESULT_LO + 1)? as u16;
                return Ok(((hi << 8) | lo) & FULL_SCALE as u16);
            }
        }
        Err(Error::Timeout)
    }

    /// Convert a raw code to microvolts at the pin.
    pub fn code_to_uv(code: u16) -> u32 {
        // 64-bit intermediate: 0x7fff * 1.875e6 overflows u32.
        ((code as u64 & FULL_SCALE as u64) * VREF_UV as u64 / FULL_SCALE as u64) as u32
    }

    /// Voltage at the pin in microvolts.
    pub fn read_uv(&mut self, channel: u8) -> Result<u32> {
        Ok(Self::code_to_uv(self.read_raw(channel)?))
    }

    /// Pack voltage in millivolts, undoing the 1/3 divider the battery
    /// channel uses.
    pub fn vbat_mv(&mut self) -> Result<u32> {
        let uv = self.read_uv(pmic::adc_channel::VBAT_SNS)?;
        Ok(uv * 3 / 1000)
    }

    /// Configure the battery channel's divider.
    pub fn configure_vbat_channel(&mut self) -> Result<()> {
        let reg = self.chan_reg(pmic::adc_channel::VBAT_SNS, regs::CHAN_DIV3);
        self.spmi.write_u8(self.slave, reg, 0, 0x01)?;
        let reg = self.chan_reg(pmic::adc_channel::VBAT_SNS, regs::CHAN_ENABLE);
        self.spmi.write_u8(self.slave, reg, 0, 0x01)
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
            for (i, b) in out.iter_mut().enumerate() {
                *b = *self.mem.borrow().get(&(s, a, r + i as u8)).unwrap_or(&0);
            }
            Ok(())
        }
        fn write(&mut self, s: u8, a: u16, r: u8, bytes: &[u8]) -> Result<()> {
            for (i, b) in bytes.iter().enumerate() {
                self.mem.borrow_mut().insert((s, a, r + i as u8), *b);
            }
            Ok(())
        }
    }

    #[test]
    fn code_conversion() {
        assert_eq!(Vadc::<MockSpmi>::code_to_uv(0), 0);
        assert_eq!(Vadc::<MockSpmi>::code_to_uv(FULL_SCALE as u16), VREF_UV);
        // half scale is half the reference, modulo integer truncation
        assert_eq!(Vadc::<MockSpmi>::code_to_uv(0x4000), 937_528);
    }

    #[test]
    fn reads_a_conversion() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        mem.borrow_mut().insert((0, pmic::pm6150::VADC, regs::STATUS), STATUS_READY);
        // 0x2000 -> 1/4 of 1.875 V = 468750 uV
        mem.borrow_mut().insert((0, pmic::pm6150::VADC, regs::RESULT_LO), 0x00);
        mem.borrow_mut().insert((0, pmic::pm6150::VADC, regs::RESULT_LO + 1), 0x20);
        let mut adc = Vadc::pm6150(&mut bus);
        assert_eq!(adc.read_raw(pmic::adc_channel::VBAT_SNS), Ok(0x2000));
        assert_eq!(adc.read_uv(pmic::adc_channel::VBAT_SNS), Ok(468_764));
        // channel select was written
        assert_eq!(mem.borrow()[&(0, pmic::pm6150::VADC, regs::CHAN_SEL)], 0x84);
    }

    #[test]
    fn vbat_undoes_the_divider() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        mem.borrow_mut().insert((0, pmic::pm6150::VADC, regs::STATUS), STATUS_READY);
        // 0x5f90 -> 1.4 V at the pin -> 4.2 V pack after the x3 divider.
        mem.borrow_mut().insert((0, pmic::pm6150::VADC, regs::RESULT_LO), 0x90);
        mem.borrow_mut().insert((0, pmic::pm6150::VADC, regs::RESULT_LO + 1), 0x5f);
        let mut adc = Vadc::pm6150(&mut bus);
        let mv = adc.vbat_mv().unwrap();
        assert!((4195..4205).contains(&mv), "{mv}");
    }

    #[test]
    fn timeout_when_not_ready() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut adc = Vadc::pm6150(&mut bus);
        assert_eq!(adc.read_raw(0x84), Err(drv_core::Error::Timeout));
    }

    #[test]
    fn configure_channel_writes_div3_and_enable() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut adc = Vadc::pm6150(&mut bus);
        adc.configure_vbat_channel().unwrap();
        let base = pmic::pm6150::VADC + 0x84 * regs::CHAN_STRIDE;
        assert_eq!(mem.borrow()[&(0, base + regs::CHAN_DIV3 as u16, 0)], 1);
        assert_eq!(mem.borrow()[&(0, base + regs::CHAN_ENABLE as u16, 0)], 1);
    }
}
