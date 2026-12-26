//! USB peripheral stack for violet.
//!
//! Violet OTA DTB (`/root/build/violet-ota/dtb.img`) enables the **primary**
//! DWC3 controller, not the secondary one:
//! * `ssusb@a600000` (`status = "okay"`), child `dwc3@a600000` (`snps,dwc3`)
//! * QUSB2 PHY `qusb_phy0` at `0x88e2000` (`qusb@88e2000`), QMP SS PHY `0x88e6000`
//! * Secondary `hsusb@a800000` has `status = "disabled"` (even though its child
//!   `dwc3@a800000` says `okay` — check ancestor status too!). Its PHY is
//!   `0x88e3000` and is unused on the USB-C port.
//! * VDD from PM6150 LDO4, 1.8 V from LDO11, 3.0 V from LDO17.
//!
//! The DWC3 register block, the USB descriptors and the gadget state machine
//! are all specification-defined; the QUSB2 PHY tuning values come from the
//! vendor DT and the PHY driver's documented sequence.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::{Error, Result};

/// DWC3 register offsets (Synopsys design, 4 KiB aligned).
pub mod regs {
    pub const GCTL: u32 = 0xc110;
    pub const GUSB2PHYCFG: u32 = 0xc200;
    pub const GUSB3PIPECTL: u32 = 0xc2c0;
    pub const DCFG: u32 = 0xc700;
    pub const DCTL: u32 = 0xc704;
    pub const DEVTEN: u32 = 0xc708;
    pub const DSTS: u32 = 0xc70c;
    pub const DGCMD: u32 = 0xc710;
    /// Modern per-event-buffer registers (DWC3 core.h, event buffer 0).
    pub const GEVNTADRLO: u32 = 0xc400;
    pub const GEVNTADRHI: u32 = 0xc404;
    pub const GEVNTSIZ: u32 = 0xc408;
    pub const GEVNTCOUNT: u32 = 0xc40c;
    /// Event buffer size register with interrupt mask bit 31.
    pub const GEVNTSIZ_INTMASK: u32 = 1 << 31;
    /// Legacy aliases kept for callers of older builds.
    pub const DGEVNTSIZ: u32 = 0xc718;
    pub const DGEVNTCOUNT: u32 = 0xc71c;
    /// Device endpoint registers: base + ep * 0x10.
    pub const DEP_BASE: u32 = 0xc800;
    pub const DEP_STRIDE: u32 = 0x10;
    pub const DEP_CMD: u32 = 0x0c;
    pub const DEP_CFG: u32 = 0x04;
    pub const DEP_STR: u32 = 0x00;
    /// Endpoint event entry status.
    pub const DEV_EVT_BASE: u32 = 0xcb00;
}

pub mod fields {
    use drv_core::Field;

    /// DCTL.RUN_STOP - 1 runs the controller.
    pub const RUN_STOP: Field = Field::new(0, 1);
    /// DCTL.CSFTRST - soft reset.
    pub const CSFT_RST: Field = Field::new(30, 1);
    /// DCFG.DevAddr
    pub const DEV_ADDR: Field = Field::new(3, 7);
    /// DCFG.DevSpd bits [2:0] per Synopsys DWC3 core.h: HS = 0, FS = 1, SS = 4.
    pub const DEV_SPD: Field = Field::new(0, 3);
    pub const DEV_SPD_HIGH: u32 = 0;
    pub const DEV_SPD_FULL: u32 = 1;
    /// GUSB2PHYCFG.SUSPHY
    pub const SUSPHY: Field = Field::new(6, 1);
    /// GUSB2PHYCFG.PHYSOFTRST
    pub const PHY_SOFTRST: Field = Field::new(31, 1);
    /// GUSB2PHYCFG.USBTRDTIM
    pub const USBTRDTIM: Field = Field::new(10, 4);
    /// DSTS.SUSPEND
    pub const SUSPEND: Field = Field::new(0, 1);
    /// DSTS.CONNECTSPD
    /// DSTS.CONNECTSPD bits [2:0] per DWC3 core.h (`DWC3_DSTS_CONNECTSPD = 7 << 0`).
    pub const CONNECT_SPD: Field = Field::new(0, 3);
    /// DEPCMD command field.
    pub const DEP_CMD: Field = Field::new(0, 4);
    /// DEPCMD parameter field.
    pub const DEP_PARAM: Field = Field::new(4, 16);
    /// DEPCMD interrupt-on-complete bit.
    pub const DEP_IOC: Field = Field::new(21, 1);
}

