//! TAS2563 speaker amplifier (i2c4 @ 0x4c, reset GPIO 22).
//!
//! The amp is fed from LPASS primary MI2S and only needs a clock, a gain and
//! its reset released.  It is *not* register compatible with the TAS2562 -
//! the vendor DT comments record that driving it with the TAS2562 sequence
//! trips the PMIC into a hard reset when a stream starts.  This driver
//! therefore keeps its own register map and a conservative init sequence.

use drv_core::bus::{Delay, Gpio, I2c};
use drv_core::{Error, Result};
use drv_soc::board;

/// I2C address of the amp on violet.
pub const ADDRESS: u8 = board::TAS2563_I2C_ADDR;

/// Register map (TAS256x family book 0).
pub mod regs {
    pub const SW_RESET: u8 = 0x01;
    pub const CLOCK_CFG: u8 = 0x02;
    pub const SAMPLE_RATE: u8 = 0x03;
    pub const PLL_CFG: u8 = 0x04;
    pub const DAC_GAIN: u8 = 0x05;
    pub const AMP_LEVEL: u8 = 0x06;
    pub const INTERRUPT_CFG: u8 = 0x10;
    pub const INTERRUPT_STATUS: u8 = 0x11;
    pub const VBAT_MSB: u8 = 0x20;
    pub const TEMP_MSB: u8 = 0x24;
    pub const BOOK: u8 = 0x7f;
    pub const PAGE: u8 = 0x00;
}

/// Init sequence written after reset: (register, value).
pub const INIT_SEQUENCE: &[(u8, u8)] = &[
    (regs::SW_RESET, 0x01),
    (regs::CLOCK_CFG, 0x00),
    (regs::DAC_GAIN, 0x03),
    (regs::AMP_LEVEL, 0x0a),
    (regs::INTERRUPT_CFG, 0x30),
];

/// Speaker protection limits.
pub const VBAT_MIN_MV: u32 = 3200;
pub const TEMP_MAX_C: i32 = 85;

/// PLL divider for a sample rate and bit clock.
///
/// The amp feeds its PLL from the I2S bit clock; the usable ratio is
/// `bclk / fs` and must land on an integer within 1..=512.
pub fn pll_divider(bclk_hz: u32, fs_hz: u32) -> Result<u16> {
    if fs_hz == 0 || bclk_hz == 0 {
        return Err(Error::InvalidArgument);
    }
    if bclk_hz % fs_hz != 0 {
        return Err(Error::InvalidArgument);
    }
    let ratio = bclk_hz / fs_hz;
    if ratio > 512 {
        return Err(Error::InvalidArgument);
    }
    Ok(ratio as u16)
}

/// The amplifier driver.
pub struct Tas2563<'a, I: I2c, G: Gpio, D: Delay> {
    i2c: &'a mut I,
    gpio: &'a mut G,
    delay: D,
    powered: bool,
}

impl<'a, I: I2c, G: Gpio, D: Delay> Tas2563<'a, I, G, D> {
    pub fn new(i2c: &'a mut I, gpio: &'a mut G, delay: D) -> Self {
        Self { i2c, gpio, delay, powered: false }
    }

    pub fn is_powered(&self) -> bool {
        self.powered
    }

    fn write(&mut self, reg: u8, value: u8) -> Result<()> {
        self.i2c.write(ADDRESS, &[reg, value])
    }

    pub fn read(&mut self, reg: u8) -> Result<u8> {
        let mut v = [0u8; 1];
        self.i2c.write_read(ADDRESS, &[reg], &mut v)?;
        Ok(v[0])
    }

    /// Release reset and run the init sequence.
    pub fn power_on(&mut self) -> Result<()> {
        if self.powered {
            return Ok(());
        }
        self.gpio.set_direction(board::TAS2563_RESET_GPIO, drv_core::bus::Direction::Out)?;
        self.gpio.set(board::TAS2563_RESET_GPIO, false)?;
        self.delay.delay_ms(1);
        self.gpio.set(board::TAS2563_RESET_GPIO, true)?;
        self.delay.delay_ms(2);
        for (reg, val) in INIT_SEQUENCE {
            self.write(*reg, *val)?;
            self.delay.delay_us(100);
        }
        self.powered = true;
        Ok(())
    }

