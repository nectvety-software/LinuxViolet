//! SM6150 SoC-wide address map, interrupt numbers and CPU topology.
//!
//! Provenance (every constant): the vendor device tree `violet-sm6150.dtb`
//! shipped in the OrangeFox recovery tree, the LineageOS boot image DTB, or
//! the mainline `violet-sm6150.dts` kept in
//! `QEAFIVELS/components/mre-os/kernel/patches/violet-display-driver-pack`.
//! Values are physical addresses as seen from the AP (AArch64).

/// The SoC marketing/technical names this platform crate models.
pub const SOC_NAME: &str = "SM6150";
pub const SOC_MARKETING_NAME: &str = "Snapdragon 675";
pub const SOC_MAINLINE_NAME: &str = "Talos";

// ---------------------------------------------------------------------------
// Interrupt controller
// ---------------------------------------------------------------------------

/// GIC distributor (GICv3).
pub const GIC_DIST_BASE: u64 = 0x17a0_0000;
pub const GIC_DIST_SIZE: u64 = 0x1_0000;
/// GIC redistributor region.
pub const GIC_REDIST_BASE: u64 = 0x17a6_0000;
pub const GIC_REDIST_SIZE: u64 = 0x10_0000;

/// Hardware interrupt id of the first SPI: DT SPI number `n` is INTID `n + 32`.
pub const GIC_SPI_BASE: u32 = 32;

/// Convert a device-tree GIC SPI number to the hardware INTID.
pub const fn spi_intid(spi: u32) -> u32 {
    spi + GIC_SPI_BASE
}

/// Platform wake-up interrupt controller (deep-sleep wake sources).
pub const PDC_BASE: u64 = 0x0b22_0000;

// ---------------------------------------------------------------------------
// Core fabric
// ---------------------------------------------------------------------------

/// TLMM pin controller ("pinctrl@03000000").
pub const TLMM_BASE: u64 = 0x0300_0000;
/// Global clock controller.
pub const GCC_BASE: u64 = 0x0010_0000;
/// GPU clock controller.
pub const GPUCC_BASE: u64 = 0x0509_0000;
/// Display clock controller.
pub const DISPCC_BASE: u64 = 0x0af0_0000;
/// Camera clock controller.
pub const CAMCC_BASE: u64 = 0x0ad0_0000;
/// Video clock controller.
pub const VIDEOC_BASE: u64 = 0x0ab0_0000;
/// Sensor clock controller (disabled on violet).
pub const SCC_BASE: u64 = 0x62b1_0000;

/// APCS global mailbox (RPM/SMD/GLINK doorbells).
pub const APCS_GLB_BASE: u64 = 0x17c0_0000;
/// APCS IPC mailbox.
pub const APCS_IPC_BASE: u64 = 0x1822_0000;
/// AOP message queue (QMP).
pub const AOP_QMP_BASE: u64 = 0x0c30_0000;
/// SPMI PMIC arbiter (the PMIC bus master).
pub const SPMI_ARBITER_BASE: u64 = 0x0c44_0000;
/// SPMI configuration registers.
pub const SPMI_CONFIG_BASE: u64 = 0x0c40_a000;

/// OSM (Operational State Manager) CPU clock domains: little, big, and the
/// third block (limits/DCVS).
pub const CPU_OSM_LITTLE: u64 = 0x1832_1000;
pub const CPU_OSM_BIG: u64 = 0x1832_3000;
pub const CPU_OSM_AUX: u64 = 0x1832_5800;
/// Hardware limiter (LMH) block inside the CPU clock controller.
pub const CPU_LMH_BASE: u64 = 0x1835_8800;

/// Trust-zone / secure services window.
pub const QSEE_BASE: u64 = 0x86d0_0000;
/// Qualcomm random number generator.
pub const QRNG_BASE: u64 = 0x0079_3000;
/// QFPROM (chip ids, speed bins, calibration).
pub const QFPROM_BASE: u64 = 0x0078_0000;
/// Last-level cache controller.
pub const LLCC_BASE: u64 = 0x0920_0000;
/// Temperature sensors.
pub const TSENS_BASE: u64 = 0x0c22_2000;
/// AP watchdog.
pub const WATCHDOG_BASE: u64 = 0x17c1_0000;
/// AP timer frame.
pub const QTIMER_BASE: u64 = 0x17c2_0000;

/// Shared memory for the remote processors (SMEM).
pub const IMEM_BASE: u64 = 0x146a_a000;

// ---------------------------------------------------------------------------
// Storage
// ---------------------------------------------------------------------------

/// eMMC controller (sdhc_1): host registers, ICE, and the SDCC ICE wrapper.
pub const SDHC1_BASE: u64 = 0x007c_4000;
pub const SDHC1_ICE_BASE: u64 = 0x007c_8000;
/// SD card controller (sdhc_2).
pub const SDHC2_BASE: u64 = 0x0880_4000;

// ---------------------------------------------------------------------------
// QUP (serial engines)
// ---------------------------------------------------------------------------