/// Device endpoint commands.
pub mod dep_cmd {
    pub const SET_EP_CONFIG: u32 = 1;
    pub const SET_TRANSFER_RESOURCE: u32 = 2;
    pub const START_TRANSFER: u32 = 6;
    pub const UPDATE_TRANSFER: u32 = 8;
    pub const END_TRANSFER: u32 = 10;
    pub const GET_EP_STATUS: u32 = 12;
}

/// QUSB2 PHY register offsets.
pub mod phy {
    pub const PLL_TEST: u32 = 0x04;
    pub const PLL_CTRL: u32 = 0x0c;
    pub const PORT_TUNE1: u32 = 0x80;
    pub const PORT_TUNE2: u32 = 0x84;
    pub const PORT_TUNE3: u32 = 0x88;
    pub const PORT_TUNE4: u32 = 0x8c;
    pub const PORT_TUNE5: u32 = 0x90;
    pub const PORT_TEST2: u32 = 0x9c;
    pub const INTR_CTRL: u32 = 0x14c;
    pub const IMP_CTRL1: u32 = 0x154;
    pub const IMP_CTRL2: u32 = 0x158;
    pub const CHG_DET_STAT: u32 = 0x170;

    /// PLL enable and lock bits.
    pub const PLL_ENABLE: u32 = 1 << 0;
    pub const PLL_LOCK: u32 = 1 << 4;
    /// Charger detect result nibble.
    pub const CHG_DET_MASK: u32 = 0x1e;
    pub const CHG_DET_SHIFT: u32 = 1;
}

/// QUSB2 tuning for a 19.2 MHz reference clock (the SM6150 XO divided).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Qusb2Tune {
    pub tune1: u32,
    pub tune2: u32,
    pub tune3: u32,
    pub tune4: u32,
    pub preemphasis: u32,
    pub bias_ctrl: u32,
}

impl Qusb2Tune {
    /// The high-speed settings used on this generation of Qualcomm PHYs.
    pub const VIOLET: Qusb2Tune = Qusb2Tune {
        tune1: 0x6b,
        tune2: 0x84,
        tune3: 0x0c,
        tune4: 0x62,
        preemphasis: 0x00,
        bias_ctrl: 0x53,
    };

    /// Apply the tuning through a register writer.
    pub fn apply(&self, mut write: impl FnMut(u32, u32) -> Result<()>) -> Result<()> {
        write(phy::PORT_TUNE1, self.tune1)?;
        write(phy::PORT_TUNE2, self.tune2)?;
        write(phy::PORT_TUNE3, self.tune3)?;
        write(phy::PORT_TUNE4, self.tune4)?;
        write(phy::PORT_TUNE5, self.preemphasis)?;
        write(phy::IMP_CTRL1, self.bias_ctrl)?;
        Ok(())
    }
}

/// USB device speed.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Speed {
    High,
    Full,
}

/// Gadget state per the USB 2.0 spec chapter 9.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GadgetState {
    /// Nothing on the bus.
    NotAttached,
    /// Cable plugged, no reset seen yet.
    Attached,
    /// Reset received, address 0.
    Default,
    /// SET_ADDRESS done.
    Address,
    /// SET_CONFIGURATION done: interfaces are live.
    Configured,
    /// Bus suspended.
    Suspended(GadgetPhase),
}

/// The state we suspended from.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GadgetPhase {
    Default,
    Address,
    Configured,
}

/// Control events from the UDC.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum UsbEvent {
    Connect,
    Reset,
    SetAddress(u8),
    SetConfiguration(u8),
    Suspend,
    Resume,
    Disconnect,
}

/// The gadget state machine.
#[derive(Debug, Clone, Copy)]
pub struct Gadget {
    state: GadgetState,
    address: u8,
    configuration: u8,
    speed: Speed,
}

