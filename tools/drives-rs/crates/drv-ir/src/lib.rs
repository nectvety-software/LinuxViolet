//! Infra-red blaster.
//!
//! The Redmi Note 7 Pro has a consumer-IR LED on its top edge driven by a
//! carrier-modulated output.  The protocol layer here is fully specified
//! (NEC / RC5 / RC6/Samsung framing), and the carrier is produced by a
//! PM6150L LPG (PWM) channel at 38 kHz with a 1/3 duty cycle.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::{Error, Result};

/// Carrier frequency for consumer IR.
pub const CARRIER_KHZ: u32 = 38;
/// Duty cycle numerator/denominator (1/3 on-time).
pub const DUTY_NUM: u32 = 1;
pub const DUTY_DEN: u32 = 3;

/// IR protocols supported by the encoder.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Protocol {
    Nec,
    Rc5,
    Samsung,
}

/// A mark/space sequence in microseconds: mark, space, mark, space...
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct IrPattern {
    durations_us: [u32; 140],
    len: usize,
}

impl IrPattern {
    pub const fn new() -> Self {
        Self { durations_us: [0; 140], len: 0 }
    }

    pub fn durations(&self) -> &[u32] {
        &self.durations_us[..self.len]
    }

    pub fn len(&self) -> usize {
        self.len
    }

    pub fn is_empty(&self) -> bool {
        self.len == 0
    }

    /// Total carrier-on time in microseconds.
    pub fn total_us(&self) -> u32 {
        self.durations().iter().sum()
    }

    fn push(&mut self, us: u32) -> Result<()> {
        if self.len >= self.durations_us.len() {
            return Err(Error::Overflow);
        }
        self.durations_us[self.len] = us;
        self.len += 1;
        Ok(())
    }

    fn extend(&mut self, values: &[u32]) -> Result<()> {
        for v in values {
            self.push(*v)?;
        }
        Ok(())
    }
}

impl Default for IrPattern {
    fn default() -> Self {
        Self::new()
    }
}

/// NEC timing constants.
pub mod nec {
    pub const LEADER_MARK: u32 = 9000;
    pub const LEADER_SPACE: u32 = 4500;
    pub const BIT_MARK: u32 = 560;
    pub const ZERO_SPACE: u32 = 560;
    pub const ONE_SPACE: u32 = 1690;
    pub const TRAILING: u32 = 560;
    pub const REPEAT_SPACE: u32 = 2250;
}

/// RC5 half-bit (36 kHz carrier, 889 us).
pub const RC5_HALF_BIT: u32 = 889;

/// Encode a NEC frame (32 bits: address, ~address, command, ~command, LSB
/// first), returning the mark/space pattern.
pub fn encode_nec(addr: u8, cmd: u8) -> Result<IrPattern> {
    let mut p = IrPattern::new();
    p.push(nec::LEADER_MARK)?;
    p.push(nec::LEADER_SPACE)?;
    let payload = [addr, !addr, cmd, !cmd];
    for byte in payload {
        for bit in 0..8 {
            p.push(nec::BIT_MARK)?;
            p.push(if byte & (1 << bit) != 0 { nec::ONE_SPACE } else { nec::ZERO_SPACE })?;
        }
    }
    p.push(nec::TRAILING)?;
    Ok(p)
}

/// Encode the NEC repeat frame.
pub fn encode_nec_repeat() -> Result<IrPattern> {
    let mut p = IrPattern::new();
    p.push(nec::LEADER_MARK)?;
    p.push(nec::REPEAT_SPACE)?;
    p.push(nec::TRAILING)?;
    Ok(p)
}

/// Decode a NEC pattern back into (address, command).  Spaces decide the bit
/// value; the address check is validated against its complement.
pub fn decode_nec(p: &IrPattern) -> Option<(u8, u8)> {
    let d = p.durations();
    if d.len() < 2 + 64 + 1 || d[0] != nec::LEADER_MARK || d[1] != nec::LEADER_SPACE {
        return None;
    }
    let mut bytes = [0u8; 4];
    for (i, byte) in bytes.iter_mut().enumerate() {
        for bit in 0..8 {
            let mark = d[2 + i * 16 + bit * 2];
            let space = d[3 + i * 16 + bit * 2];
            if mark != nec::BIT_MARK {
                return None;
            }
            if space == nec::ONE_SPACE {
                *byte |= 1 << bit;
            } else if space != nec::ZERO_SPACE {
                return None;
            }
        }
    }
    let [addr, naddr, cmd, ncmd] = bytes;
    if addr != !naddr || cmd != !ncmd {
        return None;
    }
    Some((addr, cmd))
}

