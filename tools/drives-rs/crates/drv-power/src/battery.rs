//! Battery capacity estimation.
//!
//! Two estimators are fused, exactly like the vendor `qpnp-qg` driver does in
//! spirit:
//!
//! * **OCV** - open-circuit voltage mapped through a Li-ion discharge table.
//!   Only trustworthy when the pack has been resting (small current).
//! * **Coulomb counting** - integrating current over time gives the change
//!   in charge; this is what tracks usage while the phone is busy.
//!
//! The model keeps the state of charge in milli-percent fixed point, so it is
//! deterministic and host-testable with no floating point.

/// One point of the voltage -> state-of-charge table.
#[derive(Debug, Clone, Copy)]
pub struct OcvPoint {
    pub millivolts: u16,
    pub percent: u8,
}

/// A discharge curve, highest voltage first.
#[derive(Debug, Clone, Copy)]
pub struct OcvTable {
    points: &'static [OcvPoint],
}

impl OcvTable {
    pub const fn new(points: &'static [OcvPoint]) -> Self {
        Self { points }
    }

    /// Interpolate the state of charge for a pack voltage.
    pub fn soc_for(&self, millivolts: u16) -> u8 {
        let p = self.points;
        if p.is_empty() {
            return 0;
        }
        if millivolts >= p[0].millivolts {
            return p[0].percent;
        }
        let last = p[p.len() - 1];
        if millivolts <= last.millivolts {
            return last.percent;
        }
        for w in p.windows(2) {
            let (hi, lo) = (w[0], w[1]);
            if millivolts <= hi.millivolts && millivolts >= lo.millivolts {
                let span_v = (hi.millivolts - lo.millivolts) as i32;
                let span_p = hi.percent as i32 - lo.percent as i32;
                let dv = millivolts as i32 - lo.millivolts as i32;
                return (lo.percent as i32 + span_p * dv / span_v) as u8;
            }
        }
        last.percent
    }
}

/// Generic single-cell Li-ion curve for a 4.40 V pack (the violet battery is
/// a 4000 mAh-class 4.4 V cell).  The vendor table lives in the stock boot
/// image; this one is the conservative default and can be replaced by
/// constructing another [`OcvTable`].
pub const LIPO_4V4: OcvTable = OcvTable::new(&[
    OcvPoint { millivolts: 4400, percent: 100 },
    OcvPoint { millivolts: 4250, percent: 95 },
    OcvPoint { millivolts: 4150, percent: 88 },
    OcvPoint { millivolts: 4050, percent: 78 },
    OcvPoint { millivolts: 3950, percent: 65 },
    OcvPoint { millivolts: 3850, percent: 50 },
    OcvPoint { millivolts: 3780, percent: 38 },
    OcvPoint { millivolts: 3720, percent: 28 },
    OcvPoint { millivolts: 3660, percent: 18 },
    OcvPoint { millivolts: 3600, percent: 10 },
    OcvPoint { millivolts: 3500, percent: 4 },
    OcvPoint { millivolts: 3400, percent: 1 },
    OcvPoint { millivolts: 3000, percent: 0 },
]);

/// Current below which the pack is considered at rest (mA).
pub const REST_CURRENT_MA: i32 = 50;
/// Voltage at which a charging pack is considered full.
pub const FULL_MV: u16 = 4380;
/// Current below which a charging pack at high voltage is full.
pub const FULL_CURRENT_MA: i32 = 120;

/// Fused battery model.  All charge is tracked in micro-amp-hours.
#[derive(Debug, Clone, Copy)]
pub struct BatteryModel {
    ocv: OcvTable,
    design_uah: i64,
    remaining_uah: i64,
    /// Sub-uAh remainder of the coulomb counter so repeated updates do not
    /// lose charge to truncation.
    charge_remainder: i64,
    soc_milli: i32,
    last_mv: u16,
    last_ma: i32,
    charging: bool,
    full: bool,
}

impl BatteryModel {
    /// `capacity_mah` is the pack's design capacity (4000 for violet).
    pub fn new(capacity_mah: u32, ocv: OcvTable, initial_mv: u16) -> Self {
        let design_uah = capacity_mah as i64 * 1000;
        let soc = ocv.soc_for(initial_mv) as i32 * 1000;
        Self {
            ocv,
            design_uah,
            remaining_uah: design_uah * soc as i64 / 100_000,
            charge_remainder: 0,
            soc_milli: soc,
            last_mv: initial_mv,
            last_ma: 0,
            charging: false,
            full: false,
        }
    }

    pub fn percent(&self) -> u8 {
        ((self.soc_milli + 500) / 1000).clamp(0, 100) as u8
    }

    /// State of charge in milli-percent (0..=100000).
    pub fn soc_milli(&self) -> i32 {
        self.soc_milli
    }

    pub fn is_charging(&self) -> bool {
        self.charging
    }

    pub fn is_full(&self) -> bool {
        self.full
    }

