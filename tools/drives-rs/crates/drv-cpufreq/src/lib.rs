//! Kryo 460 CPU frequency scaling through the OSM clock controller.
//!
//! The two clusters (6 silver cores cpu0..5, 2 gold cores cpu6..7) are driven
//! by the Operational State Manager at `0x18321000` (cluster 0),
//! `0x18323000` (cluster 1) and `0x18325800` (limits/DCVS).  The OPP tables
//! are the vendor DT `qcom,cpufreq-table` values in [`drv_soc::opp`]:
//!
//! * little: 1.7088, 1.5936, 1.3632 GHz
//! * big:    2.0144, 1.7088, 1.3632, 1.2096, 1.0176, 0.7688, 0.6528 GHz

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::{Error, Result};
use drv_soc::opp::{Cluster, CPU_BIG_KHZ, CPU_LITTLE_KHZ};

/// OSM register offsets for one frequency domain.
pub mod regs {
    /// Domain enable.
    pub const ENABLE: u32 = 0x000;
    /// Frequency lookup table (one entry per performance state), 0x110.
    pub const LUT_TABLE: u32 = 0x110;
    /// Number of LUT entries.
    pub const LUT_COUNT: u32 = 0x1c0;
    /// Requested performance state.
    pub const PERF_STATE: u32 = 0x920;
    /// Interrupt status (frequency change complete).
    pub const INTERRUPT_STATUS: u32 = 0x930;
    pub const INTERRUPT_CLEAR: u32 = 0x940;
    pub const INTERRUPT_ENABLE: u32 = 0x950;
    /// Hardware DCVS floor/ceiling.
    pub const DCVS_FLOOR: u32 = 0x40;
    pub const DCVS_CEILING: u32 = 0x44;
    /// Stride between the two CPU clusters in the OSM block.
    pub const CLUSTER_STRIDE: u64 = 0x2000;
    /// Interrupt bit: frequency request completed.
    pub const IRQ_FREQ_DONE: u32 = 1 << 0;
}

/// The OSM hardware block.
#[derive(Debug, Clone, Copy)]
pub struct Osm {
    base: u64,
}

impl Osm {
    pub const fn new(base: u64) -> Self {
        Self { base }
    }

    pub const fn base(&self) -> u64 {
        self.base
    }

    /// Per-cluster domain base.
    pub const fn domain_base(&self, cluster: Cluster) -> u64 {
        match cluster {
            Cluster::Little => self.base,
            Cluster::Big => self.base + regs::CLUSTER_STRIDE,
        }
    }

    /// Supported frequencies of a cluster, fastest first.
    pub const fn frequencies(cluster: Cluster) -> &'static [u32] {
        match cluster {
            Cluster::Little => CPU_LITTLE_KHZ,
            Cluster::Big => CPU_BIG_KHZ,
        }
    }

    /// LUT entry index for a frequency (rounded down).
    pub fn lut_index(cluster: Cluster, khz: u32) -> usize {
        cluster.index_for(khz)
    }

    /// LUT register offset holding the frequency of performance state `ps`.
    pub const fn lut_offset(ps: usize) -> u32 {
        regs::LUT_TABLE + 4 * ps as u32
    }
}

/// Per-cluster frequency policy.
#[derive(Debug, Clone, Copy)]
pub struct CpuFreqPolicy {
    cluster: Cluster,
    min_khz: u32,
    max_khz: u32,
    current_khz: u32,
}

impl CpuFreqPolicy {
    pub fn new(cluster: Cluster) -> Self {
        let opps = Osm::frequencies(cluster);
        let max = opps[0];
        let min = opps[opps.len() - 1];
        Self { cluster, min_khz: min, max_khz: max, current_khz: max }
    }

    pub const fn cluster(&self) -> Cluster {
        self.cluster
    }

    pub const fn current_khz(&self) -> u32 {
        self.current_khz
    }

    pub const fn min_khz(&self) -> u32 {
        self.min_khz
    }

    pub const fn max_khz(&self) -> u32 {
        self.max_khz
    }

    /// Effective window after clamping to the OPP table.
    fn window(&self) -> (u32, u32) {
        let opps = Osm::frequencies(self.cluster);
        let lo = opps[opps.len() - 1];
        let hi = opps[0];
        (self.min_khz.clamp(lo, hi), self.max_khz.clamp(lo, hi))
    }

    /// Set the user-visible frequency limits (e.g. from the settings app).
    pub fn set_limits(&mut self, min_khz: u32, max_khz: u32) -> Result<()> {
        if min_khz > max_khz {
            return Err(Error::InvalidArgument);
        }
        self.min_khz = min_khz;
        self.max_khz = max_khz;
        Ok(())
    }

