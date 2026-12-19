//! PM6150L flash / torch LED controller (`qcom,qpnp-flash-led-v2`).
//!
//! The tri-LED block at SPMI `0xd300` drives the rear camera flash pair and
//! the torch.  Violet's vendor DT enables thermal derating with the current
//! table `[200, 500, 1000]` mA, short/open-circuit detection and VPH droop
//! detection.

use drv_core::bus::Spmi;
use drv_core::Result;
use drv_soc::pmic;

/// Thermal derating steps in mA, coolest first.
pub const THERMAL_DERATE_MA: [u32; 3] = [1000, 500, 200];

/// One controllable LED channel.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Channel {
    Flash0,
    Flash1,
    Flash2,
    Torch,
}

impl Channel {
    /// Register block offset of each channel inside the LED peripheral.
    pub const fn offset(self) -> u8 {
        match self {
            Channel::Flash0 => 0x40,
            Channel::Flash1 => 0x50,
            Channel::Flash2 => 0x60,
            Channel::Torch => 0x70,
        }
    }
}

/// Register offsets inside the LED peripheral.
pub mod regs {
    /// Module enable bit.
    pub const MODULE_EN: u8 = 0x46;
    pub const MODULE_EN_BIT: u8 = 1 << 7;
    /// Per-channel brightness/current setting, relative to the channel offset.
    pub const CHANNEL_CTRL: u8 = 0x00;
    /// Per-channel enable, relative to the channel offset.
    pub const CHANNEL_ENABLE: u8 = 0x01;
    pub const CHANNEL_ENABLE_BIT: u8 = 1 << 7;
    /// Latched fault status.
    pub const FAULT_STATUS: u8 = 0x10;
    pub const FAULT_SHORT: u8 = 1 << 0;
    pub const FAULT_OPEN: u8 = 1 << 1;
    pub const FAULT_DROOP: u8 = 1 << 2;
}

/// Highest 3-bit brightness code.
pub const MAX_LEVEL: u8 = 7;

/// LED driver.
pub struct FlashLed<'a, S: Spmi> {
    spmi: &'a mut S,
    active: Option<Channel>,
    thermal_ma: u32,
}

impl<'a, S: Spmi> FlashLed<'a, S> {
    pub fn new(spmi: &'a mut S) -> Self {
        Self { spmi, active: None, thermal_ma: THERMAL_DERATE_MA[0] }
    }

    pub fn active(&self) -> Option<Channel> {
        self.active
    }

    pub fn thermal_limit_ma(&self) -> u32 {
        self.thermal_ma
    }

    fn write(&mut self, reg: u8, value: u8) -> Result<()> {
        self.spmi.write_u8(pmic::slave::PM6150L_SECONDARY, pmic::pm6150l::LEDS, reg, value)
    }

    fn read(&mut self, reg: u8) -> Result<u8> {
        self.spmi.read_u8(pmic::slave::PM6150L_SECONDARY, pmic::pm6150l::LEDS, reg)
    }

    /// Scale a 0..=255 request onto the 3-bit hardware level.
    fn level(brightness: u8) -> u8 {
        ((brightness as u32 * MAX_LEVEL as u32 + 254) / 255) as u8
    }

    /// Enable one channel at a brightness level.
    pub fn set(&mut self, channel: Channel, brightness: u8) -> Result<()> {
        let level = Self::level(brightness);
        self.write(regs::MODULE_EN, regs::MODULE_EN_BIT)?;
        self.write(channel.offset() + regs::CHANNEL_CTRL, level)?;
        self.write(channel.offset() + regs::CHANNEL_ENABLE, regs::CHANNEL_ENABLE_BIT)?;
        self.active = Some(channel);
        Ok(())
    }

    /// Continuous torch at a brightness level.
    pub fn torch(&mut self, brightness: u8) -> Result<()> {
        self.set(Channel::Torch, brightness)
    }

    /// Camera flash strobe.
    pub fn flash(&mut self, brightness: u8) -> Result<()> {
        self.set(Channel::Flash0, brightness)
    }

