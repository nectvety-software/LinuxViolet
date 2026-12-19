//! WCN3990 connectivity for violet: Wi-Fi, Bluetooth and FM radio.
//!
//! The WCN3990 is a discrete combo chip on the SNOC.  Facts this crate is
//! built on (all from the violet device trees and the stock firmware):
//!
//! * Wi-Fi register window `0x18800000` (8 MiB), CE interrupts GIC SPI
//!   414..425, WLAN MSA carve-out at `0x93300000`.
//! * Rails: pm6150 LDO9 (CX-MX), pm6150l LDO1 (1.8 V XO), LDO2 (1.3 V RFA),
//!   LDO10 (3.3 V CH0), plus the CNSS_WLAN_EN strap on TLMM GPIO 98.
//! * Firmware: `wlanmdsp.mbn` (Wi-Fi) and `bdwlan.bin` (board data) from the
//!   modem partition; Bluetooth runs on the QUP UART at `0xa8c000`.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::bus::{Delay, Gpio, Regulator};
use drv_core::qmi;
use drv_core::Result;
use drv_soc::board::{Rail, WCN3990_RAILS, WLAN_EN_GPIO};

pub mod bt;
pub mod ce;
pub mod fm;
pub mod wifi;

/// Bring the WCN3990 out of reset.
///
/// The rail order matters: the chip's boot ROM runs from XO and CX before the
/// RF rails are up, so the vendor order in the DT is the one used here.
pub struct Wcn3990Power<'a, P: Regulator, G: Gpio, D: Delay> {
    regulator: &'a mut P,
    gpio: &'a mut G,
    delay: D,
    powered: bool,
}

impl<'a, P: Regulator, G: Gpio, D: Delay> Wcn3990Power<'a, P, G, D> {
    pub fn new(regulator: &'a mut P, gpio: &'a mut G, delay: D) -> Self {
        Self { regulator, gpio, delay, powered: false }
    }

    pub fn is_powered(&self) -> bool {
        self.powered
    }

    /// Enable all four rails and assert the enable strap.
    pub fn power_on(&mut self) -> Result<()> {
        if self.powered {
            return Ok(());
        }
        for (rail, uv) in WCN3990_RAILS {
            self.regulator.set_voltage(rail.id(), uv)?;
            self.regulator.enable(rail.id())?;
        }
        self.gpio.set_direction(WLAN_EN_GPIO, drv_core::bus::Direction::Out)?;
        self.gpio.set(WLAN_EN_GPIO, true)?;
        // Let the chip's boot ROM and XO settle.
        self.delay.delay_ms(20);
        self.powered = true;
        Ok(())
    }

    /// Drop the enable strap and turn the rails off in reverse order.
    pub fn power_off(&mut self) -> Result<()> {
        if !self.powered {
            return Ok(());
        }
        self.gpio.set(WLAN_EN_GPIO, false)?;
        self.delay.delay_ms(10);
        for (rail, _) in WCN3990_RAILS.iter().rev() {
            self.regulator.disable(rail.id())?;
        }
        self.powered = false;
        Ok(())
    }

    /// Voltage of a WCN3990 rail, for diagnostics.
    pub fn rail_voltage(&mut self, rail: Rail) -> Result<u32> {
        self.regulator.voltage(rail.id())
    }
}

/// QMI service id of the WLAN firmware service (WLFW).
pub const WLFW_SERVICE: u8 = 0x45;

/// Build a WLFW QMI request around TLVs.
pub fn wlfw_request(message_id: u16, transaction: u16, tlvs: &[u8], out: &mut [u8]) -> Result<usize> {
    qmi::build_message(qmi::MessageType::Request, transaction, message_id, tlvs, out)
}

#[cfg(test)]
mod tests {
    use super::*;
    use drv_core::bus::Direction;
    use drv_core::Error;
    use std::collections::BTreeMap;

