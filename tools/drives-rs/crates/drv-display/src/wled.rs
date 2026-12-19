//! PM6150L WLED5 backlight driver (SPMI).
//!
//! The WLED boost converter drives the panel's backlight strings.  Violet's
//! panel populates **two** strings; the mainline bring-up measured a
//! 1150 IRQ/s OVP (over-voltage protection) storm whenever the controller was
//! told four strings were enabled, because an enabled-but-open string makes
//! the boost retry forever.  This driver therefore:
//!
//! * refuses to enable more strings than the board declares,
//! * counts OVP interrupts and shuts the module down after a storm,
//! * programs a current limit instead of running the boost at its default.
//!
//! The peripheral sits at SPMI address `0xd800` on PM6150L slave 5
//! ([`drv_soc::pmic`]).  The register offsets are kept in [`regs`] as the one
//! place to correct them; the control logic and the OVP policy are complete.

use drv_core::bus::Spmi;
use drv_core::{Error, Result};
use drv_soc::pmic;

/// Register offsets inside the WLED5 peripheral.
pub mod regs {
    /// Interrupt status (read to clear handled bits).
    pub const INT_RT_STS: u8 = 0x10;
    /// Over-voltage protection latched status bit.
    pub const INT_OVP_BIT: u8 = 1 << 4;
    /// Boost enable / module control.
    pub const MOD_EN: u8 = 0x46;
    /// Module enable bit.
    pub const MOD_EN_BIT: u8 = 1 << 7;
    /// Current limit, in 2 mA steps.
    pub const IMAX: u8 = 0x4c;
    /// Brightness, 12 bits split low/high.
    pub const BRIGHTNESS_LSB: u8 = 0x4d;
    pub const BRIGHTNESS_MSB: u8 = 0x4e;
    /// String enable mask (one bit per string).
    pub const STRING_MASK: u8 = 0x60;
    /// CABC (content-adaptive backlight) control.
    pub const CABC_CTRL: u8 = 0x50;
    pub const CABC_EN_BIT: u8 = 1 << 7;
}

/// Highest 12-bit brightness value.
pub const MAX_BRIGHTNESS: u16 = 0x0fff;

/// Why the backlight was shut down.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WledFault {
    /// More strings enabled than populated.
    InvalidStrings,
    /// OVP storm: the boost converter is retrying into an open string.
    Overvoltage,
}

/// Backlight state.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WledState {
    Off,
    On,
    Fault(WledFault),
}

/// How many OVP interrupts mean "storm".
pub const OVP_STORM_THRESHOLD: u32 = 1000;

/// The WLED5 driver.
pub struct Wled5<'a, S: Spmi> {
    spmi: &'a mut S,
    /// Strings physically populated on this board.
    num_strings: u8,
    /// Current limit in microamps.
    current_limit_ua: u32,
    enabled_strings: u8,
    brightness: u16,
    ovp_events: u32,
    state: WledState,
}

impl<'a, S: Spmi> Wled5<'a, S> {
    /// `num_strings` comes from the board (2 on violet), `current_limit_ua`
    /// from the panel (25 mA on violet).
    pub fn new(spmi: &'a mut S, num_strings: u8, current_limit_ua: u32) -> Self {
        Self {
            spmi,
            num_strings: num_strings.clamp(1, 4),
            current_limit_ua,
            enabled_strings: 0,
            brightness: 0,
            ovp_events: 0,
            state: WledState::Off,
        }
    }

    pub fn state(&self) -> WledState {
        self.state
    }

    pub fn brightness(&self) -> u16 {
        self.brightness
    }

    pub fn ovp_events(&self) -> u32 {
        self.ovp_events
    }

    pub fn num_strings(&self) -> u8 {
        self.num_strings
    }

    fn write(&mut self, reg: u8, value: u8) -> Result<()> {
        self.spmi
            .write_u8(pmic::slave::PM6150L_SECONDARY, pmic::pm6150l::WLED, reg, value)
    }

    fn read(&mut self, reg: u8) -> Result<u8> {
        self.spmi
            .read_u8(pmic::slave::PM6150L_SECONDARY, pmic::pm6150l::WLED, reg)
    }

    /// Bring the boost up with the board's string mask and current limit.
    pub fn enable(&mut self) -> Result<()> {
        // Only populated strings may be enabled: this is the OVP-storm fix.
        self.enabled_strings = (1u8 << self.num_strings) - 1;
        self.write(regs::STRING_MASK, self.enabled_strings)?;
        // Current limit is programmed in 2 mA steps, rounded up.
        let steps = ((self.current_limit_ua + 1_999) / 2_000).min(0xff) as u8;
        self.write(regs::IMAX, steps)?;
        self.write(regs::MOD_EN, regs::MOD_EN_BIT)?;
        self.state = WledState::On;
        Ok(())
    }

    /// Shut the boost down.
    pub fn disable(&mut self) -> Result<()> {
        self.write(regs::MOD_EN, 0)?;
        self.enabled_strings = 0;
        self.state = WledState::Off;
        Ok(())
    }

    /// Set a 12-bit brightness value and program both halves.
    pub fn set_brightness(&mut self, value: u16) -> Result<()> {
        if self.state != WledState::On {
            return Err(Error::NotReady);
        }
        let v = value.min(MAX_BRIGHTNESS);
        self.write(regs::BRIGHTNESS_LSB, (v & 0xff) as u8)?;
        self.write(regs::BRIGHTNESS_MSB, (v >> 8) as u8)?;
        self.brightness = v;
        Ok(())
    }

