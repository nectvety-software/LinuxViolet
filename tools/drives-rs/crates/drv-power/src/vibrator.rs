//! PM6150 LDO haptics (`qcom,qpnp-vibrator-ldo`).
//!
//! Violet's vibrator is an LDO-driven motor at SPMI address `0x5300` on the
//! PM6150 secondary slave.  The vendor DT sets the LDO to 2.8 V
//! (`qcom,vib-ldo-volt-uv = <0x2ab980>`) and disables overdrive.
//!
//! The HAL surface is the one the stock vibrator service exposes:
//! `on(duration)`, `off()`, `setAmplitude(0..=255)` and
//! `supportsAmplitudeControl()`.

use drv_core::bus::Spmi;
use drv_core::Result;
use drv_soc::pmic;

/// LDO voltage from the vendor DT: 2,800,000 uV.
pub const VIB_LDO_UV: u32 = 0x2a_b980;

/// Register offsets inside the vibrator peripheral.
pub mod regs {
    /// Enable control: bit 7 starts the motor.
    pub const ENABLE: u8 = 0x46;
    pub const ENABLE_BIT: u8 = 1 << 7;
    /// Drive level, low nibble.
    pub const DRIVE_CTL1: u8 = 0x4a;
    pub const DRIVE_MASK: u8 = 0x0f;
    /// Brake / voltage configuration.
    pub const DRIVE_CTL2: u8 = 0x4b;
}

/// Built-in haptic effects.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum VibEffect {
    Tick,
    Click,
    HeavyClick,
    DoubleClick,
}

impl VibEffect {
    /// (duration in ms, amplitude 0..=255) for each effect.
    pub const fn pattern(self) -> (u32, u8) {
        match self {
            VibEffect::Tick => (5, 80),
            VibEffect::Click => (10, 128),
            VibEffect::HeavyClick => (20, 200),
            VibEffect::DoubleClick => (10, 160),
        }
    }
}

/// Vibrator driver.
pub struct Vibrator<'a, S: Spmi> {
    spmi: &'a mut S,
    amplitude: u8,
    active: bool,
    stop_at_ms: Option<u32>,
}

impl<'a, S: Spmi> Vibrator<'a, S> {
    pub fn new(spmi: &'a mut S) -> Self {
        Self { spmi, amplitude: 255, active: false, stop_at_ms: None }
    }

    /// The hardware supports amplitude control through the drive-level field.
    pub const fn supports_amplitude_control(&self) -> bool {
        true
    }

    pub fn is_active(&self) -> bool {
        self.active
    }

    pub fn amplitude(&self) -> u8 {
        self.amplitude
    }

    fn write(&mut self, reg: u8, value: u8) -> Result<()> {
        self.spmi.write_u8(pmic::slave::PM6150_SECONDARY, pmic::pm6150::VIBRATOR, reg, value)
    }

    /// Set the 8-bit amplitude (0 = off, 255 = full).
    pub fn set_amplitude(&mut self, amplitude: u8) -> Result<()> {
        self.amplitude = amplitude;
        // Map 0..=255 onto the 4-bit drive level.
        let level = ((amplitude as u32 * regs::DRIVE_MASK as u32 + 127) / 255) as u8;
        self.write(regs::DRIVE_CTL1, level)?;
        Ok(())
    }

    /// Start vibrating for `duration_ms` at the current amplitude.
    pub fn on(&mut self, duration_ms: u32, now_ms: u32) -> Result<()> {
        if self.amplitude == 0 {
            return self.off();
        }
        self.set_amplitude(self.amplitude)?;
        self.write(regs::ENABLE, regs::ENABLE_BIT)?;
        self.active = true;
        self.stop_at_ms = Some(now_ms.wrapping_add(duration_ms));
        Ok(())
    }

    /// Stop immediately.
    pub fn off(&mut self) -> Result<()> {
        self.write(regs::ENABLE, 0)?;
        self.active = false;
        self.stop_at_ms = None;
        Ok(())
    }

    /// Periodic tick: stops the motor when the requested duration elapsed.
    /// Returns true when it stopped.
    pub fn tick(&mut self, now_ms: u32) -> Result<bool> {
        if !self.active {
            return Ok(false);
        }
        match self.stop_at_ms {
            Some(deadline) if now_ms >= deadline => {
                self.off()?;
                Ok(true)
            }
            _ => Ok(false),
        }
    }

    /// Play a preset effect.
    pub fn effect(&mut self, effect: VibEffect, now_ms: u32) -> Result<()> {
        let (duration, amplitude) = effect.pattern();
        self.set_amplitude(amplitude)?;
        self.on(duration, now_ms)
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
    fn amplitude_maps_to_drive_level() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut v = Vibrator::new(&mut bus);
        assert!(v.supports_amplitude_control());
        v.set_amplitude(255).unwrap();
        assert_eq!(mem.borrow()[&(1, 0x5300, regs::DRIVE_CTL1)], 0x0f);
        v.set_amplitude(128).unwrap();
        assert_eq!(mem.borrow()[&(1, 0x5300, regs::DRIVE_CTL1)], 0x08);
        v.set_amplitude(0).unwrap();
        assert_eq!(mem.borrow()[&(1, 0x5300, regs::DRIVE_CTL1)], 0x00);
        assert_eq!(v.amplitude(), 0);
    }

    #[test]
    fn on_off_and_timeout() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut v = Vibrator::new(&mut bus);
        v.tick(0).unwrap();
        assert!(!v.is_active());
        v.on(100, 1000).unwrap();
        assert!(v.is_active());
        assert_eq!(mem.borrow()[&(1, 0x5300, regs::ENABLE)], regs::ENABLE_BIT);
        assert!(!v.tick(1050).unwrap());
        assert!(v.tick(1100).unwrap());
        assert!(!v.is_active());
        assert_eq!(mem.borrow()[&(1, 0x5300, regs::ENABLE)], 0);
        // zero amplitude never starts
        v.set_amplitude(0).unwrap();
        v.on(100, 0).unwrap();
        assert!(!v.is_active());
    }

    #[test]
    fn off_is_idempotent() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut v = Vibrator::new(&mut bus);
        v.off().unwrap();
        v.off().unwrap();
        assert!(!v.is_active());
    }

    #[test]
    fn effects_have_sensible_patterns() {
        for e in [VibEffect::Tick, VibEffect::Click, VibEffect::HeavyClick, VibEffect::DoubleClick] {
            let (ms, amp) = e.pattern();
            assert!(ms > 0 && ms <= 50);
            assert!(amp > 0);
        }
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut v = Vibrator::new(&mut bus);
        v.effect(VibEffect::HeavyClick, 0).unwrap();
        assert!(v.is_active());
        assert_eq!(v.amplitude(), 200);
    }
}
