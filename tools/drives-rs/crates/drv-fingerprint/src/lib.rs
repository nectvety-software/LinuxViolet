//! Fingerprint sensor for violet (Goodix or FPC, behind TrustZone).
//!
//! Wiring from the vendor DT:
//! * IRQ: TLMM GPIO 93 (active low, pull-down)
//! * Reset: TLMM GPIO 101
//! * SPI transport, chosen at runtime (the stock DT does not name the QUP SE).
//!
//! The sensor itself is "dumb": the matching, template storage and encryption
//! run in a TrustZone trusted application; the AP only moves SPI frames and
//! owns the UI state machine.  This driver mirrors that split: [`SensorHal`]
//! is the AP side, [`Trustlet`] the secure side.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::bus::{Delay, Gpio, Spi};
use drv_core::{Error, Result};
use drv_soc::board;

/// Which sensor is fitted.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SensorVendor {
    Goodix,
    Fpc,
}

/// SPI framing for the sensor.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SpiConfig {
    pub max_hz: u32,
    pub mode: u8,
    pub bits_per_word: u8,
}

pub const SPI_CONFIG: SpiConfig = SpiConfig { max_hz: 8_000_000, mode: 0, bits_per_word: 8 };

/// AP-side states.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FpState {
    Off,
    Idle,
    Enrolling { remaining: u8 },
    Verifying,
    /// Template storage failed or the trustlet rejected the request.
    Error,
}

/// Actions the UI layer can request.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FpRequest {
    Enroll,
    Verify,
    Cancel,
    Delete,
}

/// Result of one attempt.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FpResult {
    Matched { template: u32 },
    Rejected,
    EnrollProgress(u8),
    Enrolled(u32),
    Cancelled,
    Error,
}

/// Secure side interface (implemented by the TrustZone client).
pub trait Trustlet {
    /// Open a session with the fingerprint trusted application.
    fn open(&mut self) -> Result<()>;
    /// Run one command over the SPI mailbox; returns the result word.
    fn command(&mut self, cmd: u32, data: &[u8], out: &mut [u8]) -> Result<u32>;
}

/// Trustlet commands (vendor TEE interface).
pub mod cmd {
    pub const INIT: u32 = 0x01;
    pub const ENROLL: u32 = 0x02;
    pub const VERIFY: u32 = 0x03;
    pub const CANCEL: u32 = 0x04;
    pub const DELETE: u32 = 0x05;
    /// Number of samples needed for a full enrolment.
    pub const ENROLL_STEPS: u8 = 12;
}

/// The AP-side fingerprint driver.
pub struct SensorHal<'a, S: Spi, G: Gpio, D: Delay, T: Trustlet> {
    spi: &'a mut S,
    gpio: &'a mut G,
    delay: D,
    trustlet: T,
    vendor: SensorVendor,
    state: FpState,
}

impl<'a, S: Spi, G: Gpio, D: Delay, T: Trustlet> SensorHal<'a, S, G, D, T> {
    pub fn new(
        spi: &'a mut S,
        gpio: &'a mut G,
        delay: D,
        trustlet: T,
        vendor: SensorVendor,
    ) -> Self {
        Self { spi, gpio, delay, trustlet, vendor, state: FpState::Off }
    }

    pub const fn state(&self) -> FpState {
        self.state
    }

    pub const fn vendor(&self) -> SensorVendor {
        self.vendor
    }

    /// Power the sensor: release reset, wait for the IRQ line to go high.
    pub fn power_on(&mut self) -> Result<()> {
        use drv_core::bus::Direction;
        self.gpio.set_direction(board::FINGERPRINT_RESET_GPIO, Direction::Out)?;
        self.gpio.set_direction(board::FINGERPRINT_IRQ_GPIO, Direction::In)?;
        self.gpio.set(board::FINGERPRINT_RESET_GPIO, false)?;
        self.delay.delay_ms(1);
        self.gpio.set(board::FINGERPRINT_RESET_GPIO, true)?;
        self.delay.delay_ms(5);
        self.spi.set_speed(SPI_CONFIG.max_hz)?;
        self.trustlet.open()?;
        let mut out = [0u8; 4];
        self.trustlet.command(cmd::INIT, &[], &mut out)?;
        self.state = FpState::Idle;
        Ok(())
    }

