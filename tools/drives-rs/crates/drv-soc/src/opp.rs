//! Operating-performance points (frequency tables) for violet.
//!
//! CPU tables: vendor DT `qcom,cpufreq-table-0/6` in
//! `cpucc@18321000` (values are kHz).
//! GPU levels: vendor DT `qcom,gpu-pwrlevels` (values converted from Hz).

/// One CPU cluster and the cores that belong to it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Cluster {
    /// Six Kryo 460 Silver cores, cpu0..cpu5.
    Little,
    /// Two Kryo 460 Gold cores, cpu6..cpu7.
    Big,
}

/// Little cluster OPPs in kHz, fastest first.
pub const CPU_LITTLE_KHZ: &[u32] = &[1_708_800, 1_593_600, 1_363_200];
/// Big cluster OPPs in kHz, fastest first.
pub const CPU_BIG_KHZ: &[u32] =
    &[2_014_400, 1_708_800, 1_363_200, 1_209_600, 1_017_600, 768_800, 652_800];
/// Adreno 612 power levels in MHz, fastest first (the last entry is the
/// always-present minimum before power collapse).
pub const GPU_MHZ: &[u32] = &[845, 745, 700, 550, 435, 290];

impl Cluster {
    pub const fn cpus(self) -> &'static [usize] {
        match self {
            Cluster::Little => &[0, 1, 2, 3, 4, 5],
            Cluster::Big => &[6, 7],
        }
    }

    pub const fn opps_khz(self) -> &'static [u32] {
        match self {
            Cluster::Little => CPU_LITTLE_KHZ,
            Cluster::Big => CPU_BIG_KHZ,
        }
    }

    /// Highest frequency the cluster supports, in kHz.
    pub const fn max_khz(self) -> u32 {
        match self {
            Cluster::Little => CPU_LITTLE_KHZ[0],
            Cluster::Big => CPU_BIG_KHZ[0],
        }
    }

    /// Pick the OPP table index for a requested frequency (rounded down).
    pub fn index_for(self, khz: u32) -> usize {
        let table = self.opps_khz();
        table.iter().position(|f| *f <= khz).unwrap_or(table.len() - 1)
    }
}

/// Pick the GPU level index for a requested frequency in MHz (rounded down).
pub fn gpu_index_for(mhz: u32) -> usize {
    GPU_MHZ.iter().position(|f| *f <= mhz).unwrap_or(GPU_MHZ.len() - 1)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tables_are_sorted_descending() {
        for t in [CPU_LITTLE_KHZ, CPU_BIG_KHZ] {
            assert!(t.windows(2).all(|w| w[0] > w[1]), "{t:?}");
        }
        assert!(GPU_MHZ.windows(2).all(|w| w[0] > w[1]));
    }

    #[test]
    fn big_cluster_is_faster_than_little() {
        assert!(Cluster::Big.max_khz() > Cluster::Little.max_khz());
    }

    #[test]
    fn cluster_cpu_lists_cover_the_soc() {
        let mut all: Vec<usize> = Cluster::Little.cpus().iter().chain(Cluster::Big.cpus()).copied().collect();
        all.sort_unstable();
        assert_eq!(all, (0..8).collect::<Vec<_>>());
    }

    #[test]
    fn index_rounds_down() {
        assert_eq!(Cluster::Big.index_for(2_014_400), 0);
        assert_eq!(Cluster::Big.index_for(2_000_000), 1);
        assert_eq!(Cluster::Big.index_for(1), Cluster::Big.opps_khz().len() - 1);
        assert_eq!(gpu_index_for(845), 0);
        assert_eq!(gpu_index_for(800), 1);
        assert_eq!(gpu_index_for(0), GPU_MHZ.len() - 1);
    }
}
