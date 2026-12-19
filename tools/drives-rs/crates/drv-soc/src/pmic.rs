//! PM6150 / PM6150L PMIC peripheral map.
//!
//! The SPMI slave ids and peripheral base addresses come straight from the
//! vendor device tree (`qcom,spmi@c440000` children).  In SPMI terms a
//! peripheral is addressed by `(USID, 16-bit address)` and then an 8-bit
//! register inside it; drivers here use the constants below with the
//! [`drv-core::bus::Spmi`] trait.

/// Slave ids (SPMI USIDs) as declared by `reg = <n 0>` in the vendor DT.
pub mod slave {
    /// PM6150, primary die.
    pub const PM6150: u8 = 0;
    /// PM6150 secondary slave id (carries the vibrator block).
    pub const PM6150_SECONDARY: u8 = 1;
    /// PM6150L, primary die.
    pub const PM6150L: u8 = 4;
    /// PM6150L secondary slave id (WLED, LCDB, LEDs, PWMs).
    pub const PM6150L_SECONDARY: u8 = 5;
}

/// PM6150 peripheral addresses.
pub mod pm6150 {
    pub const REVID: u16 = 0x0100;
    pub const PON: u16 = 0x0800;
    pub const MISC: u16 = 0x0900;
    pub const TEMP_ALARM: u16 = 0x2400;
    pub const VADC: u16 = 0x3100;
    pub const ADC_TM: u16 = 0x3500;
    pub const PMIC_CLK: u16 = 0x5b00;
    pub const RTC_WRITE: u16 = 0x6000;
    pub const RTC_ALARM: u16 = 0x6100;
    pub const GPIO: u16 = 0x0c00;
    pub const BCL: u16 = 0x1d00;

    /// SMB5 charger top-level and its sub-blocks.
    pub const SMB5_CHGR: u16 = 0x1000;
    pub const SMB5_DCDC: u16 = 0x1100;
    pub const SMB5_BATIF: u16 = 0x1200;
    pub const SMB5_USB: u16 = 0x1300;
    pub const SMB5_DC: u16 = 0x1400;
    pub const SMB5_TYPEC: u16 = 0x1500;
    pub const SMB5_MISC: u16 = 0x1600;
    pub const USB_PDPHY: u16 = 0x1700;

    /// Battery fuel gauge and its SDAM backing store.
    pub const QG: u16 = 0x4800;
    pub const QG_SDAM: u16 = 0xb600;
    pub const SMB5_SDAM: u16 = 0xb100;

    /// Haptic driver lives on the secondary slave id.
    pub const VIBRATOR: u16 = 0x5300;
}

/// PM6150L peripheral addresses.
pub mod pm6150l {
    pub const REVID: u16 = 0x0100;
    pub const PON: u16 = 0x0800;
    pub const TEMP_ALARM: u16 = 0x2400;
    pub const VADC: u16 = 0x3100;
    pub const BCL: u16 = 0x3d00;
    pub const GPIO: u16 = 0x0c00;

    /// LPG (PWM) channels 1..3.
    pub const PWM_LPG: u16 = 0xb100;
    /// Another PWM block (RGB / keypad).
    pub const PWM_AUX: u16 = 0xbc00;
    /// Tri-LED controller: flash and torch.
    pub const LEDS: u16 = 0xd300;
    /// White LED backlight driver.
    pub const WLED: u16 = 0xd800;
    /// LCD bias supply (panel AVDD/AVEE).
    pub const LCDB: u16 = 0xec00;
}

/// VADC channel numbers used on violet.
pub mod adc_channel {
    pub const REF_GND: u8 = 0x00;
    pub const DIE_TEMP: u8 = 0x06;
    pub const USB_IN_I: u8 = 0x07;
    pub const USB_IN_V: u8 = 0x08;
    pub const CHG_TEMP: u8 = 0x09;
    pub const SMB1390_THERM: u8 = 0x0f;
    pub const MID_CHG: u8 = 0x1e;
    pub const BAT_THERM_30K: u8 = 0x2a;
    pub const BAT_THERM: u8 = 0x4a;
    pub const BAT_ID: u8 = 0x4b;
    pub const XO_THERM: u8 = 0x4c;
    pub const SDM_THERM: u8 = 0x4e;
    pub const CONN_THERM: u8 = 0x50;
    pub const BAT_THERM_400K: u8 = 0x6a;
    pub const VPH_PWR: u8 = 0x83;
    pub const VBAT_SNS: u8 = 0x84;
    pub const VCOIN: u8 = 0x85;
    pub const CHG_SBUX: u8 = 0x99;
    pub const V_I_INT_EXT: u8 = 0xb0;
    pub const V_I_PARALLEL: u8 = 0xb4;
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pmic_maps_are_distinct() {
        let v = [
            slave::PM6150, slave::PM6150_SECONDARY, slave::PM6150L, slave::PM6150L_SECONDARY,
        ];
        for (i, a) in v.iter().enumerate() {
            for b in &v[i + 1..] {
                assert_ne!(a, b);
            }
        }
    }

    #[test]
    fn peripheral_blocks_are_page_aligned() {
        for a in [
            pm6150::PON, pm6150::VADC, pm6150::RTC_WRITE, pm6150::SMB5_CHGR, pm6150::QG,
            pm6150::VIBRATOR, pm6150l::WLED, pm6150l::LCDB, pm6150l::LEDS,
        ] {
            assert_eq!(a % 0x100, 0, "{a:#x}");
        }
    }

    #[test]
    fn vbat_channel_is_the_documented_one() {
        // mainline violet-sm6150.dts: channel@84 label "vbat_sns".
        assert_eq!(adc_channel::VBAT_SNS, 0x84);
    }
}