    /// Feed one measurement.
    ///
    /// * `voltage_mv` - pack voltage
    /// * `current_ma` - positive while charging
    /// * `dt_ms` - time since the previous update
    ///
    /// Returns the new state of charge in milli-percent.
    pub fn update(&mut self, voltage_mv: u16, current_ma: i32, dt_ms: u32) -> i32 {
        self.last_mv = voltage_mv;
        self.last_ma = current_ma;
        self.charging = current_ma > 0;

        // Coulomb counting: mA * ms / 3600 = uAh, with the remainder carried
        // so a long run of small deltas stays exact.
        let num = current_ma as i64 * dt_ms as i64 + self.charge_remainder;
        let duah = num / 3600;
        self.charge_remainder = num % 3600;
        self.remaining_uah = (self.remaining_uah + duah).clamp(0, self.design_uah);
        let counted = (self.remaining_uah * 100_000 / self.design_uah) as i32;

        if current_ma.abs() < REST_CURRENT_MA {
            // Pack is resting: trust the voltage, but move smoothly.
            let ocv = self.ocv.soc_for(voltage_mv) as i32 * 1000;
            self.soc_milli = (self.soc_milli * 3 + ocv) / 4;
        } else {
            // Under load the coulomb counter is authoritative.
            self.soc_milli = counted;
        }
        self.full = self.charging && voltage_mv >= FULL_MV && current_ma < FULL_CURRENT_MA;
        self.soc_milli = self.soc_milli.clamp(0, 100_000);
        self.soc_milli
    }

    /// Re-place the model on the OCV curve (e.g. after a long sleep).
    pub fn resync(&mut self, voltage_mv: u16) -> i32 {
        self.soc_milli = self.ocv.soc_for(voltage_mv) as i32 * 1000;
        self.remaining_uah = self.design_uah * self.soc_milli as i64 / 100_000;
        self.charge_remainder = 0;
        self.last_mv = voltage_mv;
        self.soc_milli
    }

    /// Capacity fade: the pack now holds less than the design capacity.
    pub fn set_aged_capacity(&mut self, capacity_mah: u32) {
        let new = (capacity_mah as i64 * 1000).max(1);
        // Preserve the state of charge, not the charge itself.
        self.remaining_uah = new * self.soc_milli as i64 / 100_000;
        self.design_uah = new;
    }

    pub fn last_voltage_mv(&self) -> u16 {
        self.last_mv
    }

    pub fn last_current_ma(&self) -> i32 {
        self.last_ma
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn model() -> BatteryModel {
        BatteryModel::new(4000, LIPO_4V4, 4000)
    }

    #[test]
    fn ocv_interpolates_and_clamps() {
        assert_eq!(LIPO_4V4.soc_for(4400), 100);
        assert_eq!(LIPO_4V4.soc_for(9999), 100);
        assert_eq!(LIPO_4V4.soc_for(1000), 0);
        assert_eq!(LIPO_4V4.soc_for(3850), 50);
        let mid = LIPO_4V4.soc_for(3800);
        assert!(mid > 38 && mid < 50, "{mid}");
        let empty = OcvTable::new(&[]);
        assert_eq!(empty.soc_for(4000), 0);
    }

    #[test]
    fn ocv_is_monotonic() {
        let mut last = 0;
        for mv in (3000..=4400).step_by(10) {
            let s = LIPO_4V4.soc_for(mv);
            assert!(s >= last, "soc must not decrease with voltage");
            last = s;
        }
    }

    #[test]
    fn coulomb_counting_is_exact() {
        let mut m = model();
        m.resync(4266); // ~95%
        let start = m.soc_milli();
        // Discharge at 1 A for 1 hour = 1000 mAh of a 4000 mAh pack = 25%.
        let mut soc = start;
        for _ in 0..360 {
            soc = m.update(4000, -1000, 10_000);
        }
        assert_eq!(start - soc, 25_000, "expected exactly 25% of charge");
    }

    #[test]
    fn charging_raises_and_discharging_lowers() {
        let mut m = model();
        m.resync(3800);
        let s0 = m.soc_milli();
        m.update(3820, 800, 60_000);
        let s1 = m.soc_milli();
        assert!(s1 > s0);
        assert!(m.is_charging());
        m.update(3700, -800, 60_000);
        assert!(m.soc_milli() < s1);
        assert!(!m.is_charging());
    }

    #[test]
    fn resting_snaps_towards_ocv() {
        let mut m = model();
        m.resync(4200);
        for _ in 0..5 {
            m.update(3850, 5, 1000);
        }
        // Moves towards the OCV value of 50% without jumping there at once.
        let p = m.percent();
        assert!(p > 55 && p < 70, "{p}");
    }

    #[test]
    fn full_detection_needs_voltage_and_low_current() {
        let mut m = model();
        m.resync(4350);
        m.update(4390, 400, 1000);
        assert!(!m.is_full());
        m.update(4390, 80, 1000);
        assert!(m.is_full());
        m.update(4300, -300, 1000);
        assert!(!m.is_full());
    }

    #[test]
    fn clamps_at_both_ends() {
        let mut m = model();
        for _ in 0..1000 {
            m.update(3000, -3000, 60_000);
        }
        assert_eq!(m.soc_milli(), 0);
        assert_eq!(m.percent(), 0);
        for _ in 0..1000 {
            m.update(4400, 3000, 60_000);
        }
        assert_eq!(m.soc_milli(), 100_000);
        assert_eq!(m.percent(), 100);
    }

    #[test]
    fn aging_preserves_soc() {
        let mut m = model();
        m.resync(4000);
        let soc = m.soc_milli();
        m.set_aged_capacity(3200);
        assert_eq!(m.soc_milli(), soc);
        assert_eq!(m.remaining_uah, 3_200_000 * soc as i64 / 100_000);
    }

    #[test]
    fn percent_rounds() {
        let mut m = model();
        m.resync(3850);
        assert_eq!(m.percent(), 50);
        assert_eq!(m.last_voltage_mv(), 3850);
        assert_eq!(m.last_current_ma(), 0);
    }
}
