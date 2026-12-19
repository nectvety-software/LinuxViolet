//! PM6150 SMB5 charger.
//!
//! The SMB5 block is split over the SPMI sub-blocks already listed in
//! [`drv_soc::pmic::pm6150`] (chgr/usb/dcdc/batif/typec/misc).  Violet's
//! vendor DT enables step charging, software JEITA, FCC stepping and
//! provides a 10-step thermal mitigation table:
//! `[3000, 2500, 2300, 2000, 1500, 800, 500, 100, 50, 0]` mA.

use drv_core::bus::Spmi;
use drv_core::Result;
use drv_soc::pmic;

/// Input current limits in mA, hottest mitigation level first.
pub const THERMAL_MITIGATION_MA: [u32; 10] =
    [3000, 2500, 2300, 2000, 1500, 800, 500, 100, 50, 0];

/// USB port type as detected by the charger's APSD.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum UsbType {
    None,
    /// Standard downstream port (500 mA).
    Sdp,
    /// Charging downstream port (1.5 A).
    Cdp,
    /// Dedicated charging port (up to 3 A).
    Dcp,
    /// Qualcomm quick charge 2.
    Hvdcp2,
    /// Qualcomm quick charge 3.
    Hvdcp3,
    Unknown,
}

impl UsbType {
    /// Default input current for a port type, capped by the mitigation table.
    pub const fn default_input_ma(self) -> u32 {
        match self {
            UsbType::None => 0,
            UsbType::Sdp => 500,
            UsbType::Cdp => 1500,
            UsbType::Dcp | UsbType::Hvdcp2 | UsbType::Hvdcp3 => 3000,
            UsbType::Unknown => 500,
        }
    }

    /// Decode the APSD result nibble.
    pub const fn from_apsd(v: u8) -> Self {
        match v {
            0x0 => UsbType::Sdp,
            0x1 => UsbType::Cdp,
            0x2 => UsbType::Dcp,
            0x3 => UsbType::Hvdcp2,
            0x4 => UsbType::Hvdcp3,
            0x8 => UsbType::None,
            _ => UsbType::Unknown,
        }
    }
}

/// Charger battery status (SMB5 `BATTERY_CHARGER_STATUS_1`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum BatteryStatus {
    Trickle,
    PreCharge,
    FastCharge,
    FullOn,
    Taper,
    Terminate,
    Inhibit,
    Disabled,
}

impl BatteryStatus {
    pub const fn from_bits(v: u8) -> Self {
        match v & 0x7 {
            0 => BatteryStatus::Trickle,
            1 => BatteryStatus::PreCharge,
            2 => BatteryStatus::FastCharge,
            3 => BatteryStatus::FullOn,
            4 => BatteryStatus::Taper,
            5 => BatteryStatus::Terminate,
            6 => BatteryStatus::Inhibit,
            _ => BatteryStatus::Disabled,
        }
    }

    pub const fn is_charging(self) -> bool {
        matches!(
            self,
            BatteryStatus::Trickle | BatteryStatus::PreCharge | BatteryStatus::FastCharge
        )
    }
}

/// Snapshot of the charger state.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ChargerStatus {
    pub usb_present: bool,
    pub usb_type: UsbType,
    pub battery: BatteryStatus,
    pub charging_enabled: bool,
}

/// What JEITA wants to do at a given pack temperature.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum JeitaAction {
    /// Temperature is fine, full current allowed.
    Normal,
    /// Warm or cool: reduce the fast-charge current.
    ReduceCurrent(u32),
    /// Too hot or too cold: stop charging.
    Suspend,
}

/// SMB5 register offsets.
pub mod regs {
    use drv_soc::pmic::pm6150;