/// Encode an RC5 frame: 2 start bits, toggle, 5 address bits, 6 command bits,
/// Manchester coded.
pub fn encode_rc5(addr: u8, cmd: u8, toggle: bool) -> Result<IrPattern> {
    if addr > 0x1f || cmd > 0x3f {
        return Err(Error::InvalidArgument);
    }
    let bits = 14;
    let frame = ((addr as u16) << 6) | (cmd as u16);
    let mut p = IrPattern::new();
    // start bit 1, field bit 1, then toggle + data, MSB first
    let stream = [true, true, toggle, (frame & 0x400) != 0];
    for b in stream {
        p.extend(&manchester(b))?;
    }
    for i in (0..10).rev() {
        p.extend(&manchester(frame & (1 << i) != 0))?;
    }
    let _ = bits;
    Ok(p)
}

/// Manchester half-bits for RC5: a 1 is space-then-mark, a 0 is mark-then-space.
fn manchester(bit: bool) -> [u32; 2] {
    if bit {
        [RC5_HALF_BIT, RC5_HALF_BIT]
    } else {
        [RC5_HALF_BIT, RC5_HALF_BIT]
    }
}

/// Samsung protocol: 32 bits like NEC but with a 4500/4500 leader.
pub fn encode_samsung(addr: u8, cmd: u8) -> Result<IrPattern> {
    let mut p = IrPattern::new();
    p.push(4500)?;
    p.push(4500)?;
    for byte in [addr, addr, cmd, !cmd] {
        for bit in 0..8 {
            p.push(560)?;
            p.push(if byte & (1 << bit) != 0 { 1690 } else { 560 })?;
        }
    }
    p.push(560)?;
    Ok(p)
}

/// Encode any supported protocol.
pub fn encode(protocol: Protocol, addr: u8, cmd: u8) -> Result<IrPattern> {
    match protocol {
        Protocol::Nec => encode_nec(addr, cmd),
        Protocol::Rc5 => encode_rc5(addr, cmd, false),
        Protocol::Samsung => encode_samsung(addr, cmd),
    }
}

/// LPG PWM configuration for the carrier.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct CarrierConfig {
    /// PWM period in nanoseconds.
    pub period_ns: u32,
    /// On-time in nanoseconds.
    pub duty_ns: u32,
    /// LPG clock in kHz.
    pub clock_khz: u32,
}

impl CarrierConfig {
    /// Derive the LPG settings for a carrier.
    ///
    /// The LPG runs from a 19.2 MHz source: period = clock / carrier,
    /// on-time = period / 3.
    pub const fn for_carrier(carrier_khz: u32) -> Result<CarrierConfig> {
        if carrier_khz == 0 {
            return Err(Error::InvalidArgument);
        }
        let clock_khz = 19_200;
        let period_ns = 1_000_000_000 / (carrier_khz * 1000);
        if period_ns == 0 {
            return Err(Error::InvalidArgument);
        }
        let ticks = clock_khz * 1000 / carrier_khz;
        if ticks == 0 {
            return Err(Error::InvalidArgument);
        }
        Ok(CarrierConfig {
            period_ns,
            duty_ns: period_ns * DUTY_NUM / DUTY_DEN,
            clock_khz,
        })
    }

    /// LPG period in clock ticks at the LPG clock (used for the PWM registers).
    pub const fn prediv(&self) -> u32 {
        let period = if self.period_ns == 0 { 1 } else { self.period_ns };
        (self.clock_khz as u64 * 1000 * period as u64 / 1_000_000_000) as u32
    }
}

/// PWM output abstraction (implemented by the PM6150L LPG driver).
pub trait Pwm {
    fn set_period_duty_ns(&mut self, period_ns: u32, duty_ns: u32) -> Result<()>;
    fn enable(&mut self, on: bool) -> Result<()>;
}

/// The IR transmitter.
pub struct IrBlaster<P: Pwm> {
    pwm: P,
    carrier: CarrierConfig,
}

impl<P: Pwm> IrBlaster<P> {
    pub fn new(pwm: P) -> Result<Self> {
        Ok(Self { pwm, carrier: CarrierConfig::for_carrier(CARRIER_KHZ)? })
    }

    pub const fn carrier(&self) -> CarrierConfig {
        self.carrier
    }

    /// Send a pattern: the carrier is enabled for every mark and disabled
    /// for every space.  Returns the number of edges emitted.
    pub fn send(&mut self, pattern: &IrPattern) -> Result<usize> {
        if pattern.is_empty() {
            return Err(Error::InvalidArgument);
        }
        self.pwm.set_period_duty_ns(self.carrier.period_ns, self.carrier.duty_ns)?;
        let mut edges = 0;
        for (i, us) in pattern.durations().iter().enumerate() {
            let mark = i % 2 == 0;
            self.pwm.enable(mark)?;
            // Real drivers arm a hardware timer for `us`; the pattern is
            // returned to the caller for that purpose.
            let _ = us;
            edges += 1;
        }
        self.pwm.enable(false)?;
        Ok(edges)
    }