    /// Turn every channel off.
    pub fn off(&mut self) -> Result<()> {
        for ch in [Channel::Flash0, Channel::Flash1, Channel::Flash2, Channel::Torch] {
            self.write(ch.offset() + regs::CHANNEL_ENABLE, 0)?;
        }
        self.write(regs::MODULE_EN, 0)?;
        self.active = None;
        Ok(())
    }

    /// Choose a derated current for a die temperature.
    ///
    /// Below 60 C the full 1 A is allowed, then one step per 20 C.
    pub fn update_thermal_limit(&mut self, temp_c: i32) -> u32 {
        let idx = match temp_c {
            i32::MIN..=59 => 0,
            60..=79 => 1,
            _ => 2,
        };
        self.thermal_ma = THERMAL_DERATE_MA[idx];
        self.thermal_ma
    }

    /// Read and clear the fault register.
    pub fn take_faults(&mut self) -> Result<u8> {
        let f = self.read(regs::FAULT_STATUS)?;
        if f != 0 {
            self.write(regs::FAULT_STATUS, f)?;
            self.write(regs::MODULE_EN, 0)?;
            self.active = None;
        }
        Ok(f)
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
    fn channel_offsets_are_distinct() {
        let offsets = [Channel::Flash0, Channel::Flash1, Channel::Flash2, Channel::Torch]
            .map(|c| c.offset());
        for (i, a) in offsets.iter().enumerate() {
            assert!(!offsets[i + 1..].contains(a));
        }
    }

    #[test]
    fn torch_enables_the_right_channel() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut led = FlashLed::new(&mut bus);
        led.torch(255).unwrap();
        assert_eq!(led.active(), Some(Channel::Torch));
        assert_eq!(mem.borrow()[&(5, 0xd300, regs::MODULE_EN)], regs::MODULE_EN_BIT);
        assert_eq!(mem.borrow()[&(5, 0xd300, Channel::Torch.offset() + regs::CHANNEL_CTRL)], 7);
        assert_eq!(
            mem.borrow()[&(5, 0xd300, Channel::Torch.offset() + regs::CHANNEL_ENABLE)],
            regs::CHANNEL_ENABLE_BIT
        );
    }

    #[test]
    fn brightness_scales_to_three_bits() {
        assert_eq!(FlashLed::<MockSpmi>::level(0), 0);
        assert_eq!(FlashLed::<MockSpmi>::level(1), 1);
        assert_eq!(FlashLed::<MockSpmi>::level(128), 4);
        assert_eq!(FlashLed::<MockSpmi>::level(255), 7);
    }

    #[test]
    fn off_disables_all_channels() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut led = FlashLed::new(&mut bus);
        led.flash(200).unwrap();
        led.off().unwrap();
        assert_eq!(led.active(), None);
        assert_eq!(mem.borrow()[&(5, 0xd300, Channel::Flash0.offset() + regs::CHANNEL_ENABLE)], 0);
        assert_eq!(mem.borrow()[&(5, 0xd300, regs::MODULE_EN)], 0);
    }

    #[test]
    fn thermal_limits_step_down() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut led = FlashLed::new(&mut bus);
        assert_eq!(led.update_thermal_limit(25), 1000);
        assert_eq!(led.update_thermal_limit(65), 500);
        assert_eq!(led.update_thermal_limit(90), 200);
        assert_eq!(led.thermal_limit_ma(), 200);
    }

    #[test]
    fn faults_disable_the_led() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        mem.borrow_mut().insert((5, 0xd300, regs::FAULT_STATUS), regs::FAULT_SHORT | regs::FAULT_OPEN);
        let mut led = FlashLed::new(&mut bus);
        led.torch(100).unwrap();
        assert_eq!(led.take_faults(), Ok(regs::FAULT_SHORT | regs::FAULT_OPEN));
        assert_eq!(led.active(), None);
        assert_eq!(mem.borrow()[&(5, 0xd300, regs::MODULE_EN)], 0);
    }
}