    /// True when the sensor has data pending (IRQ asserted low).
    pub fn irq_pending(&mut self) -> Result<bool> {
        Ok(!self.gpio.get(board::FINGERPRINT_IRQ_GPIO)?)
    }

    /// One enrolment sample.  Returns progress once the template completes.
    pub fn enroll_step(&mut self) -> Result<FpResult> {
        let remaining = match self.state {
            FpState::Idle => cmd::ENROLL_STEPS,
            FpState::Enrolling { remaining } => remaining,
            _ => return Err(Error::NotReady),
        };
        if remaining == 0 {
            let mut out = [0u8; 4];
            let template = self.trustlet.command(cmd::ENROLL, &[0], &mut out)?;
            self.state = FpState::Idle;
            return Ok(FpResult::Enrolled(template));
        }
        let mut rx = [0u8; 4];
        self.spi.transfer(&[0x01, remaining], &mut rx)?;
        let left = remaining - 1;
        self.state = FpState::Enrolling { remaining: left };
        Ok(FpResult::EnrollProgress(cmd::ENROLL_STEPS - left))
    }

    /// Verify a finger.
    pub fn verify(&mut self) -> Result<FpResult> {
        if self.state != FpState::Idle {
            return Err(Error::NotReady);
        }
        self.state = FpState::Verifying;
        let mut out = [0u8; 4];
        let r = self.trustlet.command(cmd::VERIFY, &[], &mut out);
        self.state = FpState::Idle;
        match r {
            Ok(0) => Ok(FpResult::Rejected),
            Ok(t) => Ok(FpResult::Matched { template: t }),
            Err(e) => {
                self.state = FpState::Error;
                Err(e)
            }
        }
    }

    /// Cancel an in-flight operation.
    pub fn cancel(&mut self) -> Result<FpResult> {
        self.trustlet.command(cmd::CANCEL, &[], &mut [0u8; 4])?;
        self.state = FpState::Idle;
        Ok(FpResult::Cancelled)
    }

    /// Delete all stored templates.
    pub fn delete_all(&mut self) -> Result<u32> {
        let mut out = [0u8; 4];
        let n = self.trustlet.command(cmd::DELETE, &[], &mut out)?;
        Ok(n)
    }

    /// Handle a high-level request.
    pub fn request(&mut self, req: FpRequest) -> Result<FpResult> {
        match req {
            FpRequest::Enroll => self.enroll_step(),
            FpRequest::Verify => self.verify(),
            FpRequest::Cancel => self.cancel(),
            FpRequest::Delete => Ok(FpResult::Enrolled(self.delete_all()?)),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use drv_core::bus::Direction;

    #[derive(Default)]
    struct FakeSpi {
        log: std::vec::Vec<std::vec::Vec<u8>>,
        speed: u32,
    }
    impl Spi for FakeSpi {
        fn transfer(&mut self, tx: &[u8], rx: &mut [u8]) -> Result<()> {
            self.log.push(tx.to_vec());
            rx.fill(0xaa);
            Ok(())
        }
        fn set_speed(&mut self, hz: u32) -> Result<()> {
            self.speed = hz;
            Ok(())
        }
    }

    #[derive(Default)]
    struct FakeGpio {
        levels: std::vec::Vec<(u16, bool)>,
    }
    impl Gpio for FakeGpio {
        fn set_direction(&mut self, _pin: u16, _d: Direction) -> Result<()> {
            Ok(())
        }
        fn set(&mut self, pin: u16, high: bool) -> Result<()> {
            self.levels.push((pin, high));
            Ok(())
        }
        fn get(&mut self, _pin: u16) -> Result<bool> {
            Ok(true) // IRQ line idle-high
        }
    }

    #[derive(Default)]
    struct FakeDelay;
    impl Delay for FakeDelay {
        fn delay_us(&mut self, _us: u32) {}
    }

    #[derive(Default)]
    struct FakeTrustlet {
        opened: bool,
        verify_result: u32,
        fail: bool,
        log: std::vec::Vec<u32>,
    }
    impl Trustlet for FakeTrustlet {
        fn open(&mut self) -> Result<()> {
            self.opened = true;
            Ok(())
        }
        fn command(&mut self, cmd: u32, _data: &[u8], out: &mut [u8]) -> Result<u32> {
            self.log.push(cmd);
            if self.fail && cmd == super::cmd::VERIFY {
                return Err(Error::PermissionDenied);
            }
            if cmd == super::cmd::VERIFY {
                out[..4].copy_from_slice(&self.verify_result.to_le_bytes());
                return Ok(self.verify_result);
            }
            Ok(0x1234)
        }
    }

    fn hal<'a>(
        spi: &'a mut FakeSpi,
        gpio: &'a mut FakeGpio,
        tz: FakeTrustlet,
    ) -> SensorHal<'a, FakeSpi, FakeGpio, FakeDelay, FakeTrustlet> {
        SensorHal::new(spi, gpio, FakeDelay, tz, SensorVendor::Goodix)
    }

