//! Xiaomi Redmi Note 7 Pro (`violet`) board description.
//!
//! Every value is sourced from the vendor device tree of the device
//! (`violet-sm6150.dtb`), the mainline `violet-sm6150.dts`, or the device
//! configuration trees under `lineageos-src/device/xiaomi/violet`.  This
//! module is board truth only - behaviour lives in the driver crates.

/// Marketing and internal board names.
pub const MODEL: &str = "Redmi Note 7 Pro";
pub const CODENAME: &str = "violet";
pub const MANUFACTURER: &str = "Xiaomi";
pub const SOC: &str = "SM6150";

// ---------------------------------------------------------------------------
// Display: Shenchao NT36672A FHD+ video-mode panel on DSI0
// ---------------------------------------------------------------------------

pub const PANEL_WIDTH: u32 = 1080;
pub const PANEL_HEIGHT: u32 = 2340;
/// Horizontal front/back porch and sync widths (pixels).
pub const PANEL_HFP: u32 = 90;
pub const PANEL_HSA: u32 = 2;
pub const PANEL_HBP: u32 = 120;
/// Vertical front/back porch and sync widths (lines).
pub const PANEL_VFP: u32 = 10;
pub const PANEL_VSA: u32 = 3;
pub const PANEL_VBP: u32 = 8;
pub const PANEL_REFRESH_HZ: u32 = 60;
pub const PANEL_LANES: u8 = 4;
/// Data-lane remap from the mainline DT (`data-lanes = <1 2 3 0>`).
pub const PANEL_DATA_LANES: [u8; 4] = [1, 2, 3, 0];
pub const PANEL_RESET_GPIO: u16 = 91;
pub const PANEL_WIDTH_MM: u32 = 67;
pub const PANEL_HEIGHT_MM: u32 = 145;

// ---------------------------------------------------------------------------
// Touch: Novatek NT36672A TDDI on QUP i2c1
// ---------------------------------------------------------------------------

/// Register-map address used for data transfers (the vendor `I2C_FW_Address`).
pub const TOUCH_I2C_FW_ADDR: u8 = 0x01;
/// Hardware command window (reset 0x69, idle 0xA5).
pub const TOUCH_I2C_HW_ADDR: u8 = 0x62;
pub const TOUCH_IRQ_GPIO: u16 = 89;
pub const TOUCH_RESET_GPIO: u16 = 88;
pub const TOUCH_I2C_HZ: u32 = 400_000;

// ---------------------------------------------------------------------------
// Connectivity: WCN3990 combo chip
// ---------------------------------------------------------------------------

/// CNSS_WLAN_EN strap pin.
pub const WLAN_EN_GPIO: u16 = 98;
/// Bluetooth UART runs up to 3.2 Mbaud on violet.
pub const BT_UART_MAX_BAUD: u32 = 3_200_000;
/// Bluetooth reset line is not described by the stock DT.

// ---------------------------------------------------------------------------
// Audio
// ---------------------------------------------------------------------------

/// WCD9375 codec reset (vendor `msm_cdc_pinctrl@24`).
pub const WCD_RESET_GPIO: u16 = 24;
/// TAS2563 speaker amplifier.
pub const TAS2563_I2C_ADDR: u8 = 0x4c;
pub const TAS2563_RESET_GPIO: u16 = 22;
/// SoundWire slave addresses of the codec (vendor `sdw20217010a00`).
pub const WCD937X_RX_SLAVE: u8 = 4;
pub const WCD937X_TX_SLAVE: u8 = 3;

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

/// Volume-up is a PM6150L GPIO, active low, pulled up.
pub const VOL_UP_PMICL_GPIO: u16 = 2;
/// Volume-down is the PM6150 RESIN input; power is KPDPWR.

// ---------------------------------------------------------------------------
// Fingerprint
// ---------------------------------------------------------------------------

pub const FINGERPRINT_IRQ_GPIO: u16 = 93;
pub const FINGERPRINT_RESET_GPIO: u16 = 101;

// ---------------------------------------------------------------------------
// Memory carve-outs (from the mainline violet DT, matching the vendor map)
// ---------------------------------------------------------------------------