    #[derive(Default)]
    struct FakeRegulators {
        voltage: BTreeMap<u32, u32>,
        enabled: BTreeMap<u32, bool>,
        log: std::rc::Rc<std::cell::RefCell<std::vec::Vec<(Rail, bool)>>>,
    }
    impl Regulator for FakeRegulators {
        fn enable(&mut self, id: u32) -> Result<()> {
            self.enabled.insert(id, true);
            if let Some(r) = WCN3990_RAILS.iter().find(|(r, _)| r.id() == id) {
                self.log.borrow_mut().push((r.0, true));
            }
            Ok(())
        }
        fn disable(&mut self, id: u32) -> Result<()> {
            self.enabled.insert(id, false);
            if let Some(r) = WCN3990_RAILS.iter().find(|(r, _)| r.id() == id) {
                self.log.borrow_mut().push((r.0, false));
            }
            Ok(())
        }
        fn set_voltage(&mut self, id: u32, uv: u32) -> Result<()> {
            self.voltage.insert(id, uv);
            Ok(())
        }
        fn voltage(&mut self, id: u32) -> Result<u32> {
            self.voltage.get(&id).copied().ok_or(Error::NotReady)
        }
        fn is_enabled(&mut self, id: u32) -> Result<bool> {
            Ok(self.enabled.get(&id).copied().unwrap_or(false))
        }
    }

    #[derive(Default)]
    struct FakeGpio {
        levels: std::rc::Rc<std::cell::RefCell<BTreeMap<u16, bool>>>,
    }
    impl Gpio for FakeGpio {
        fn set_direction(&mut self, _pin: u16, _d: Direction) -> Result<()> {
            Ok(())
        }
        fn set(&mut self, pin: u16, high: bool) -> Result<()> {
            self.levels.borrow_mut().insert(pin, high);
            Ok(())
        }
        fn get(&mut self, pin: u16) -> Result<bool> {
            Ok(self.levels.borrow().get(&pin).copied().unwrap_or(false))
        }
    }

    #[derive(Default)]
    struct FakeDelay {
        ms: u32,
    }
    impl Delay for FakeDelay {
        fn delay_us(&mut self, _us: u32) {}
        fn delay_ms(&mut self, ms: u32) {
            self.ms += ms;
        }
    }

    #[test]
    fn power_sequence_enables_four_rails_then_strap() {
        let mut reg = FakeRegulators::default();
        let reg_log = reg.log.clone();
        let mut gpio = FakeGpio::default();
        let gpio_levels = gpio.levels.clone();
        let mut p = Wcn3990Power::new(&mut reg, &mut gpio, FakeDelay::default());
        assert!(!p.is_powered());
        p.power_on().unwrap();
        assert!(p.is_powered());
        let order: std::vec::Vec<Rail> = reg_log.borrow().iter().map(|(r, _)| *r).collect();
        assert_eq!(order, [Rail::PM6150L9, Rail::PM6150LL1, Rail::PM6150LL2, Rail::PM6150LL10]);
        assert_eq!(gpio_levels.borrow()[&WLAN_EN_GPIO], true);
        assert_eq!(p.rail_voltage(Rail::PM6150L9), Ok(640_000));
        // idempotent
        p.power_on().unwrap();
        assert_eq!(reg_log.borrow().len(), 4);
    }

    #[test]
    fn power_off_reverses_the_rails() {
        let mut reg = FakeRegulators::default();
        let reg_log = reg.log.clone();
        let mut gpio = FakeGpio::default();
        let gpio_levels = gpio.levels.clone();
        let mut p = Wcn3990Power::new(&mut reg, &mut gpio, FakeDelay::default());
        p.power_on().unwrap();
        p.power_off().unwrap();
        assert!(!p.is_powered());
        let order: std::vec::Vec<Rail> = reg_log.borrow().iter().map(|(r, _)| *r).collect();
        assert_eq!(
            order,
            [Rail::PM6150L9, Rail::PM6150LL1, Rail::PM6150LL2, Rail::PM6150LL10,
             Rail::PM6150LL10, Rail::PM6150LL2, Rail::PM6150LL1, Rail::PM6150L9]
        );
        assert_eq!(gpio_levels.borrow()[&WLAN_EN_GPIO], false);
        // second power-off is a no-op
        p.power_off().unwrap();
    }

    #[test]
    fn wlfw_request_is_a_qmi_message() {
        let mut tlvs = [0u8; 8];
        let n = qmi::encode_tlv(0x01, &[7, 0, 0, 0], &mut tlvs).unwrap();
        let mut out = [0u8; 32];
        let total = wlfw_request(0x0026, 3, &tlvs[..n], &mut out).unwrap();
        let hdr = qmi::MessageHeader::parse(&out[..total]).unwrap();
        assert_eq!(hdr.msg_type, qmi::MessageType::Request);
        assert_eq!(hdr.message_id, 0x0026);
        assert_eq!(hdr.transaction, 3);
        assert_eq!(qmi::find_tlv(hdr.payload(&out[..total]).unwrap(), 0x01), Some(&[7, 0, 0, 0][..]));
    }
}