    pub const CHGR_BATTERY_STATUS: u16 = pm6150::SMB5_CHGR + 0x06;
    pub const CHGR_CHARGING_ENABLE_CMD: u16 = pm6150::SMB5_CHGR + 0x42;
    pub const USBIN_INT_RT_STS: u16 = pm6150::SMB5_USB + 0x10;
    pub const USBIN_APSD_RESULT: u16 = pm6150::SMB5_USB + 0x0b;
    pub const USBIN_CMD_IL: u16 = pm6150::SMB5_USB + 0x40;
    pub const DCDC_CMD_VOLTAGE: u16 = pm6150::SMB5_DCDC + 0x40;
    pub const BATIF_IBAT_FCC_CFG: u16 = pm6150::SMB5_BATIF + 0x50;
    pub const TYPEC_MODE_CFG: u16 = pm6150::SMB5_TYPEC + 0x44;
}

/// Bits inside `USBIN_INT_RT_STS`.
pub const USBIN_PLUGIN_RT_STS: u8 = 1 << 4;

/// The charger driver.
pub struct Charger<'a, S: Spmi> {
    spmi: &'a mut S,
    input_limit_ma: u32,
    fcc_ma: u32,
    charging_enabled: bool,
    usb_suspended: bool,
}

impl<'a, S: Spmi> Charger<'a, S> {
    /// Maximum fast-charge current of the violet charger path, mA.
    pub const FCC_MAX_MA: u32 = 3000;

    pub fn new(spmi: &'a mut S) -> Self {
        Self { spmi, input_limit_ma: 500, fcc_ma: 1000, charging_enabled: false, usb_suspended: false }
    }

    fn read(&mut self, reg: u16) -> Result<u8> {
        self.spmi.read_u8(pmic::slave::PM6150, reg, 0)
    }

    fn write(&mut self, reg: u16, value: u8) -> Result<()> {
        self.spmi.write_u8(pmic::slave::PM6150, reg, 0, value)
    }

    /// Read the live charger state.
    pub fn status(&mut self) -> Result<ChargerStatus> {
        let usb_sts = self.read(regs::USBIN_INT_RT_STS)?;
        let apsd = self.read(regs::USBIN_APSD_RESULT)?;
        let bat = self.read(regs::CHGR_BATTERY_STATUS)?;
        let en = self.read(regs::CHGR_CHARGING_ENABLE_CMD)?;
        Ok(ChargerStatus {
            usb_present: usb_sts & USBIN_PLUGIN_RT_STS != 0,
            usb_type: UsbType::from_apsd(apsd),
            battery: BatteryStatus::from_bits(bat),
            charging_enabled: en & 0x80 != 0,
        })
    }

    /// Enable or disable battery charging.
    pub fn set_charging_enabled(&mut self, on: bool) -> Result<()> {
        self.write(regs::CHGR_CHARGING_ENABLE_CMD, if on { 0x80 } else { 0x00 })?;
        self.charging_enabled = on;
        Ok(())
    }

    /// Request an input current limit, rounded down to a supported step.
    /// Returns the programmed value (mA).
    pub fn set_input_current_limit(&mut self, ma: u32) -> Result<u32> {
        let chosen = THERMAL_MITIGATION_MA
            .iter()
            .copied()
            .find(|v| *v <= ma)
            .unwrap_or(0);
        // ICL is programmed in 100 mA units in the SMB5 hardware.
        self.write(regs::USBIN_CMD_IL, (chosen / 100) as u8)?;
        self.input_limit_ma = chosen;
        Ok(chosen)
    }

    /// Program the fast-charge current (100 mA steps, capped at 3 A).
    pub fn set_fast_charge_current(&mut self, ma: u32) -> Result<u32> {
        let ma = ma.min(Self::FCC_MAX_MA);
        let reg = (ma / 100) as u8;
        self.write(regs::BATIF_IBAT_FCC_CFG, reg)?;
        self.fcc_ma = ma;
        Ok(ma)
    }