    /// Enable content-adaptive backlight control.
    pub fn set_cabc(&mut self, on: bool) -> Result<()> {
        self.write(regs::CABC_CTRL, if on { regs::CABC_EN_BIT } else { 0 })
    }

    /// Handle one WLED interrupt.  Returns the state after handling.
    ///
    /// A single OVP event just increments the counter; a storm disables the
    /// module so the SPMI bus is not flooded (the measured failure mode).
    pub fn handle_interrupt(&mut self) -> Result<WledState> {
        let status = self.read(regs::INT_RT_STS)?;
        if status & regs::INT_OVP_BIT != 0 {
            self.ovp_events += 1;
            if self.ovp_events >= OVP_STORM_THRESHOLD {
                self.write(regs::MOD_EN, 0)?;
                self.state = WledState::Fault(WledFault::Overvoltage);
            }
        }
        Ok(self.state)
    }

    /// Clear the OVP counter after the caller fixed the string configuration.
    pub fn clear_fault(&mut self) {
        self.ovp_events = 0;
        if matches!(self.state, WledState::Fault(_)) {
            self.state = WledState::Off;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use drv_core::Result;

    #[derive(Default)]
    struct MockSpmi {
        mem: std::rc::Rc<std::cell::RefCell<std::collections::BTreeMap<(u8, u16, u8), u8>>>,
        writes: u32,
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
            self.writes += 1;
            let mut mem = self.mem.borrow_mut();
            for (i, b) in bytes.iter().enumerate() {
                mem.insert((s, a, r + i as u8), *b);
            }
            Ok(())
        }
    }

    #[test]
    fn enable_programs_two_strings_only() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut w = Wled5::new(&mut bus, 2, 25_000);
        assert_eq!(w.enable(), Ok(()));
        assert_eq!(w.state(), WledState::On);
        assert_eq!(mem.borrow()[&(5, 0xd800, regs::STRING_MASK)], 0b11);
        assert_eq!(mem.borrow()[&(5, 0xd800, regs::IMAX)], 13); // 25 mA -> 13 * 2 mA
        assert_eq!(mem.borrow()[&(5, 0xd800, regs::MOD_EN)], regs::MOD_EN_BIT);
        assert_eq!(w.num_strings(), 2);
    }

    #[test]
    fn brightness_is_split_across_two_registers() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut w = Wled5::new(&mut bus, 2, 25_000);
        assert_eq!(w.set_brightness(100), Err(Error::NotReady));
        w.enable().unwrap();
        w.set_brightness(0xabc).unwrap();
        assert_eq!(mem.borrow()[&(5, 0xd800, regs::BRIGHTNESS_LSB)], 0xbc);
        assert_eq!(mem.borrow()[&(5, 0xd800, regs::BRIGHTNESS_MSB)], 0x0a);
        assert_eq!(w.brightness(), 0xabc);
        w.set_brightness(0xffff).unwrap();
        assert_eq!(w.brightness(), MAX_BRIGHTNESS);
    }

    #[test]
    fn ovp_storm_shuts_the_boost_down() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut w = Wled5::new(&mut bus, 2, 25_000);
        w.enable().unwrap();
        mem.borrow_mut().insert((5, 0xd800, regs::INT_RT_STS), regs::INT_OVP_BIT);
        for _ in 0..OVP_STORM_THRESHOLD {
            w.handle_interrupt().unwrap();
        }
        assert_eq!(w.state(), WledState::Fault(WledFault::Overvoltage));
        assert_eq!(mem.borrow()[&(5, 0xd800, regs::MOD_EN)], 0);
        w.clear_fault();
        assert_eq!(w.state(), WledState::Off);
        assert_eq!(w.ovp_events(), 0);
    }

    #[test]
    fn a_few_ovp_events_do_not_shut_it_down() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut w = Wled5::new(&mut bus, 2, 25_000);
        w.enable().unwrap();
        mem.borrow_mut().insert((5, 0xd800, regs::INT_RT_STS), regs::INT_OVP_BIT);
        for _ in 0..10 {
            w.handle_interrupt().unwrap();
        }
        assert_eq!(w.state(), WledState::On);
        assert_eq!(w.ovp_events(), 10);
    }

    #[test]
    fn cabc_and_disable() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut w = Wled5::new(&mut bus, 2, 25_000);
        w.enable().unwrap();
        w.set_cabc(true).unwrap();
        assert_eq!(mem.borrow()[&(5, 0xd800, regs::CABC_CTRL)], regs::CABC_EN_BIT);
        w.set_cabc(false).unwrap();
        assert_eq!(mem.borrow()[&(5, 0xd800, regs::CABC_CTRL)], 0);
        w.disable().unwrap();
        assert_eq!(w.state(), WledState::Off);
        assert_eq!(mem.borrow()[&(5, 0xd800, regs::MOD_EN)], 0);
    }

    #[test]
    fn string_count_is_clamped() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        assert_eq!(Wled5::new(&mut bus, 0, 1000).num_strings(), 1);
        assert_eq!(Wled5::new(&mut bus, 9, 1000).num_strings(), 4);
    }
}