impl Gadget {
    pub const fn new(speed: Speed) -> Self {
        Self { state: GadgetState::NotAttached, address: 0, configuration: 0, speed }
    }

    pub const fn state(&self) -> GadgetState {
        self.state
    }

    pub const fn address(&self) -> u8 {
        self.address
    }

    pub const fn configuration(&self) -> u8 {
        self.configuration
    }

    pub const fn speed(&self) -> Speed {
        self.speed
    }

    /// Feed one event; returns the new state.
    pub fn handle(&mut self, event: UsbEvent) -> Result<GadgetState> {
        use GadgetState::*;
        self.state = match (self.state, event) {
            (NotAttached, UsbEvent::Connect) => Attached,
            (_, UsbEvent::Disconnect) => {
                self.address = 0;
                self.configuration = 0;
                NotAttached
            }
            (Attached | Default | Address | Configured | Suspended(_), UsbEvent::Reset) => {
                self.address = 0;
                self.configuration = 0;
                Default
            }
            (Default, UsbEvent::SetAddress(a)) if a <= 127 => {
                self.address = a;
                Address
            }
            (Address, UsbEvent::SetConfiguration(c)) if c != 0 => {
                self.configuration = c;
                Configured
            }
            (Address, UsbEvent::SetConfiguration(0)) => Address, // deconfigure: no-op
            (Configured, UsbEvent::SetConfiguration(0)) => {
                self.configuration = 0;
                Address
            }
            (Configured, UsbEvent::Suspend) => Suspended(GadgetPhase::Configured),
            (Address, UsbEvent::Suspend) => Suspended(GadgetPhase::Address),
            (Default, UsbEvent::Suspend) => Suspended(GadgetPhase::Default),
            (Suspended(_), UsbEvent::Resume) => return Ok(self.resume()),
            (_, UsbEvent::SetAddress(128..)) => return Err(Error::InvalidArgument),
            _ => return Err(Error::Protocol),
        };
        Ok(self.state)
    }

    fn resume(&mut self) -> GadgetState {
        if let GadgetState::Suspended(phase) = self.state {
            self.state = match phase {
                GadgetPhase::Default => GadgetState::Default,
                GadgetPhase::Address => GadgetState::Address,
                GadgetPhase::Configured => GadgetState::Configured,
            };
        }
        self.state
    }

    pub fn is_configured(&self) -> bool {
        self.state == GadgetState::Configured
    }
}

/// USB descriptor types.
pub mod desc_type {
    pub const DEVICE: u8 = 1;
    pub const CONFIGURATION: u8 = 2;
    pub const STRING: u8 = 3;
    pub const INTERFACE: u8 = 4;
    pub const ENDPOINT: u8 = 5;
}

/// USB class codes used by violet's gadget.
pub mod class {
    pub const MISC: u8 = 0xef;
    pub const MTP: u8 = 6;
    pub const CDC_DATA: u8 = 0x0a;
}

/// Xiaomi's USB vendor id.
pub const VENDOR_ID: u16 = 0x2717;
/// Product id used by this gadget build.
pub const PRODUCT_ID: u16 = 0xff40;

/// Device descriptor (18 bytes, USB 2.0).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DeviceDescriptor {
    pub bcd_usb: u16,
    pub class: u8,
    pub sub_class: u8,
    pub protocol: u8,
    pub max_packet0: u8,
    pub vendor: u16,
    pub product: u16,
    pub bcd_device: u16,
    pub manufacturer: u8,
    pub product_string: u8,
    pub serial: u8,
    pub configurations: u8,
}

impl DeviceDescriptor {
    pub const VIOLET: DeviceDescriptor = DeviceDescriptor {
        bcd_usb: 0x0200,
        class: 0,
        sub_class: 0,
        protocol: 0,
        max_packet0: 64,
        vendor: VENDOR_ID,
        product: PRODUCT_ID,
        bcd_device: 0x0100,
        manufacturer: 1,
        product_string: 2,
        serial: 3,
        configurations: 1,
    };