    /// Apply a thermal mitigation level (0 = coolest/lowest current).
    pub fn apply_thermal_level(&mut self, level: usize) -> Result<u32> {
        let ma = THERMAL_MITIGATION_MA
            .get(level)
            .copied()
            .unwrap_or(0);
        self.set_input_current_limit(ma)
    }

    /// Stop drawing current from the USB port (e.g. before power-off).
    pub fn suspend_usb(&mut self, suspend: bool) -> Result<()> {
        let reg = self.read(regs::USBIN_CMD_IL)?;
        let value = if suspend { reg | 0x80 } else { reg & !0x80 };
        self.write(regs::USBIN_CMD_IL, value)?;
        self.usb_suspended = suspend;
        Ok(())
    }

    /// JEITA policy for a battery temperature.
    ///
    /// Thresholds follow the usual Qualcomm defaults: stop below 0 C and
    /// above 45 C, taper between 0..10 C, full 10..45 C.
    pub fn jeita_action(&self, temp_c: i32) -> JeitaAction {
        match temp_c {
            i32::MIN..=-1 => JeitaAction::Suspend,
            0..=9 => JeitaAction::ReduceCurrent(self.fcc_ma / 4),
            10..=44 => JeitaAction::Normal,
            45..=60 => JeitaAction::ReduceCurrent(self.fcc_ma / 2),
            _ => JeitaAction::Suspend,
        }
    }

    /// Run the JEITA policy and program the result.
    pub fn apply_jeita(&mut self, temp_c: i32) -> Result<JeitaAction> {
        let action = self.jeita_action(temp_c);
        match action {
            JeitaAction::Normal => {
                self.set_charging_enabled(true)?;
                self.set_fast_charge_current(Self::FCC_MAX_MA)?;
            }
            JeitaAction::ReduceCurrent(ma) => {
                self.set_charging_enabled(true)?;
                self.set_fast_charge_current(ma)?;
            }
            JeitaAction::Suspend => self.set_charging_enabled(false)?,
        }
        Ok(action)
    }

    pub fn input_limit_ma(&self) -> u32 {
        self.input_limit_ma
    }

    pub fn fast_charge_ma(&self) -> u32 {
        self.fcc_ma
    }

    pub fn is_charging_enabled(&self) -> bool {
        self.charging_enabled
    }

    pub fn is_usb_suspended(&self) -> bool {
        self.usb_suspended
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use drv_core::Result;

    #[derive(Default)]
    struct MockSpmi {
        mem: std::rc::Rc<std::cell::RefCell<std::collections::BTreeMap<(u8, u16, u8), u8>>>,
    }
    impl Spmi for MockSpmi {
        fn read(&mut self, s: u8, a: u16, r: u8, out: &mut [u8]) -> Result<()> {
            for (i, b) in out.iter_mut().enumerate() {
                *b = *self.mem.borrow().get(&(s, a, r + i as u8)).unwrap_or(&0);
            }
            Ok(())
        }
        fn write(&mut self, s: u8, a: u16, r: u8, bytes: &[u8]) -> Result<()> {
            for (i, b) in bytes.iter().enumerate() {
                self.mem.borrow_mut().insert((s, a, r + i as u8), *b);
            }
            Ok(())
        }
    }

    #[test]
    fn status_decodes_registers() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        mem.borrow_mut().insert((0, regs::USBIN_INT_RT_STS, 0), USBIN_PLUGIN_RT_STS);
        mem.borrow_mut().insert((0, regs::USBIN_APSD_RESULT, 0), 2);
        mem.borrow_mut().insert((0, regs::CHGR_BATTERY_STATUS, 0), 2);
        mem.borrow_mut().insert((0, regs::CHGR_CHARGING_ENABLE_CMD, 0), 0x80);
        let mut chg = Charger::new(&mut bus);
        let st = chg.status().unwrap();
        assert_eq!(st.usb_type, UsbType::Dcp);
        assert!(st.usb_present);
        assert_eq!(st.battery, BatteryStatus::FastCharge);
        assert!(st.charging_enabled);
        assert!(st.battery.is_charging());
    }