pub mod memory {
    /// Modem firmware window.
    pub const MODEM_BASE: u64 = 0x8b00_0000;
    pub const MODEM_SIZE: u64 = 0x07e0_0000;
    /// WLAN MSA (firmware data) window.
    pub const WLAN_MSA_BASE: u64 = 0x9330_0000;
    pub const WLAN_MSA_SIZE: u64 = 0x0020_0000;
    /// ADSP firmware window.
    pub const ADSP_BASE: u64 = 0x9530_0000;
    pub const ADSP_SIZE: u64 = 0x01e0_0000;
    /// CDSP firmware window.
    pub const CDSP_BASE: u64 = 0x93b0_0000;
    pub const CDSP_SIZE: u64 = 0x0180_0000;
    /// GPU zap shader scratch region.
    pub const GPU_ZAP_BASE: u64 = 0x9711_5000;
    pub const GPU_ZAP_SIZE: u64 = 0x2000;
}

// ---------------------------------------------------------------------------
// Regulator rails used by the board
// ---------------------------------------------------------------------------

/// Logical rail index used with [`drv_core::bus::Regulator`].
///
/// The platform regulator controller maps these to RPMh resources; the
/// string name is the vendor DT label and is kept here for documentation.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Rail {
    /// pm6150 LDO4 - USB PHY 0.925 V / DSI PHY.
    PM6150L4,
    /// pm6150 LDO9 - WCN3990 CX-MX.
    PM6150L9,
    /// pm6150 LDO10 - WCD9375 RXTX / PX.
    PM6150L10,
    /// pm6150 LDO11 - USB 1.8 V.
    PM6150L11,
    /// pm6150 LDO13 - touch I/O 1.8 V.
    PM6150L13,
    /// pm6150 LDO15 - WCD9375 buck.
    PM6150L15,
    /// pm6150 LDO17 - USB 3.0 V.
    PM6150L17,
    /// pm6150l LDO1 - WCN3990 1.8 V XO.
    PM6150LL1,
    /// pm6150l LDO2 - WCN3990 1.3 V RFA.
    PM6150LL2,
    /// pm6150l LDO10 - WCN3990 3.3 V CH0 / mic bias.
    PM6150LL10,
    /// pm6150l BOB - WCN3990 CH0 high-current rail.
    PM6150LBob,
}

impl Rail {
    /// Rail id passed to the platform regulator controller.
    pub const fn id(self) -> u32 {
        self as u32
    }

    /// Vendor DT label, for logs and the HAL description.
    pub const fn name(self) -> &'static str {
        match self {
            Rail::PM6150L4 => "pm6150_l4",
            Rail::PM6150L9 => "pm6150_l9",
            Rail::PM6150L10 => "pm6150_l10",
            Rail::PM6150L11 => "pm6150_l11",
            Rail::PM6150L13 => "pm6150_l13",
            Rail::PM6150L15 => "pm6150_l15",
            Rail::PM6150L17 => "pm6150_l17",
            Rail::PM6150LL1 => "pm6150l_l1",
            Rail::PM6150LL2 => "pm6150l_l2",
            Rail::PM6150LL10 => "pm6150l_l10",
            Rail::PM6150LBob => "pm6150l_bob",
        }
    }
}

/// The four WCN3990 rails in power-up order: (rail, nominal microvolts).
pub const WCN3990_RAILS: [(Rail, u32); 4] = [
    (Rail::PM6150L9, 640_000),
    (Rail::PM6150LL1, 1_800_000),
    (Rail::PM6150LL2, 1_304_000),
    (Rail::PM6150LL10, 3_300_000),
];

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn panel_totals_match_the_mode() {
        let htotal = PANEL_WIDTH + PANEL_HFP + PANEL_HSA + PANEL_HBP;
        let vtotal = PANEL_HEIGHT + PANEL_VFP + PANEL_VSA + PANEL_VBP;
        // Same arithmetic as mainline's shenchao_fhdplus_mode.clock.
        let pclk_khz = (htotal as u64 * vtotal as u64 * PANEL_REFRESH_HZ as u64) / 1000;
        assert!(pclk_khz > 100_000 && pclk_khz < 200_000, "{pclk_khz}");
    }

    #[test]
    fn rail_ids_are_unique() {
        use Rail::*;
        let rails = [PM6150L4, PM6150L9, PM6150L10, PM6150L11, PM6150L13, PM6150L15,
            PM6150L17, PM6150LL1, PM6150LL2, PM6150LL10, PM6150LBob];
        for (i, a) in rails.iter().enumerate() {
            for b in &rails[i + 1..] {
                assert_ne!(a.id(), b.id());
                assert_ne!(a.name(), b.name());
            }
        }
    }

    #[test]
    fn wcn3990_rails_are_the_vendor_four() {
        assert_eq!(WCN3990_RAILS.len(), 4);
        assert_eq!(WCN3990_RAILS[0].0, Rail::PM6150L9);
        assert_eq!(WCN3990_RAILS[3].0, Rail::PM6150LL10);
    }
}