    /// Encode into 18 bytes.
    pub fn encode(&self, out: &mut [u8; 18]) {
        out[0] = 18;
        out[1] = desc_type::DEVICE;
        out[2..4].copy_from_slice(&self.bcd_usb.to_le_bytes());
        out[4] = self.class;
        out[5] = self.sub_class;
        out[6] = self.protocol;
        out[7] = self.max_packet0;
        out[8..10].copy_from_slice(&self.vendor.to_le_bytes());
        out[10..12].copy_from_slice(&self.product.to_le_bytes());
        out[12..14].copy_from_slice(&self.bcd_device.to_le_bytes());
        out[14] = self.manufacturer;
        out[15] = self.product_string;
        out[16] = self.serial;
        out[17] = self.configurations;
    }
}

/// Endpoint descriptor (7 bytes).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct EndpointDescriptor {
    pub address: u8,
    pub attributes: u8,
    pub max_packet: u16,
    pub interval: u8,
}

/// Endpoint attributes.
pub mod ep_attr {
    pub const BULK: u8 = 2;
    pub const INTERRUPT: u8 = 3;
    pub const DIR_IN: u8 = 0x80;
}

impl EndpointDescriptor {
    pub fn encode(&self, out: &mut [u8; 7]) {
        out[0] = 7;
        out[1] = desc_type::ENDPOINT;
        out[2] = self.address;
        out[3] = self.attributes;
        out[4..6].copy_from_slice(&self.max_packet.to_le_bytes());
        out[6] = self.interval;
    }
}

/// DWC3 controller model.
#[derive(Debug, Clone, Copy)]
pub struct Dwc3 {
    running: bool,
    speed: Speed,
    address: u8,
}

impl Dwc3 {
    pub const fn new(speed: Speed) -> Self {
        Self { running: false, speed, address: 0 }
    }

    pub const fn is_running(&self) -> bool {
        self.running
    }

    /// Initial DCFG value for the chosen speed.
    pub fn dcfg(&self) -> u32 {
        let spd = match self.speed {
            Speed::High => fields::DEV_SPD_HIGH,
            Speed::Full => fields::DEV_SPD_FULL,
        };
        fields::DEV_SPD.set(0, spd)
    }

    /// Start the device controller (DCTL.RUN_STOP = 1).
    pub fn start(&mut self) -> Result<u32> {
        if self.running {
            return Err(Error::Busy);
        }
        self.running = true;
        Ok(fields::RUN_STOP.set(0, 1))
    }

    /// Stop it.
    pub fn stop(&mut self) -> u32 {
        self.running = false;
        0
    }

    /// Program the device address (DCFG.DevAddr).
    pub fn set_address(&mut self, addr: u8) -> Result<u32> {
        if addr > 127 {
            return Err(Error::InvalidArgument);
        }
        self.address = addr;
        Ok(fields::DEV_ADDR.set(self.dcfg(), addr as u32))
    }

    pub const fn address(&self) -> u8 {
        self.address
    }