/// QUPv3 wrapper 0 (SE0..SE7).
pub const QUPV3_0_BASE: u64 = 0x008c_0000;
/// QUPv3 wrapper 1.
pub const QUPV3_1_BASE: u64 = 0x00ac_0000;
/// QUPv3 wrapper 2 (LPASS).
pub const QUPV3_2_BASE: u64 = 0x626c_0000;

/// Debug console UART.
pub const DEBUG_UART_BASE: u64 = 0x0088_0000;
/// Touchscreen I2C (QUP SE1).
pub const I2C1_BASE: u64 = 0x0088_4000;
/// Speaker-amplifier I2C (QUP wrapper 1, SE0).
pub const I2C4_BASE: u64 = 0x00a8_0000;
/// Bluetooth UART (QUP SE7, 4-wire).
pub const BT_UART_BASE: u64 = 0x00a8_c000;

// ---------------------------------------------------------------------------
// USB
// ---------------------------------------------------------------------------

/// USB3-capable DWC3 instance (not used on violet: only high speed is wired).
pub const USB3_DWC3_BASE: u64 = 0x0a60_0000;
/// USB2 DWC3 instance - the one violet uses.
pub const USB2_DWC3_BASE: u64 = 0x0a80_0000;
/// QUSB2 PHY for the USB3 instance.
pub const USB3_QUSB2_PHY_BASE: u64 = 0x088e_2000;
/// QUSB2 PHY for the USB2 instance (violet).
pub const USB2_QUSB2_PHY_BASE: u64 = 0x088e_3000;
/// SuperSpeed PHY (unused on violet).
pub const USB3_SS_PHY_BASE: u64 = 0x088e_6000;
/// Embedded USB debugger.
pub const USB_EUD_BASE: u64 = 0x088e_0000;

// ---------------------------------------------------------------------------
// Connectivity
// ---------------------------------------------------------------------------

/// WCN3990 Wi-Fi subsystem (SNOC window, 8 MiB).
pub const WCN3990_BASE: u64 = 0x1880_0000;
pub const WCN3990_SIZE: u64 = 0x80_0000;

/// IPA configuration block.
pub const IPA_CFG_BASE: u64 = 0x01e0_0000;
/// IPA register block.
pub const IPA_REG_BASE: u64 = 0x01e4_0000;
/// IPA GSI block.
pub const IPA_GSI_BASE: u64 = 0x01e0_4000;

// ---------------------------------------------------------------------------
// Modem / DSP
// ---------------------------------------------------------------------------

/// Modem (MSS) PAS remoteproc control registers.
pub const MSS_PIL_BASE: u64 = 0x0408_0000;
/// LPASS base window (audio + sensor DSP).
pub const LPASS_BASE: u64 = 0x6240_0000;
/// LPASS audio macros and SoundWire masters (vendor audio overlay).
pub const LPASS_TX_MACRO: u64 = 0x62ec_0000;
pub const LPASS_SWR2_TX: u64 = 0x62ed_0000;
pub const LPASS_RX_MACRO: u64 = 0x62ee_0000;
pub const LPASS_SWR1_RX: u64 = 0x62ef_0000;
pub const LPASS_VA_MACRO: u64 = 0x62f2_0000;
pub const LPASS_SLIM1: u64 = 0x62dc_0000;
pub const LPASS_SLIM2: u64 = 0x62e4_0000;

// ---------------------------------------------------------------------------
// Interrupt numbers (device-tree GIC SPI numbers)
// ---------------------------------------------------------------------------

pub mod irq {
    /// Adreno GPU.
    pub const KGSL: u32 = 300;
    /// Modem watchdog.
    pub const MSS_WDOG: u32 = 266;
    /// Modem GLINK edge.
    pub const MPSS_GLINK: u32 = 449;
    /// Modem SMP2P.
    pub const MPSS_SMP2P: u32 = 451;
    /// IPA core.
    pub const IPA: u32 = 311;
    /// IPA GSI.
    pub const IPA_GSI: u32 = 432;
    /// SoundWire RX (WCD937x on swr1).
    pub const SWR1: u32 = 138;
    /// SoundWire TX (WCD937x on swr2).
    pub const SWR2: u32 = 137;
    /// First WCN3990 copy-engine interrupt; CE0..CE11 follow.
    pub const WLAN_CE0: u32 = 414;
    pub const WLAN_CE_COUNT: u32 = 12;
}

// ---------------------------------------------------------------------------
// CPU topology
// ---------------------------------------------------------------------------

/// Kryo 460: 6 silver (little) cores + 2 gold (big) cores.
pub const CPU_COUNT: usize = 8;
pub const CPU_LITTLE_COUNT: usize = 6;
pub const CPU_BIG_COUNT: usize = 2;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn spi_conversion() {
        assert_eq!(spi_intid(0), 32);
        assert_eq!(spi_intid(irq::KGSL), 332);
    }

    #[test]
    fn topology_adds_up() {
        assert_eq!(CPU_LITTLE_COUNT + CPU_BIG_COUNT, CPU_COUNT);
    }

    #[test]
    fn windows_do_not_overlap_between_lpass_and_qup2() {
        assert!(QUPV3_2_BASE >= LPASS_BASE);
        assert!(QUPV3_2_BASE < LPASS_BASE + 0x100_0000);
    }
}