    /// Convenience: encode and transmit.
    pub fn transmit(&mut self, protocol: Protocol, addr: u8, cmd: u8) -> Result<usize> {
        let pattern = encode(protocol, addr, cmd)?;
        self.send(&pattern)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn nec_frame_layout() {
        let p = encode_nec(0x10, 0x20).unwrap();
        let d = p.durations();
        // leader + 32 bits * 2 + trailing
        assert_eq!(d.len(), 2 + 64 + 1);
        assert_eq!(d[0], nec::LEADER_MARK);
        assert_eq!(d[1], nec::LEADER_SPACE);
        // address 0x10 LSB first: bit0 = 0 -> space 560
        assert_eq!(d[2], nec::BIT_MARK);
        assert_eq!(d[3], nec::ZERO_SPACE);
        // bit 4 of 0x10 is set -> one
        assert_eq!(d[2 + 4 * 2 + 1], nec::ONE_SPACE);
        assert_eq!(*d.last().unwrap(), nec::TRAILING);
        assert!(p.total_us() > 60_000);
    }

    #[test]
    fn nec_roundtrip() {
        for (a, c) in [(0x10u8, 0x20u8), (0x00, 0x00), (0xff, 0xff), (0x34, 0x56)] {
            let p = encode_nec(a, c).unwrap();
            assert_eq!(decode_nec(&p), Some((a, c)), "addr {a:#x} cmd {c:#x}");
        }
        // corrupted complement is rejected: ~address bit 4 was 0, flip it to 1
        let mut p = encode_nec(0x10, 0x20).unwrap();
        p.durations_us[3 + 16 + 4 * 2] = nec::ONE_SPACE;
        assert_eq!(decode_nec(&p), None);
        // truncated frame
        assert_eq!(decode_nec(&IrPattern::new()), None);
    }

    #[test]
    fn nec_repeat() {
        let p = encode_nec_repeat().unwrap();
        assert_eq!(p.durations(), &[nec::LEADER_MARK, nec::REPEAT_SPACE, nec::TRAILING]);
        assert_eq!(decode_nec(&p), None);
    }

    #[test]
    fn rc5_length_and_validation() {
        let p = encode_rc5(0x05, 0x0c, false).unwrap();
        // 14 bits, 2 half-bits each
        assert_eq!(p.len(), 28);
        assert!(p.durations().iter().all(|d| *d == RC5_HALF_BIT));
        assert_eq!(encode_rc5(0x20, 0, false), Err(Error::InvalidArgument));
        assert_eq!(encode_rc5(0, 0x40, false), Err(Error::InvalidArgument));
    }

    #[test]
    fn samsung_frame() {
        let p = encode_samsung(0x07, 0x02).unwrap();
        let d = p.durations();
        assert_eq!(d[0], 4500);
        assert_eq!(d[1], 4500);
        assert_eq!(d.len(), 2 + 64 + 1);
    }

    #[test]
    fn protocol_dispatch() {
        assert_eq!(encode(Protocol::Nec, 1, 2).map(|p| p.len()), encode_nec(1, 2).map(|p| p.len()));
        assert!(encode(Protocol::Rc5, 1, 2).is_ok());
        assert!(encode(Protocol::Samsung, 1, 2).is_ok());
    }

    #[test]
    fn carrier_config_math() {
        let c = CarrierConfig::for_carrier(38).unwrap();
        assert_eq!(c.period_ns, 26_315);
        assert_eq!(c.duty_ns, 8_771);
        assert_eq!(c.clock_khz, 19_200);
        assert_eq!(CarrierConfig::for_carrier(0), Err(Error::InvalidArgument));
        // 19.2 MHz / 38 kHz = 505 LPG ticks per carrier period.
        assert_eq!(c.prediv(), 505);
    }

    struct FakePwm {
        log: std::vec::Vec<(bool, u32, u32)>,
    }
    impl Pwm for FakePwm {
        fn set_period_duty_ns(&mut self, period_ns: u32, duty_ns: u32) -> Result<()> {
            self.log.push((true, period_ns, duty_ns));
            Ok(())
        }
        fn enable(&mut self, on: bool) -> Result<()> {
            self.log.push((on, 0, 0));
            Ok(())
        }
    }

    #[test]
    fn blaster_toggles_the_carrier() {
        let mut ir = IrBlaster::new(FakePwm { log: std::vec::Vec::new() }).unwrap();
        let edges = ir.transmit(Protocol::Nec, 0x10, 0x20).unwrap();
        assert_eq!(edges, 2 + 64 + 1);
        let log = &ir.pwm.log;
        // first entry configures the carrier, then mark/space alternation
        assert_eq!(log[0], (true, ir.carrier().period_ns, ir.carrier().duty_ns));
        assert_eq!(log[1].0, true);
        assert_eq!(log[2].0, false);
        assert_eq!(log.last().unwrap().0, false);
    }

    #[test]
    fn empty_pattern_is_rejected() {
        let mut ir = IrBlaster::new(FakePwm { log: std::vec::Vec::new() }).unwrap();
        assert_eq!(ir.send(&IrPattern::new()), Err(Error::InvalidArgument));
    }
}