    /// Endpoint command word.
    pub fn ep_command(cmd: u32, param: u32, ioc: bool) -> u32 {
        let mut v = fields::DEP_CMD.set(0, cmd);
        v = fields::DEP_PARAM.set(v, param);
        v = fields::DEP_IOC.set(v, ioc as u32);
        v
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn gadget_state_machine() {
        let mut g = Gadget::new(Speed::High);
        assert_eq!(g.state(), GadgetState::NotAttached);
        assert_eq!(g.handle(UsbEvent::Reset), Err(Error::Protocol));
        g.handle(UsbEvent::Connect).unwrap();
        assert_eq!(g.state(), GadgetState::Attached);
        g.handle(UsbEvent::Reset).unwrap();
        assert_eq!(g.state(), GadgetState::Default);
        g.handle(UsbEvent::SetAddress(12)).unwrap();
        assert_eq!(g.address(), 12);
        assert_eq!(g.state(), GadgetState::Address);
        g.handle(UsbEvent::SetConfiguration(1)).unwrap();
        assert!(g.is_configured());
        assert_eq!(g.configuration(), 1);
        g.handle(UsbEvent::Suspend).unwrap();
        assert_eq!(g.state(), GadgetState::Suspended(GadgetPhase::Configured));
        g.handle(UsbEvent::Resume).unwrap();
        assert_eq!(g.state(), GadgetState::Configured);
        g.handle(UsbEvent::Disconnect).unwrap();
        assert_eq!(g.state(), GadgetState::NotAttached);
        assert_eq!(g.address(), 0);
    }

    #[test]
    fn bad_events_are_rejected() {
        let mut g = Gadget::new(Speed::High);
        g.handle(UsbEvent::Connect).unwrap();
        assert_eq!(g.handle(UsbEvent::SetAddress(1)), Err(Error::Protocol));
        g.handle(UsbEvent::Reset).unwrap();
        assert_eq!(g.handle(UsbEvent::SetAddress(200)), Err(Error::InvalidArgument));
        g.handle(UsbEvent::SetAddress(3)).unwrap();
        assert_eq!(g.handle(UsbEvent::SetConfiguration(0)), Ok(GadgetState::Address));
        g.handle(UsbEvent::SetConfiguration(1)).unwrap();
        g.handle(UsbEvent::SetConfiguration(0)).unwrap();
        assert_eq!(g.state(), GadgetState::Address);
    }

    #[test]
    fn device_descriptor_encoding() {
        let d = DeviceDescriptor::VIOLET;
        let mut out = [0u8; 18];
        d.encode(&mut out);
        assert_eq!(out[0], 18);
        assert_eq!(out[1], desc_type::DEVICE);
        assert_eq!(u16::from_le_bytes([out[2], out[3]]), 0x0200);
        assert_eq!(u16::from_le_bytes([out[8], out[9]]), VENDOR_ID);
        assert_eq!(u16::from_le_bytes([out[10], out[11]]), PRODUCT_ID);
        assert_eq!(out[17], 1);
    }

    #[test]
    fn endpoint_descriptor_encoding() {
        let e = EndpointDescriptor {
            address: ep_attr::DIR_IN | 1,
            attributes: ep_attr::BULK,
            max_packet: 512,
            interval: 0,
        };
        let mut out = [0u8; 7];
        e.encode(&mut out);
        assert_eq!(out, [7, desc_type::ENDPOINT, 0x81, 2, 0x00, 0x02, 0]);
    }

    #[test]
    fn dwc3_start_and_address() {
        let mut d = Dwc3::new(Speed::High);
        assert!(!d.is_running());
        assert_eq!(d.dcfg() & 0x7, 0); // DCFG_SPEED: high speed = 0 (DWC3 core.h)
        assert_eq!(Dwc3::new(Speed::Full).dcfg() & 0x7, 1); // full speed = 1
        assert_eq!(fields::CONNECT_SPD.get(0x4), 4); // bits [2:0]
        assert_eq!(d.start(), Ok(1));
        assert_eq!(d.start(), Err(Error::Busy));
        assert_eq!(d.stop(), 0);
        assert!(!d.is_running());
        let cfg = d.set_address(42).unwrap();
        assert_eq!(fields::DEV_ADDR.get(cfg), 42);
        assert_eq!(d.address(), 42);
        assert_eq!(d.set_address(128), Err(Error::InvalidArgument));
    }

    #[test]
    fn endpoint_command_word() {
        let w = Dwc3::ep_command(dep_cmd::START_TRANSFER, 3, true);
        assert_eq!(fields::DEP_CMD.get(w), dep_cmd::START_TRANSFER);
        assert_eq!(fields::DEP_PARAM.get(w), 3);
        assert_eq!(fields::DEP_IOC.get(w), 1);
    }

    #[test]
    fn qusb2_tuning_writes_every_register() {
        let tune = Qusb2Tune::VIOLET;
        let mut written = std::vec::Vec::new();
        tune.apply(|reg, val| {
            written.push((reg, val));
            Ok(())
        })
        .unwrap();
        assert_eq!(written.len(), 6);
        assert_eq!(written[0], (phy::PORT_TUNE1, 0x6b));
        assert!(written.iter().any(|(r, _)| *r == phy::IMP_CTRL1));
        // a failing write aborts the sequence
        let mut count = 0;
        let r = tune.apply(|_, _| {
            count += 1;
            if count == 2 { Err(Error::Io) } else { Ok(()) }
        });
        assert_eq!(r, Err(Error::Io));
        assert_eq!(count, 2);
    }
}