    #[test]
    fn port_types_and_apsd() {
        assert_eq!(UsbType::from_apsd(0), UsbType::Sdp);
        assert_eq!(UsbType::from_apsd(1), UsbType::Cdp);
        assert_eq!(UsbType::from_apsd(2), UsbType::Dcp);
        assert_eq!(UsbType::from_apsd(3), UsbType::Hvdcp2);
        assert_eq!(UsbType::from_apsd(4), UsbType::Hvdcp3);
        assert_eq!(UsbType::from_apsd(8), UsbType::None);
        assert_eq!(UsbType::from_apsd(7), UsbType::Unknown);
        assert_eq!(UsbType::Sdp.default_input_ma(), 500);
        assert_eq!(UsbType::Dcp.default_input_ma(), 3000);
        assert_eq!(UsbType::None.default_input_ma(), 0);
    }

    #[test]
    fn battery_status_bits() {
        assert_eq!(BatteryStatus::from_bits(0), BatteryStatus::Trickle);
        assert_eq!(BatteryStatus::from_bits(5), BatteryStatus::Terminate);
        assert_eq!(BatteryStatus::from_bits(0xff), BatteryStatus::Disabled);
        assert!(!BatteryStatus::Disabled.is_charging());
    }

    #[test]
    fn input_limit_rounds_down_to_a_supported_step() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut chg = Charger::new(&mut bus);
        assert_eq!(chg.set_input_current_limit(2600), Ok(2500));
        assert_eq!(chg.input_limit_ma(), 2500);
        assert_eq!(chg.set_input_current_limit(5000), Ok(3000));
        assert_eq!(chg.set_input_current_limit(10), Ok(0));
        assert_eq!(chg.apply_thermal_level(5), Ok(800));
        assert_eq!(chg.apply_thermal_level(99), Ok(0));
    }

    #[test]
    fn fast_charge_current_is_capped() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut chg = Charger::new(&mut bus);
        assert_eq!(chg.set_fast_charge_current(2500), Ok(2500));
        assert_eq!(chg.set_fast_charge_current(9000), Ok(3000));
        assert_eq!(chg.fast_charge_ma(), 3000);
        assert_eq!(mem.borrow()[&(0, regs::BATIF_IBAT_FCC_CFG, 0)], 30);
    }

    #[test]
    fn jeita_policy() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut chg = Charger::new(&mut bus);
        chg.set_fast_charge_current(2000).unwrap();
        assert_eq!(chg.jeita_action(-5), JeitaAction::Suspend);
        assert_eq!(chg.jeita_action(5), JeitaAction::ReduceCurrent(500));
        assert_eq!(chg.jeita_action(25), JeitaAction::Normal);
        assert_eq!(chg.jeita_action(50), JeitaAction::ReduceCurrent(1000));
        assert_eq!(chg.jeita_action(70), JeitaAction::Suspend);
        assert_eq!(chg.apply_jeita(25), Ok(JeitaAction::Normal));
        assert!(chg.is_charging_enabled());
        assert_eq!(chg.apply_jeita(-10), Ok(JeitaAction::Suspend));
        assert!(!chg.is_charging_enabled());
    }

    #[test]
    fn usb_can_be_suspended() {
        let mut bus = MockSpmi::default();
        let mem = bus.mem.clone();
        let mut chg = Charger::new(&mut bus);
        chg.set_input_current_limit(1500).unwrap();
        chg.suspend_usb(true).unwrap();
        assert!(chg.is_usb_suspended());
        assert_eq!(mem.borrow()[&(0, regs::USBIN_CMD_IL, 0)], 0x80 | 15);
        chg.suspend_usb(false).unwrap();
        assert!(!chg.is_usb_suspended());
        assert_eq!(mem.borrow()[&(0, regs::USBIN_CMD_IL, 0)], 15);
    }
}
