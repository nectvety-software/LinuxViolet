//! Time helpers built on the [`crate::bus::Delay`] trait.

use crate::bus::Delay;
use crate::{Error, Result};

/// Poll `condition` until it is true or `timeout_us` microseconds elapse.
///
/// The condition is checked immediately, then after each `step_us` delay, so a
/// device that is already ready costs one read and no delay.
pub fn wait_for<D: Delay>(
    delay: &mut D,
    timeout_us: u32,
    step_us: u32,
    mut condition: impl FnMut() -> bool,
) -> Result<()> {
    if condition() {
        return Ok(());
    }
    let step = step_us.max(1);
    let mut waited = 0u32;
    while waited < timeout_us {
        delay.delay_us(step);
        waited = waited.saturating_add(step);
        if condition() {
            return Ok(());
        }
    }
    Err(Error::Timeout)
}

/// A wall-clock style duration, kept independent of `std::time`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Default)]
pub struct Duration {
    pub secs: u64,
    pub micros: u32,
}

impl Duration {
    pub const ZERO: Self = Self { secs: 0, micros: 0 };

    pub const fn from_micros(us: u64) -> Self {
        Self { secs: us / 1_000_000, micros: (us % 1_000_000) as u32 }
    }

    pub const fn from_millis(ms: u64) -> Self {
        Self::from_micros(ms * 1000)
    }

    pub const fn as_micros(&self) -> u64 {
        self.secs * 1_000_000 + self.micros as u64
    }

    pub const fn as_millis(&self) -> u64 {
        self.as_micros() / 1000
    }
}

/// Counting delay used by tests: records the total waited time.
#[derive(Debug, Default)]
pub struct FakeDelay {
    pub total_us: u64,
}

impl Delay for FakeDelay {
    fn delay_us(&mut self, us: u32) {
        self.total_us += us as u64;
    }

    fn now_us(&mut self) -> u64 {
        self.total_us
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn wait_for_succeeds_immediately() {
        let mut d = FakeDelay::default();
        assert_eq!(wait_for(&mut d, 1000, 10, || true), Ok(()));
        assert_eq!(d.total_us, 0);
    }

    #[test]
    fn wait_for_times_out() {
        let mut d = FakeDelay::default();
        assert_eq!(wait_for(&mut d, 100, 10, || false), Err(Error::Timeout));
        assert_eq!(d.total_us, 100);
    }

    #[test]
    fn wait_for_succeeds_after_retries() {
        let mut d = FakeDelay::default();
        let mut n = 0;
        let r = wait_for(&mut d, 1000, 10, || {
            n += 1;
            n >= 4
        });
        assert_eq!(r, Ok(()));
        assert_eq!(d.total_us, 30);
    }

    #[test]
    fn duration_conversions() {
        assert_eq!(Duration::from_micros(1_500_000).as_millis(), 1500);
        assert_eq!(Duration::from_millis(2).as_micros(), 2000);
        assert_eq!(Duration::ZERO.as_micros(), 0);
        assert!(Duration::from_millis(1) < Duration::from_millis(2));
    }
}