    /// Configure the PLL for a stream.
    pub fn configure_stream(&mut self, fs_hz: u32, bclk_hz: u32) -> Result<()> {
        if !self.powered {
            return Err(Error::NotReady);
        }
        let div = pll_divider(bclk_hz, fs_hz)?;
        self.write(regs::PLL_CFG, (div & 0xff) as u8)?;
        self.write(regs::SAMPLE_RATE, (div >> 8) as u8)?;
        Ok(())
    }

    /// Set the digital gain, 0..=6 (0 dB .. 18 dB in 3 dB steps).
    pub fn set_gain(&mut self, steps: u8) -> Result<u8> {
        let steps = steps.min(6);
        self.write(regs::DAC_GAIN, steps)?;
        Ok(steps)
    }

    /// Read the supply voltage and temperature and decide whether the amp
    /// may stay enabled.
    pub fn protection_ok(&mut self) -> Result<bool> {
        let vbat = ((self.read(regs::VBAT_MSB)? as u32) << 2) * 8; // 8 mV/LSB
        let temp = self.read(regs::TEMP_MSB)? as i32;
        Ok(vbat >= VBAT_MIN_MV && temp <= TEMP_MAX_C)
    }

    /// Mute and put the amp back into shutdown.
    pub fn power_off(&mut self) -> Result<()> {
        if !self.powered {
            return Ok(());
        }
        self.write(regs::AMP_LEVEL, 0)?;
        self.gpio.set(board::TAS2563_RESET_GPIO, false)?;
        self.powered = false;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use drv_core::bus::Direction;
    use std::cell::RefCell;
    use std::collections::BTreeMap;
    use std::rc::Rc;

    #[derive(Clone, Default)]
    struct FakeI2c {
        mem: Rc<RefCell<BTreeMap<u8, u8>>>,
        log: Rc<RefCell<std::vec::Vec<(u8, std::vec::Vec<u8>)>>>,
    }
    impl I2c for FakeI2c {
        fn write(&mut self, addr: u8, bytes: &[u8]) -> Result<()> {
            assert_eq!(addr, ADDRESS);
            self.log.borrow_mut().push((addr, bytes.to_vec()));
            if bytes.len() == 2 {
                self.mem.borrow_mut().insert(bytes[0], bytes[1]);
            }
            Ok(())
        }
        fn read(&mut self, _addr: u8, out: &mut [u8]) -> Result<()> {
            out.fill(0);
            Ok(())
        }
        fn write_read(&mut self, _addr: u8, w: &[u8], r: &mut [u8]) -> Result<()> {
            r[0] = self.mem.borrow().get(&w[0]).copied().unwrap_or(0);
            Ok(())
        }
    }

    #[derive(Clone, Default)]
    struct FakeGpio {
        levels: Rc<RefCell<std::vec::Vec<(u16, bool)>>>,
    }
    impl Gpio for FakeGpio {
        fn set_direction(&mut self, _pin: u16, _d: Direction) -> Result<()> {
            Ok(())
        }
        fn set(&mut self, pin: u16, high: bool) -> Result<()> {
            self.levels.borrow_mut().push((pin, high));
            Ok(())
        }
        fn get(&mut self, _pin: u16) -> Result<bool> {
            Ok(false)
        }
    }

    #[derive(Default)]
    struct FakeDelay;
    impl Delay for FakeDelay {
        fn delay_us(&mut self, _us: u32) {}
    }

    #[test]
    fn pll_divider_math() {
        assert_eq!(pll_divider(3_072_000, 48_000), Ok(64));
        assert_eq!(pll_divider(6_144_000, 48_000), Ok(128));
        assert_eq!(pll_divider(0, 48_000), Err(Error::InvalidArgument));
        assert_eq!(pll_divider(100, 0), Err(Error::InvalidArgument));
        assert_eq!(pll_divider(100, 48), Err(Error::InvalidArgument)); // not integer
        assert_eq!(pll_divider(100 * 513, 100), Err(Error::InvalidArgument)); // > 512
    }

    #[test]
    fn power_on_runs_the_init_sequence() {
        let mut i2c = FakeI2c::default();
        let mem = i2c.mem.clone();
        let log = i2c.log.clone();
        let mut gpio = FakeGpio::default();
        let levels = gpio.levels.clone();
        let mut amp = Tas2563::new(&mut i2c, &mut gpio, FakeDelay);
        assert!(!amp.is_powered());
        amp.power_on().unwrap();
        assert!(amp.is_powered());
        assert_eq!(*levels.borrow(), [(board::TAS2563_RESET_GPIO, false), (board::TAS2563_RESET_GPIO, true)]);
        assert_eq!(log.borrow().len(), INIT_SEQUENCE.len());
        assert_eq!(mem.borrow()[&regs::DAC_GAIN], 0x03);
        // idempotent
        amp.power_on().unwrap();
        assert_eq!(log.borrow().len(), INIT_SEQUENCE.len());
    }

    #[test]
    fn stream_requires_power() {
        let mut i2c = FakeI2c::default();
        let mut gpio = FakeGpio::default();
        let mut amp = Tas2563::new(&mut i2c, &mut gpio, FakeDelay);
        assert_eq!(amp.configure_stream(48_000, 3_072_000), Err(Error::NotReady));
        amp.power_on().unwrap();
        amp.configure_stream(48_000, 3_072_000).unwrap();
        let mem = amp.i2c.mem.clone();
        assert_eq!(mem.borrow()[&regs::PLL_CFG], 64);
        assert_eq!(mem.borrow()[&regs::SAMPLE_RATE], 0);
    }

    #[test]
    fn gain_is_capped() {
        let mut i2c = FakeI2c::default();
        let mut gpio = FakeGpio::default();
        let mut amp = Tas2563::new(&mut i2c, &mut gpio, FakeDelay);
        amp.power_on().unwrap();
        assert_eq!(amp.set_gain(3), Ok(3));
        assert_eq!(amp.set_gain(99), Ok(6));
        assert_eq!(amp.read(regs::DAC_GAIN), Ok(6));
    }

    #[test]
    fn protection_checks_voltage_and_temperature() {
        let mut i2c = FakeI2c::default();
        let mem = i2c.mem.clone();
        let mut gpio = FakeGpio::default();
        let mut amp = Tas2563::new(&mut i2c, &mut gpio, FakeDelay);
        amp.power_on().unwrap();
        // 400 mV? VBAT_MSB * 4 * 8 mV: set 125 -> 4000 mV
        mem.borrow_mut().insert(regs::VBAT_MSB, 125);
        mem.borrow_mut().insert(regs::TEMP_MSB, 40);
        assert_eq!(amp.protection_ok(), Ok(true));
        mem.borrow_mut().insert(regs::VBAT_MSB, 90); // 2880 mV
        assert_eq!(amp.protection_ok(), Ok(false));
        mem.borrow_mut().insert(regs::VBAT_MSB, 150);
        mem.borrow_mut().insert(regs::TEMP_MSB, 100);
        assert_eq!(amp.protection_ok(), Ok(false));
    }

    #[test]
    fn power_off_mutes_and_asserts_reset() {
        let mut i2c = FakeI2c::default();
        let mem = i2c.mem.clone();
        let mut gpio = FakeGpio::default();
        let levels = gpio.levels.clone();
        let mut amp = Tas2563::new(&mut i2c, &mut gpio, FakeDelay);
        amp.power_on().unwrap();
        amp.power_off().unwrap();
        assert!(!amp.is_powered());
        assert_eq!(mem.borrow()[&regs::AMP_LEVEL], 0);
        assert_eq!(levels.borrow().last(), Some(&(board::TAS2563_RESET_GPIO, false)));
        amp.power_off().unwrap();
    }
}
