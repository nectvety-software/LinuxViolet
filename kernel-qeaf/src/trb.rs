//! Synopsys DWC3 Transfer Request Block (16 bytes, `drivers/usb/dwc3/core.h`).

pub mod ctrl {
    pub const HWO: u32 = 1 << 0;
    pub const LST: u32 = 1 << 1;
    pub const CHN: u32 = 1 << 2;
    pub const CSP: u32 = 1 << 3;
    pub const TRBCTL_NORMAL: u32 = 1 << 4;
    pub const TRBCTL_CONTROL_SETUP: u32 = 2 << 4;
    pub const TRBCTL_CONTROL_STATUS2: u32 = 3 << 4;
    pub const TRBCTL_CONTROL_STATUS3: u32 = 4 << 4;
    pub const TRBCTL_CONTROL_DATA: u32 = 5 << 4;
    pub const TRBCTL_LINK: u32 = 8 << 4;
    pub const ISP_IMI: u32 = 1 << 10;
    pub const IOC: u32 = 1 << 11;
}

pub mod status {
    pub const SUCCESS: u32 = 1;
    pub const BUFFER_OVERRUN: u32 = 2;
    pub const BUFFER_UNDERRUN: u32 = 3;
    pub const SETUP_PENDING: u32 = 4;
}

#[repr(C, packed)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Trb {
    pub bpl: u32,
    pub bph: u32,
    pub size: u32,
    pub ctrl: u32,
}

impl Trb {
    pub const ZERO: Self = Self { bpl: 0, bph: 0, size: 0, ctrl: 0 };

    pub const fn new(buffer_pa: u64, len: u32, trbctl: u32, ioc: bool, last: bool) -> Self {
        let mut ctrl = trbctl | ctrl::HWO | ctrl::ISP_IMI;
        if ioc { ctrl |= ctrl::IOC; }
        if last { ctrl |= ctrl::LST; }
        Self {
            bpl: buffer_pa as u32,
            bph: (buffer_pa >> 32) as u32,
            size: len & 0x00ff_ffff,
            ctrl,
        }
    }

    pub const fn buffer(&self) -> u64 {
        (self.bpl as u64) | ((self.bph as u64) << 32)
    }

    pub const fn len(&self) -> u32 {
        self.size & 0x00ff_ffff
    }

    /// Bulk TRB matching vendor `__dwc3_prepare_one_trb`: `TRBCTL_NORMAL | HWO`
    /// plus caller-supplied flags (`IOC`, `CSP`), never `LST` or `ISP_IMI`.
    pub const fn bulk(buffer_pa: u64, len: u32, extra_ctrl: u32) -> Self {
        Self {
            bpl: buffer_pa as u32,
            bph: (buffer_pa >> 32) as u32,
            size: len & 0x00ff_ffff,
            ctrl: ctrl::TRBCTL_NORMAL | extra_ctrl | ctrl::HWO,
        }
    }

    /// Event TRB status field (bits [31:28] of `size`, vendor `DWC3_TRB_SIZE_TRBSTS`).
    pub const fn event_status(&self) -> u32 {
        (self.size >> 28) & 0x0f
    }

    pub const fn is_hw_owned(&self) -> bool {
        (self.ctrl & ctrl::HWO) != 0
    }

    pub const fn is_last(&self) -> bool {
        (self.ctrl & ctrl::LST) != 0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn trb_encoding_and_event_decoding() {
        let t = Trb::new(0x9c00_1000, 64, ctrl::TRBCTL_NORMAL, true, true);
        assert_eq!(core::mem::size_of::<Trb>(), 16);
        assert_eq!(t.buffer(), 0x9c00_1000);
        assert_eq!(t.len(), 64);
        assert!(t.is_hw_owned());
        assert!(t.is_last());
        assert_eq!(t.ctrl & ctrl::IOC, ctrl::IOC);
        let mut ev = Trb::ZERO;
        ev.size = (status::SUCCESS << 28) | 13;
        assert_eq!(ev.event_status(), status::SUCCESS);
        assert_eq!(ev.len(), 13);
    }
}