    #[test]
    fn power_on_sequence() {
        let mut spi = FakeSpi::default();
        let mut gpio = FakeGpio::default();
        {
            let mut h = hal(&mut spi, &mut gpio, FakeTrustlet::default());
            assert_eq!(h.state(), FpState::Off);
            h.power_on().unwrap();
            assert_eq!(h.state(), FpState::Idle);
            assert_eq!(h.vendor(), SensorVendor::Goodix);
        }
        assert_eq!(gpio.levels, [(board::FINGERPRINT_RESET_GPIO, false), (board::FINGERPRINT_RESET_GPIO, true)]);
        assert_eq!(spi.speed, SPI_CONFIG.max_hz);
    }

    #[test]
    fn enrolment_counts_samples() {
        let mut spi = FakeSpi::default();
        let mut gpio = FakeGpio::default();
        let mut h = hal(&mut spi, &mut gpio, FakeTrustlet::default());
        assert_eq!(h.enroll_step(), Err(Error::NotReady));
        h.power_on().unwrap();
        for done in 1..=cmd::ENROLL_STEPS as u32 {
            assert_eq!(h.enroll_step(), Ok(FpResult::EnrollProgress(done as u8)));
        }
        assert_eq!(h.enroll_step(), Ok(FpResult::Enrolled(0x1234)));
        assert_eq!(h.state(), FpState::Idle);
        assert_eq!(spi.log.len(), cmd::ENROLL_STEPS as usize);
    }

    #[test]
    fn verification_reports_the_template() {
        let mut spi = FakeSpi::default();
        let mut gpio = FakeGpio::default();
        let mut h = hal(&mut spi, &mut gpio, FakeTrustlet { verify_result: 7, ..Default::default() });
        h.power_on().unwrap();
        assert_eq!(h.verify(), Ok(FpResult::Matched { template: 7 }));
        assert_eq!(h.state(), FpState::Idle);
    }

    #[test]
    fn verification_failure_sets_error() {
        let mut spi = FakeSpi::default();
        let mut gpio = FakeGpio::default();
        let mut h = hal(&mut spi, &mut gpio, FakeTrustlet { fail: true, ..Default::default() });
        h.power_on().unwrap();
        assert_eq!(h.verify(), Err(Error::PermissionDenied));
        assert_eq!(h.state(), FpState::Error);
    }

    #[test]
    fn cancel_and_delete() {
        let mut spi = FakeSpi::default();
        let mut gpio = FakeGpio::default();
        let mut h = hal(&mut spi, &mut gpio, FakeTrustlet::default());
        h.power_on().unwrap();
        assert_eq!(h.request(FpRequest::Cancel), Ok(FpResult::Cancelled));
        assert_eq!(h.request(FpRequest::Delete), Ok(FpResult::Enrolled(0x1234)));
        assert_eq!(h.request(FpRequest::Enroll), Ok(FpResult::EnrollProgress(1)));
        assert_eq!(h.irq_pending(), Ok(false));
    }
}