    /// Pick the highest OPP not above `want` and inside the window.
    pub fn pick(&self, want: u32) -> u32 {
        let (lo, hi) = self.window();
        let want = want.clamp(lo, hi);
        let opps = Osm::frequencies(self.cluster);
        opps.iter().copied().find(|f| *f <= want).unwrap_or(lo)
    }

    /// Request a frequency.  Returns the frequency that will be programmed.
    pub fn request(&mut self, want_khz: u32) -> Result<u32> {
        let chosen = self.pick(want_khz);
        self.current_khz = chosen;
        Ok(chosen)
    }

    /// Frequency floor from the scheduler's utilization hint.
    pub fn boost(&mut self, khz: u32) -> Result<u32> {
        let target = khz.max(self.current_khz);
        self.request(target)
    }

    /// Thermal throttle: drop the ceiling as temperature rises.
    ///
    /// Above 60 C every started 10 C band removes one OPP from the top.
    pub fn thermal_limit(&mut self, temp_c: i32) -> u32 {
        let opps = Osm::frequencies(self.cluster);
        let steps = if temp_c <= 60 { 0 } else { (((temp_c - 60) as usize) + 9) / 10 };
        let idx = steps.min(opps.len() - 1);
        let ceiling = opps[idx];
        self.max_khz = ceiling;
        self.current_khz = self.current_khz.min(ceiling);
        ceiling
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn opp_tables_come_from_the_dtb() {
        assert_eq!(CPU_LITTLE_KHZ, &[1_708_800, 1_593_600, 1_363_200]);
        assert_eq!(CPU_BIG_KHZ[0], 2_014_400);
        assert_eq!(CPU_BIG_KHZ.len(), 7);
    }

    #[test]
    fn osm_domain_addresses() {
        let osm = Osm::new(0x1832_1000);
        assert_eq!(osm.domain_base(Cluster::Little), 0x1832_1000);
        assert_eq!(osm.domain_base(Cluster::Big), 0x1832_3000);
        assert_eq!(Osm::lut_offset(0), 0x110);
        assert_eq!(Osm::lut_offset(3), 0x11c);
        assert_eq!(Osm::lut_index(Cluster::Big, 1_500_000), 2);
    }

    #[test]
    fn policy_starts_at_max() {
        let p = CpuFreqPolicy::new(Cluster::Big);
        assert_eq!(p.current_khz(), 2_014_400);
        assert_eq!(p.min_khz(), 652_800);
        assert_eq!(p.max_khz(), 2_014_400);
        assert_eq!(p.cluster(), Cluster::Big);
    }

    #[test]
    fn requests_round_down_to_a_supported_opp() {
        let mut p = CpuFreqPolicy::new(Cluster::Big);
        assert_eq!(p.request(1_500_000), Ok(1_363_200));
        assert_eq!(p.request(2_014_400), Ok(2_014_400));
        assert_eq!(p.request(1), Ok(652_800));
        assert_eq!(p.request(9_999_999), Ok(2_014_400));
        assert_eq!(p.current_khz(), 2_014_400);
    }

    #[test]
    fn limits_clamp_requests() {
        let mut p = CpuFreqPolicy::new(Cluster::Big);
        p.set_limits(1_000_000, 1_400_000).unwrap();
        assert_eq!(p.request(2_014_400), Ok(1_363_200));
        assert_eq!(p.request(500_000), Ok(768_800));
        assert_eq!(p.set_limits(2_000_000, 1_000_000), Err(Error::InvalidArgument));
        // Limits outside the table are clamped.
        p.set_limits(1, 99_000_000).unwrap();
        assert_eq!(p.request(1), Ok(652_800));
    }

    #[test]
    fn boost_never_slows_down() {
        let mut p = CpuFreqPolicy::new(Cluster::Little);
        p.request(1_363_200).unwrap();
        assert_eq!(p.boost(1_000_000), Ok(1_363_200));
        assert_eq!(p.boost(1_593_600), Ok(1_593_600));
    }

    #[test]
    fn thermal_limits_step_down_and_recover() {
        let mut p = CpuFreqPolicy::new(Cluster::Big);
        assert_eq!(p.thermal_limit(45), 2_014_400);
        assert_eq!(p.thermal_limit(65), 1_708_800);
        assert_eq!(p.thermal_limit(75), 1_363_200);
        assert_eq!(p.current_khz(), 1_363_200);
        // very hot: pinned to the lowest OPP
        assert_eq!(p.thermal_limit(200), 652_800);
        assert_eq!(p.current_khz(), 652_800);
        // cooling down restores the ceiling
        assert_eq!(p.thermal_limit(40), 2_014_400);
    }

    #[test]
    fn little_cluster_policy() {
        let mut p = CpuFreqPolicy::new(Cluster::Little);
        assert_eq!(p.request(1_500_000), Ok(1_363_200));
        assert_eq!(p.request(1_600_000), Ok(1_593_600));
        assert_eq!(p.request(1_708_800), Ok(1_708_800));
    }
}
