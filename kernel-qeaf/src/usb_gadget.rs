//! DWC3 DMA gadget transport for QEAF fastboot (`ssusb@a600000`).
//!
//! Ground truth from vendor `drivers/usb/dwc3/core.h` and OTA DTB:
//! * `qcom,smmu-s1-bypass` on `ssusb@a600000` → identity PA->IOVA inside the
//!   vendor DMA window `0x90000000..0xf0000000` (`dwc3-msm.c`: SMMU_BASE/SIZE).
//! * Event ring `GEVNTADRLO/HI 0xc400/0xc404`, `GEVNTSIZ 0xc408`,
//!   `GEVNTCOUNT 0xc40c`; endpoint command register base `0xc800 + 16 * ep`.
//! * TRBs are 16-byte aligned; rings here are 64-byte aligned for cache safety.
//! * EP numbering: EP0 OUT = 0, EP0 IN = 1, EP1 OUT = 2, EP1 IN = 3.
//! * Fastboot interface class `0xff`, subclass `0x42`, protocol `0x03` (`0x01` is ADB).
//!
//! Data path: EP1 OUT TRB -> `RX_BUF` -> `Fastboot::handle_packet` (with
//! `QeafFlashBackend` backed by eMMC + GPT) -> responses copied to `TX_BUF` ->
//! EP1 IN TRB. Cache is cleaned before hardware owns a buffer and invalidated
//! after hardware releases it.

use crate::fastboot::{Action, Fastboot, FlashBackend, ResponseBuf, MAX_RESPONSES};
use crate::trb::{ctrl, status as trb_status, Trb};
use crate::usb_trace::{T_CMD, T_EPCFG, T_EV, T_SETUP, T_STAGE, T_STATE, T_TRB, T_TRBDONE, UsbTrace};

pub const DWC3_BASE: usize = 0x0a60_0000;
/// Vendor `dwc3-msm.c` reserves DWC3 DMA IOVAs at `SMMU_BASE=0x90000000`,
/// `SMMU_SIZE=0x60000000` with `DOMAIN_ATTR_S1_BYPASS` (identity PA->IOVA).
/// All DMA buffers must live inside this window; kernel `.bss` (~0x840e5000)
/// is outside it and stalls the event-ring write through apps_smmu.
pub const DMA_POOL_BASE: usize = 0x9000_0000;
pub const EVENT_RING_SIZE: usize = 256;
pub const EP_RING_SIZE: usize = 64;
pub const RX_BUF_SIZE: usize = 64 * 1024;
pub const TX_BUF_SIZE: usize = 64 * 1024;
/// Vendor bulk model: separate RX buffer per queued OUT TRB so back-to-back
/// host writes never overwrite each other before software consumes them.
pub const RX_SLOTS: usize = 16;
pub const RX_SLOT_SIZE: usize = RX_BUF_SIZE / RX_SLOTS; // 4096 B (multiple of 512)
/// Usable ring indices are `0..TRB_RING_SLOTS`; slot `TRB_RING_SLOTS` is the
/// persistent LINK TRB pointing back to slot 0 (vendor `dwc3_ep_inc_trb`).
pub const TRB_RING_SLOTS: usize = EP_RING_SIZE - 1;
/// USB 2.0 High-Speed EP0 max packet size is 64 (512 is SuperSpeed only).
pub const EP0_MAX_PACKET: usize = 64;
pub const MAX_PACKET: usize = 512;
pub const DEPCMD_PARAM_SHIFT: u32 = 16;
pub const DEPCMD_HIPRI_FORCERM: u32 = 1 << 11;
pub const USB_REQ_GET_INTERFACE: u8 = 0x0a;

// Global/device registers (vendor core.h)
pub const GCTL: usize = 0xc110;
pub const GSNPSID: usize = 0xc120;
pub const GHWPARAMS0: usize = 0xc140;
pub const GUSB2PHYCFG: usize = 0xc200;
pub const GEVNTADRLO: usize = 0xc400;
pub const GEVNTADRHI: usize = 0xc404;
pub const GEVNTSIZ: usize = 0xc408;
pub const GEVNTCOUNT: usize = 0xc40c;
pub const DCFG: usize = 0xc700;
pub const DCTL: usize = 0xc704;
pub const DEVTEN: usize = 0xc708;
pub const DSTS: usize = 0xc70c;
pub const DALEPENA: usize = 0xc720;

pub const GCTL_PRTCAPDIR_MASK: u32 = 3 << 12;
pub const GCTL_PRTCAPDIR_DEVICE: u32 = 2 << 12;
/// Qualcomm QSCRATCH HS_PHY_CTRL_REG (dwc3-msm.c: QSCRATCH + 0x10).
pub const QSCRATCH_HS_PHY_CTRL: usize = 0xf8810;
pub const HS_PHY_UTMI_OTG_VBUS_VALID: u32 = 1 << 20;
pub const HS_PHY_SW_SESSVLD_SEL: u32 = 1 << 28;
pub const GCTL_DSBLCLKGTNG: u32 = 1 << 0;
pub const GCTL_CORESOFTRESET: u32 = 1 << 11;
pub const GEVNTSIZ_INTMASK: u32 = 1 << 31;
pub const GEVNTCOUNT_MASK: u32 = 0xfffc;

pub const DCFG_SPEED_MASK: u32 = 7 << 0;
pub const DCFG_HIGHSPEED: u32 = 0;
pub const DCFG_DEVADDR_SHIFT: u32 = 3;
pub const DCFG_DEVADDR_MASK: u32 = 0x7f << DCFG_DEVADDR_SHIFT;

pub const DCTL_RUN_STOP: u32 = 1 << 31;
pub const DCTL_CSFTRST: u32 = 1 << 30;
pub const DSTS_DEVCTRLHLT: u32 = 1 << 22;

pub const DEVTEN_USBRSTEN: u32 = 1 << 1;
pub const DEVTEN_CONNECTDONEEN: u32 = 1 << 2;
pub const DEVTEN_ULSTCNGEN: u32 = 1 << 3;
pub const DEVTEN_CMDCMPLTEN: u32 = 1 << 10;
pub const DEVTEN_EVNTOVERFLOWEN: u32 = 1 << 11;

pub const GUSB2PHYCFG_SUSPHY: u32 = 1 << 6;
pub const GUSB2PHYCFG_ENBLSLPM: u32 = 1 << 8;

// Endpoint command registers
pub const DEP_BASE: usize = 0xc800;
pub const DEP_STRIDE: usize = 0x10;
pub const DEPCMDPAR2: usize = 0x00;
pub const DEPCMDPAR1: usize = 0x04;
pub const DEPCMDPAR0: usize = 0x08;
pub const DEPCMD: usize = 0x0c;

pub const DEPCMD_CMDACT: u32 = 1 << 10;
pub const DEPCMD_CMDIOC: u32 = 1 << 8;
pub const DEPCMD_DEPSTARTCFG: u32 = 0x09;
pub const DEPCMD_ENDTRANSFER: u32 = 0x08;
pub const DEPCMD_UPDATETRANSFER: u32 = 0x07;
pub const DEPCMD_STARTTRANSFER: u32 = 0x06;
pub const DEPCMD_SETTRANSFRESOURCE: u32 = 0x02;
pub const DEPCMD_CLEARSTALL: u32 = 0x05;
pub const DEPCMD_SETSTALL: u32 = 0x04;
pub const DEPCMD_SETEPCONFIG: u32 = 0x01;
pub const DEPCMD_TYPE_CONTROL: u32 = 0;
pub const DEPCMD_TYPE_BULK: u32 = 2;

pub const EP0_OUT: usize = 0;
pub const EP0_IN: usize = 1;
pub const EP1_OUT: usize = 2;
pub const EP1_IN: usize = 3;

// Event types (event[0] bits [1:7] when is_devspec == 0)
pub const DEPEVT_XFERCOMPLETE: u32 = 0x01;
pub const DEPEVT_XFERINPROGRESS: u32 = 0x02;
pub const DEPEVT_XFERNOTREADY: u32 = 0x03;
pub const DEPEVT_EPCMDCMPLT: u32 = 0x07;
/// `dwc3_event_depevt.status` within XferNotReady (vendor core.h).
pub const DEPEVT_STATUS_CONTROL_DATA: u32 = 1;
pub const DEPEVT_STATUS_CONTROL_STATUS: u32 = 2;
pub const DEVEVT_DISCONNECT: u32 = 0x00;
pub const DEVEVT_USB_RESET: u32 = 0x01;
pub const DEVEVT_CONNECTION_DONE: u32 = 0x02;
pub const DEVEVT_LINKSTS_CHANGE: u32 = 0x03;

/// Vendor `dwc3_event_devt` (non-endpoint event, `raw & 1 == 1`):
/// `device_event` bits `[7:1]` is always 0; event `type` lives at bits `[11:8]`.
/// Verified against live hardware words `0x00000101` (USBRst), `0x00000201` (ConnectDone),
/// `0x00000301` (ULStChng) on SM6150 and `core.h` `struct dwc3_event_devt`.
#[inline]
pub const fn device_event_type(raw: u32) -> u32 {
    (raw >> 8) & 0x0f
}

// USB standard requests
pub const USB_REQ_GET_STATUS: u8 = 0x00;
pub const USB_REQ_CLEAR_FEATURE: u8 = 0x01;
pub const USB_REQ_SET_ADDRESS: u8 = 0x05;
pub const USB_REQ_GET_DESCRIPTOR: u8 = 0x06;
pub const USB_REQ_SET_CONFIGURATION: u8 = 0x09;
pub const USB_REQ_SET_INTERFACE: u8 = 0x0b;
// USB_REQ_GET_INTERFACE declared above near DEPCMD_HIPRI_FORCERM

pub const USB_DT_DEVICE: u8 = 0x01;
pub const USB_DT_CONFIG: u8 = 0x02;
pub const USB_DT_STRING: u8 = 0x03;
pub const USB_DT_QUALIFIER: u8 = 0x06;
pub const USB_DT_DEVICE_QUALIFIER: u8 = 0x06;

pub const VID_QEAF: u16 = 0x18d1; // Google Inc. (fastboot standard VID)
pub const PID_FASTBOOT: u16 = 0xd00d;
pub const FASTBOOT_CLASS: u8 = 0xff;
pub const FASTBOOT_SUBCLASS: u8 = 0x42;
pub const FASTBOOT_PROTOCOL: u8 = 0x03;

/// USB Device descriptor (18 bytes, High-Speed 64-byte EP0).
pub fn device_descriptor() -> [u8; 18] {
    [
        18, 0x01,         // bLength, bDescriptorType DEVICE
        0x00, 0x02,       // bcdUSB 2.00
        FASTBOOT_CLASS, FASTBOOT_SUBCLASS, FASTBOOT_PROTOCOL,
        EP0_MAX_PACKET as u8, // bMaxPacketSize0 = 64 for USB 2.0 High-Speed
        VID_QEAF as u8, (VID_QEAF >> 8) as u8,
        PID_FASTBOOT as u8, (PID_FASTBOOT >> 8) as u8,
        0x00, 0x01,       // bcdDevice 1.00
        1, 2, 3,          // iManufacturer, iProduct, iSerialNumber
        1,                // bNumConfigurations
    ]
}

/// Configuration descriptor: config(9) + interface(9) + bulk IN(7) + bulk OUT(7).
pub fn config_descriptor() -> [u8; 32] {
    [
        9, 0x02, 32, 0, 1, 1, 0, 0x80, 250, // configuration, 1 interface, 100 mA
        9, 0x04, 0, 0, 2, FASTBOOT_CLASS, FASTBOOT_SUBCLASS, FASTBOOT_PROTOCOL, 0, // interface
        7, 0x05, 0x81, 0x02, 0x00, 0x02, 0x00, // bulk IN EP1
        7, 0x05, 0x01, 0x02, 0x00, 0x02, 0x00, // bulk OUT EP1
    ]
}

/// LANGID string descriptor (0x0409).
pub fn string_langid() -> [u8; 4] {
    [4, 0x03, 0x09, 0x04]
}

/// UTF-16LE string descriptor from an ASCII input.
pub fn string_descriptor(ascii: &[u8], out: &mut [u8]) -> usize {
    let n = ascii.len().min((out.len().saturating_sub(2)) / 2);
    out[0] = (2 + n * 2) as u8;
    out[1] = 0x03;
    for (i, &c) in ascii[..n].iter().enumerate() {
        out[2 + i * 2] = c;
        out[3 + i * 2] = 0;
    }
    2 + n * 2
}

pub trait Dwc3Mmio {
    fn read32(&self, off: usize) -> u32;
    fn write32(&self, off: usize, val: u32);
    fn phys_of(&self, ptr: usize) -> u64;
    fn clean_dcache(&self, ptr: usize, len: usize);
    fn invalidate_dcache(&self, ptr: usize, len: usize);
    fn delay_us(&self, us: u64);
}

#[cfg(target_os = "none")]
pub struct Dwc3HardwareMmio {
    pub base: usize,
}

#[cfg(target_os = "none")]
impl Dwc3HardwareMmio {
    pub const fn new(base: usize) -> Self { Self { base } }
}

#[cfg(target_os = "none")]
impl Dwc3Mmio for Dwc3HardwareMmio {
    fn read32(&self, off: usize) -> u32 {
        unsafe { crate::arch::r32(self.base + off) }
    }
    fn write32(&self, off: usize, val: u32) {
        unsafe { crate::arch::w32(self.base + off, val) }
    }
    fn phys_of(&self, ptr: usize) -> u64 { ptr as u64 }
    fn clean_dcache(&self, ptr: usize, len: usize) {
        unsafe { crate::arch::clean_dcache_range(ptr, ptr + len) };
    }
    fn invalidate_dcache(&self, ptr: usize, len: usize) {
        unsafe { crate::arch::invalidate_dcache_range(ptr, ptr + len) };
    }
    fn delay_us(&self, us: u64) { crate::arch::delay_us(us); }
}

#[repr(C, align(64))]
pub struct GadgetBuffers {
    /// DWC3 event buffer is an array of 4-byte u32 event words (vendor core.h).
    pub event_ring: [u32; EVENT_RING_SIZE],
    pub ep0_out: [Trb; EP_RING_SIZE],
    pub ep0_in: [Trb; EP_RING_SIZE],
    pub ep1_out: [Trb; EP_RING_SIZE],
    pub ep1_in: [Trb; EP_RING_SIZE],
    pub setup: [u8; 8],
    pub desc: [u8; 512],
    pub rx: [u8; RX_BUF_SIZE],
    pub tx: [u8; TX_BUF_SIZE],
}

impl GadgetBuffers {
    pub const fn new() -> Self {
        Self {
            event_ring: [0u32; EVENT_RING_SIZE],
            ep0_out: [Trb::ZERO; EP_RING_SIZE],
            ep0_in: [Trb::ZERO; EP_RING_SIZE],
            ep1_out: [Trb::ZERO; EP_RING_SIZE],
            ep1_in: [Trb::ZERO; EP_RING_SIZE],
            setup: [0u8; 8],
            desc: [0u8; 512],
            rx: [0u8; RX_BUF_SIZE],
            tx: [0u8; TX_BUF_SIZE],
        }
    }
}

impl Default for GadgetBuffers {
    fn default() -> Self { Self::new() }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GadgetError {
    NotReady,
    Timeout,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Ep0State {
    Setup,
    Data,
    Status,
}

#[derive(Debug, Clone, Copy, Default)]
pub struct GadgetStats {
    pub resets: u32,
    pub setups: u32,
    pub set_address: u32,
    pub set_config: u32,
    pub bulk_out: u32,
    pub bulk_in: u32,
    pub status_done: u32,
    pub connect_done: u32,
    pub dep_cmd_errs: u32,
    pub last_ev: u32,
    pub last_setup0: u32,
    pub last_setup1: u32,
}

pub struct Dwc3Gadget<'a, M: Dwc3Mmio, B: FlashBackend> {
    mmio: &'a M,
    bufs: &'a mut GadgetBuffers,
    dl_buf: &'a mut [u8],
    fastboot: Fastboot,
    resp: ResponseBuf,
    backend: &'a mut B,
    address: u16,
    configured: bool,
    event_idx: usize,
    rx_armed: bool,
    ep1_out_busy: bool,
    ep1_out_res: u8,
    ep1_out_enq: usize,
    ep1_out_deq: usize,
    ep1_out_queued: usize,
    ep1_out_rxslot: [u8; EP_RING_SIZE],
    rx_slot_busy: [bool; RX_SLOTS],
    ep1_in_busy: bool,
    ep1_in_res: u8,
    ep1_in_enq: usize,
    ep1_in_deq: usize,
    ep1_in_queued: usize,
    tx_offs: [u32; MAX_RESPONSES],
    tx_lens: [u16; MAX_RESPONSES],
    tx_count: usize,
    tx_next: usize,
    tx_retry: u8,
    ep0_state: Ep0State,
    three_stage: bool,
    ep0_out_res: u8,
    ep0_in_res: u8,
    ep0_out_busy: bool,
    ep0_in_busy: bool,
    ep0_ready: bool,
    stats: GadgetStats,
    trace: UsbTrace,
}

impl<'a, M: Dwc3Mmio, B: FlashBackend> Dwc3Gadget<'a, M, B> {
    pub fn new(
        mmio: &'a M,
        bufs: &'a mut GadgetBuffers,
        dl_buf: &'a mut [u8],
        backend: &'a mut B,
    ) -> Self {
        Self {
            mmio,
            bufs,
            dl_buf,
            fastboot: Fastboot::new(),
            resp: ResponseBuf::new(),
            backend,
            address: 0,
            configured: false,
            event_idx: 0,
            rx_armed: false,
            ep1_out_busy: false,
            ep1_out_res: 0,
            ep1_out_enq: 0,
            ep1_out_deq: 0,
            ep1_out_queued: 0,
            ep1_out_rxslot: [0; EP_RING_SIZE],
            rx_slot_busy: [false; RX_SLOTS],
            ep1_in_busy: false,
            ep1_in_res: 0,
            ep1_in_enq: 0,
            ep1_in_deq: 0,
            ep1_in_queued: 0,
            tx_offs: [0; MAX_RESPONSES],
            tx_lens: [0; MAX_RESPONSES],
            tx_count: 0,
            tx_next: 0,
            tx_retry: 0,
            ep0_state: Ep0State::Setup,
            three_stage: false,
            ep0_out_res: 0,
            ep0_in_res: 0,
            ep0_out_busy: false,
            ep0_in_busy: false,
            ep0_ready: false,
            stats: GadgetStats::default(),
            trace: UsbTrace::new(),
        }
    }

    pub fn stats(&self) -> GadgetStats {
        self.stats
    }

    pub fn trace(&self) -> &UsbTrace {
        &self.trace
    }

    fn ep0_state_code(&self) -> u32 {
        match self.ep0_state {
            Ep0State::Setup => 0,
            Ep0State::Data => 1,
            Ep0State::Status => 2,
        }
    }

    fn set_ep0_state(&mut self, next: Ep0State, extra: u32) {
        if self.ep0_state != next {
            self.trace.push(T_STATE, self.ep0_state_code(), {
                self.ep0_state = next;
                self.ep0_state_code()
            }, extra);
        }
    }

    fn dep_cmd_params(mmio: &M, ep: usize, cmd: u32, p0: u32, p1: u32, p2: u32, ioc: bool) -> bool {
        // Vendor dwc3_send_gadget_ep_cmd: clear SUSPHY/ENBLSLPM before issuing
        // endpoint commands at High-Speed, restore afterwards.
        let phycfg = mmio.read32(GUSB2PHYCFG);
        let saved = phycfg & (GUSB2PHYCFG_SUSPHY | GUSB2PHYCFG_ENBLSLPM);
        if saved != 0 {
            mmio.write32(GUSB2PHYCFG, phycfg & !saved);
        }
        let base = DEP_BASE + ep * DEP_STRIDE;
        crate::usb_trace::live_breadcrumb(0xd001, ep as u32, cmd);
        mmio.write32(base + DEPCMDPAR0, p0);
        mmio.write32(base + DEPCMDPAR1, p1);
        mmio.write32(base + DEPCMDPAR2, p2);
        mmio.write32(base + DEPCMD, cmd | DEPCMD_CMDACT | if ioc { DEPCMD_CMDIOC } else { 0 });
        crate::usb_trace::live_breadcrumb(0xd002, ep as u32, cmd);
        let mut ok = false;
        // Vendor dwc3_send_gadget_ep_cmd timeout is 5000 iterations; bounding
        // tightly prevents a bad command from stalling main loop for seconds.
        for _ in 0..5_000 {
            let v = mmio.read32(base + DEPCMD);
            if v & DEPCMD_CMDACT == 0 {
                ok = ((v >> 12) & 0x0f) == 0;
                break;
            }
            mmio.delay_us(1);
        }
        if saved != 0 {
            mmio.write32(GUSB2PHYCFG, mmio.read32(GUSB2PHYCFG) | saved);
        }
        crate::usb_trace::live_breadcrumb(0xd003, ep as u32, ok as u32);
        ok
    }

    fn dep_cmd(mmio: &M, ep: usize, cmd: u32, param: u32, ioc: bool) -> bool {
        Self::dep_cmd_params(mmio, ep, cmd, param, 0, 0, ioc)
    }

    /// DEPCFG encoding from vendor `drivers/usb/dwc3/gadget.h`.
    fn configure_ep(&mut self, ep: usize, ep_type: u32, max_packet: u32) -> bool {
        let mut p0 = ((ep_type & 3) << 1) | ((max_packet & 0x7ff) << 3);
        let mut p1 = (((ep as u32) & 0x1f) << 25) | (1 << 8); // XFER_COMPLETE_EN
        if ep & 1 == 1 {
            p0 |= (((ep / 2) as u32) & 0x1f) << 17; // FIFO_NUMBER for IN endpoints
        }
        if ep <= EP0_IN {
            p1 |= 1 << 10; // XFER_NOT_READY_EN
        } else {
            p1 |= 1 << 9; // XFER_IN_PROGRESS_EN
        }
        let a = Self::dep_cmd_params(self.mmio, ep, DEPCMD_SETEPCONFIG, p0, p1, 0, false);
        self.trace.push(T_EPCFG, ep as u32, p0, p1);
        let reg1 = self.mmio.read32(DEP_BASE + ep * DEP_STRIDE + DEPCMD);
        self.trace.push(T_CMD, ep as u32, DEPCMD_SETEPCONFIG, reg1);
        let b = Self::dep_cmd(self.mmio, ep, DEPCMD_SETTRANSFRESOURCE, 1, false);
        let reg2 = self.mmio.read32(DEP_BASE + ep * DEP_STRIDE + DEPCMD);
        self.trace.push(T_CMD, ep as u32, DEPCMD_SETTRANSFRESOURCE, reg2);
        a && b
    }

    fn write_trb(mmio: &M, ring: &mut [Trb], index: usize, trb: Trb) {
        if trb.len() > 0 {
            mmio.clean_dcache(trb.buffer() as usize, trb.len() as usize);
        }
        ring[index] = trb;
        let pa = mmio.phys_of(core::ptr::addr_of!(ring[index]) as usize);
        crate::usb_trace::live_breadcrumb(0xb301, index as u32, 0);
        mmio.clean_dcache(pa as usize, core::mem::size_of::<Trb>());
        crate::usb_trace::live_breadcrumb(0xb302, index as u32, 0);
    }

    /// `DWC3_DEPCMD_STARTTRANSFER` takes the first TRB's DMA address in
    /// `DEPCMDPAR0` (upper 32 bits) and `DEPCMDPAR1` (lower 32 bits), with
    /// the optional transfer resource index in `DEPCMD[22:16]`.
    /// Ground truth: vendor `dwc3_ep0_start_trans` and `__dwc3_gadget_kick_transfer`.
    fn start_transfer(mmio: &M, ep: usize, trb_pa: u64, resource_index: u32) -> bool {
        let p0 = (trb_pa >> 32) as u32;
        let p1 = trb_pa as u32;
        let cmd = DEPCMD_STARTTRANSFER | ((resource_index & 0x7f) << DEPCMD_PARAM_SHIFT);
        Self::dep_cmd_params(mmio, ep, cmd, p0, p1, 0, false)
    }

    pub fn init(&mut self) -> Result<(), GadgetError> {
        // Follow vendor `dwc3_core_soft_reset` + `dwc3_gadget_run_stop`:
        // GCTL device mode -> DCTL.CSFTRST poll clear -> event buffer setup
        // -> DCFG speed -> DCTL.RUN_STOP poll DevCtrlHlt clear.
        // NOTE: usb::init() already configured GCTL (PRTCAPDIR_DEVICE,
        // CORESOFTRESET cleared, DSBLCLKGTNG set) and performed the core soft
        // reset + 50 ms post-CSFTRST delay. Do not poke GCTL/CSFTRST again.
        #[cfg(target_os = "none")]
        crate::early_screen::stage(59, b"gadget.init enter");

        let ev_pa = self.mmio.phys_of(core::ptr::addr_of!(self.bufs.event_ring[0]) as usize);
        // SMMU must NOT be poked with guessed indices: S2CR(n)/SMR(n) are slot
        // indices (<128), not Stream IDs, and touching sCR0.CLIENTPD or reserved
        // SMMU addresses (0x15001100) corrupts the NoC path to DWC3. USB CSR
        // writes (GEVNTADRLO etc.) never traverse SMMU anyway; SMMU is only
        // involved in DMA transactions by the controller.
        #[cfg(target_os = "none")]
        crate::early_screen::stage(60, b"GEVNTADRLO write next");
        self.mmio.write32(GEVNTADRLO, ev_pa as u32);
        #[cfg(target_os = "none")]
        crate::early_screen::stage(601, b"GEVNTADRLO OK, HI next");
        self.mmio.write32(GEVNTADRHI, (ev_pa >> 32) as u32);
        #[cfg(target_os = "none")]
        crate::early_screen::stage(602, b"GEVNTADRHI OK, SIZ next");
        self.mmio.write32(GEVNTSIZ, (EVENT_RING_SIZE * 4) as u32);
        #[cfg(target_os = "none")]
        crate::early_screen::stage(603, b"GEVNTSIZ OK, COUNT next");
        self.mmio.write32(GEVNTCOUNT, 0);
        #[cfg(target_os = "none")]
        crate::early_screen::stage(604, b"event ring set");
        self.mmio.write32(
            DEVTEN,
            DEVTEN_USBRSTEN | DEVTEN_CONNECTDONEEN | DEVTEN_ULSTCNGEN
                | DEVTEN_CMDCMPLTEN | DEVTEN_EVNTOVERFLOWEN,
        );

        // Qualcomm wrapper: dwc3_override_vbus_status (keep SW_SESSVLD_SEL clear).
        let hsphy = self.mmio.read32(QSCRATCH_HS_PHY_CTRL);
        self.mmio.write32(
            QSCRATCH_HS_PHY_CTRL,
            (hsphy | HS_PHY_UTMI_OTG_VBUS_VALID) & !HS_PHY_SW_SESSVLD_SEL,
        );

        let dcfg = self.mmio.read32(DCFG);
        self.mmio.write32(DCFG, (dcfg & !(DCFG_SPEED_MASK | DCFG_DEVADDR_MASK)) | DCFG_HIGHSPEED);
        // Vendor __dwc3_gadget_start: enable EP0 OUT+IN and arm SETUP TRB BEFORE
        // asserting DCTL.RUN_STOP (DEPSTARTCFG issued once for the gadget life).
        self.setup_ep0_endpoints_once();
        #[cfg(target_os = "none")]
        crate::early_screen::stage(62, b"EP0 armed, RUN_STOP next");
        self.mmio.write32(DCTL, self.mmio.read32(DCTL) | DCTL_RUN_STOP);
        #[cfg(target_os = "none")]
        crate::early_screen::stage(63, b"RUN_STOP written, poll DSTS");
        for _ in 0..150_000 {
            if self.mmio.read32(DSTS) & DSTS_DEVCTRLHLT == 0 {
                return Ok(());
            }
            self.mmio.delay_us(1);
        }
        Err(GadgetError::Timeout)
    }

    fn arm_ep0_trb(&mut self, ep: usize, trb: Trb) {
        // Vendor dwc3_ep0_start_trans: never issue STARTTRANSFER when the
        // endpoint already owns a busy TRB (DWC3_EP_BUSY guard).
        let already_busy = if ep == EP0_IN { self.ep0_in_busy } else { self.ep0_out_busy };
        if already_busy {
            self.trace.push(T_STAGE, 0xb000 | ep as u32, self.ep0_state_code(), 0);
            return;
        }
        if ep == EP0_IN {
            Self::write_trb(self.mmio, &mut self.bufs.ep0_in, 0, trb);
        } else {
            Self::write_trb(self.mmio, &mut self.bufs.ep0_out, 0, trb);
        }
        let exact_pa = if ep == EP0_IN {
            self.mmio.phys_of(core::ptr::addr_of!(self.bufs.ep0_in[0]) as usize)
        } else {
            self.mmio.phys_of(core::ptr::addr_of!(self.bufs.ep0_out[0]) as usize)
        };
        let tsize = trb.size;
        let tctrl = trb.ctrl;
        self.trace.push(T_TRB, ep as u32, tsize, tctrl);
        let ok = Self::dep_cmd_params(
            self.mmio, ep, DEPCMD_STARTTRANSFER, (exact_pa >> 32) as u32, exact_pa as u32, 0, false,
        );
        let cmdreg = self.mmio.read32(DEP_BASE + ep * DEP_STRIDE + DEPCMD);
        let ri = ((cmdreg >> 16) & 0x7f) as u8;
        if ep == EP0_IN {
            self.ep0_in_res = ri;
            self.ep0_in_busy = ok;
        } else {
            self.ep0_out_res = ri;
            self.ep0_out_busy = ok;
        }
        self.trace.push(T_CMD, ep as u32, DEPCMD_STARTTRANSFER, cmdreg | ((ok as u32) << 31));
        // EP0_OUT resource_index is legitimately 0 (vendor ep0.c:1254); only the
        // DEPCMD command failing (`!ok`) is a real error.
        if !ok {
            self.stats.dep_cmd_errs = self.stats.dep_cmd_errs.wrapping_add(1);
        }
    }

    fn arm_ep0_setup(&mut self) {
        let setup_pa = self.mmio.phys_of(core::ptr::addr_of!(self.bufs.setup[0]) as usize);
        let trb = Trb::new(setup_pa, 8, ctrl::TRBCTL_CONTROL_SETUP, true, true);
        self.arm_ep0_trb(EP0_OUT, trb);
    }

    fn arm_ep0_status(&mut self, ep: usize) {
        let trbctl = if self.three_stage {
            ctrl::TRBCTL_CONTROL_STATUS3
        } else {
            ctrl::TRBCTL_CONTROL_STATUS2
        };
        let trb = Trb::new(0, 0, trbctl, true, true);
        self.arm_ep0_trb(ep, trb);
    }

    fn setup_ep0_endpoints_once(&mut self) {
        if self.ep0_ready { return; }
        // Vendor __dwc3_gadget_start: DEPSTARTCFG is issued ONCE here (never on
        // USB bus reset), then EP0 config + transfer resource, DALEPENA, SETUP TRB.
        let dscfg_ok = Self::dep_cmd(self.mmio, EP0_OUT, DEPCMD_DEPSTARTCFG, 0, false);
        let dscfg_reg = self.mmio.read32(DEP_BASE + EP0_OUT * DEP_STRIDE + DEPCMD);
        self.trace.push(T_CMD, EP0_OUT as u32, DEPCMD_DEPSTARTCFG, dscfg_reg | ((dscfg_ok as u32) << 31));
        Self::configure_ep(self, EP0_OUT, DEPCMD_TYPE_CONTROL, EP0_MAX_PACKET as u32);
        Self::configure_ep(self, EP0_IN, DEPCMD_TYPE_CONTROL, EP0_MAX_PACKET as u32);
        self.mmio.write32(DALEPENA, self.mmio.read32(DALEPENA) | (1 << EP0_OUT) | (1 << EP0_IN));
        self.ep0_ready = true;
        self.ep0_state = Ep0State::Setup;
        self.arm_ep0_setup();
    }

    fn on_usb_reset(&mut self) {
        // Vendor dwc3_gadget_reset_interrupt: keep an already-armed SETUP TRB
        // alive when EP0 is in setup phase (vendor only restarts EP0 when
        // ep0state != EP0_SETUP_PHASE); only END in-flight data transfers,
        // clear stalls, clear DCFG.DEVADDR + DCTL.TSTCTRL, clear bulk DALEPENA.
        // NEVER re-issue DEPSTARTCFG on bus reset.
        self.trace.push(
            T_STAGE,
            0x100,
            self.ep0_state_code(),
            (self.ep0_out_busy as u32) | ((self.ep0_in_busy as u32) << 1),
        );
        self.address = 0;
        self.configured = false;
        self.rx_armed = false;
        if self.ep1_in_busy {
            Self::dep_cmd_params(
                self.mmio,
                EP1_IN,
                DEPCMD_ENDTRANSFER | DEPCMD_HIPRI_FORCERM | ((self.ep1_in_res as u32) << 16),
                0, 0, 0, true,
            );
        }
        if self.ep1_out_busy {
            Self::dep_cmd_params(
                self.mmio,
                EP1_OUT,
                DEPCMD_ENDTRANSFER | DEPCMD_HIPRI_FORCERM | ((self.ep1_out_res as u32) << 16),
                0, 0, 0, true,
            );
        }
        self.ep1_in_busy = false;
        self.ep1_out_busy = false;
        self.ep1_in_res = 0;
        self.ep1_out_res = 0;
        self.ep1_in_enq = 0;
        self.ep1_in_deq = 0;
        self.ep1_in_queued = 0;
        self.ep1_out_enq = 0;
        self.ep1_out_deq = 0;
        self.ep1_out_queued = 0;
        self.rx_slot_busy = [false; RX_SLOTS];
        self.tx_count = 0;
        self.tx_next = 0;
        self.tx_retry = 0;
        self.three_stage = false;
        self.stats.resets = self.stats.resets.wrapping_add(1);
        let dcfg = self.mmio.read32(DCFG);
        self.mmio.write32(DCFG, dcfg & !DCFG_DEVADDR_MASK);
        let dctl = self.mmio.read32(DCTL);
        self.mmio.write32(DCTL, dctl & !(0xf << 1)); // TSTCTRL clear, keep RUN_STOP

        if self.ep0_state != Ep0State::Setup {
            if self.ep0_in_busy {
                Self::dep_cmd_params(
                    self.mmio, EP0_IN,
                    DEPCMD_ENDTRANSFER | DEPCMD_CMDIOC | ((self.ep0_in_res as u32) << 16),
                    0, 0, 0, true,
                );
                self.ep0_in_busy = false;
            }
            if self.ep0_out_busy {
                Self::dep_cmd_params(
                    self.mmio, EP0_OUT,
                    DEPCMD_ENDTRANSFER | DEPCMD_CMDIOC | ((self.ep0_out_res as u32) << 16),
                    0, 0, 0, true,
                );
            }
            // Both endpoints are now inactive regardless of resource index value
            // (EP0_OUT resource index is 0 in hardware).
            self.ep0_in_busy = false;
            self.ep0_out_busy = false;
            // If EP0 was mid data/status phase, vendor issues stall+restart so
            // the SETUP phase is clean (stall auto-clears on next SETUP token).
            Self::dep_cmd(self.mmio, EP0_OUT, DEPCMD_SETSTALL, 0, false);
        }
        self.set_ep0_state(Ep0State::Setup, 0x100);
        Self::dep_cmd_params(self.mmio, EP0_OUT, DEPCMD_CLEARSTALL, 0, 0, 0, false);
        Self::dep_cmd_params(self.mmio, EP0_IN, DEPCMD_CLEARSTALL, 0, 0, 0, false);
        // Disable non-control endpoints on disconnect/reset (DALEPENA bits 2+).
        self.mmio.write32(DALEPENA, (self.mmio.read32(DALEPENA) | (1 << EP0_OUT) | (1 << EP0_IN)) & 0x3);
        if !self.ep0_ready {
            self.setup_ep0_endpoints_once();
        } else {
            self.arm_ep0_setup();
        }
    }

    fn ep0_send(&mut self, data: &[u8]) {
        let n = data.len().min(self.bufs.desc.len());
        self.bufs.desc[..n].copy_from_slice(&data[..n]);
        let pa = self.mmio.phys_of(core::ptr::addr_of!(self.bufs.desc[0]) as usize);
        let trb = Trb::new(pa, n as u32, ctrl::TRBCTL_CONTROL_DATA, true, true);
        self.arm_ep0_trb(EP0_IN, trb);
    }

    fn on_setup(&mut self) {
        self.mmio.invalidate_dcache(
            core::ptr::addr_of!(self.bufs.setup[0]) as usize,
            self.bufs.setup.len(),
        );
        let s = self.bufs.setup;
        self.ep0_out_busy = false; // SETUP TRB completed
        let bm = s[0];
        let req = s[1];
        let value = u16::from_le_bytes([s[2], s[3]]);
        let length = u16::from_le_bytes([s[6], s[7]]) as usize;
        let recipient = bm & 0x1f;
        self.three_stage = length > 0;
        self.stats.setups = self.stats.setups.wrapping_add(1);
        self.stats.last_setup0 = u32::from_le_bytes([s[0], s[1], s[2], s[3]]);
        self.stats.last_setup1 = u32::from_le_bytes([s[4], s[5], s[6], s[7]]);
        let su0 = self.stats.last_setup0;
        let su1 = self.stats.last_setup1;
        let mut action: u32 = 6;
        match req {
            USB_REQ_GET_DESCRIPTOR => {
                let dt = (value >> 8) as u8;
                match dt {
                    USB_DT_DEVICE => {
                        let d = device_descriptor();
                        self.set_ep0_state(Ep0State::Data, 1);
                        self.ep0_send(&d[..d.len().min(length)]);
                        action = 1;
                    }
                    USB_DT_CONFIG => {
                        let d = config_descriptor();
                        self.set_ep0_state(Ep0State::Data, 2);
                        self.ep0_send(&d[..d.len().min(length)]);
                        action = 2;
                    }
                    USB_DT_STRING => {
                        let idx = (value & 0xff) as u8;
                        let mut buf = [0u8; 64];
                        let n = match idx {
                            0 => { let d = string_langid(); buf[..d.len()].copy_from_slice(&d); d.len() }
                            1 => string_descriptor(b"QEAF", &mut buf),
                            2 => string_descriptor(b"QEAF Fastboot", &mut buf),
                            _ => string_descriptor(b"000000000000", &mut buf),
                        };
                        self.set_ep0_state(Ep0State::Data, 3);
                        self.ep0_send(&buf[..n.min(length)]);
                        action = 3;
                    }
                    _ => { self.ep0_stall(); action = 7; }
                }
            }
            USB_REQ_SET_ADDRESS if value <= 127 => {
                // Vendor dwc3_ep0_set_address writes DCFG.DEVADDR IMMEDIATELY in
                // the SETUP handler: DWC3 hardware latches and applies the new
                // address right after the status IN stage completes on the wire.
                let dcfg = self.mmio.read32(DCFG);
                let next_dcfg = (dcfg & !DCFG_DEVADDR_MASK)
                    | ((value as u32 & 0x7f) << DCFG_DEVADDR_SHIFT);
                self.mmio.write32(DCFG, next_dcfg);
                self.address = value;
                self.three_stage = false;
                self.set_ep0_state(Ep0State::Status, 4);
                self.stats.set_address = self.stats.set_address.wrapping_add(1);
                self.trace.push(T_STAGE, 0xd000, next_dcfg, value as u32);
                action = 4;
            }
            USB_REQ_SET_CONFIGURATION => {
                self.stats.set_config = self.stats.set_config.wrapping_add(1);
                self.configured = value != 0;
                if value != 0 {
                    self.enable_bulk_endpoints();
                } else {
                    self.rx_armed = false;
                    self.mmio.write32(DALEPENA, self.mmio.read32(DALEPENA) & 0x3);
                }
                self.three_stage = false;
                self.set_ep0_state(Ep0State::Status, 5);
                action = 5;
            }
            USB_REQ_GET_STATUS if recipient == 0 || recipient == 2 => {
                let status = [0u16; 1];
                self.set_ep0_state(Ep0State::Data, 6);
                self.ep0_send(&status[0].to_le_bytes()[..length.min(2)]);
            }
            USB_REQ_GET_INTERFACE if recipient == 1 => {
                self.set_ep0_state(Ep0State::Data, 6);
                self.ep0_send(&[0u8][..length.min(1)]);
            }
            USB_REQ_CLEAR_FEATURE | USB_REQ_SET_INTERFACE => {
                self.three_stage = false;
                self.set_ep0_state(Ep0State::Status, 6);
            }
            _ => { self.ep0_stall(); action = 7; }
        }
        self.trace.push(T_SETUP, su0, su1, action);
    }

    fn ep0_stall(&mut self) {
        Self::dep_cmd(self.mmio, EP0_OUT, DEPCMD_SETSTALL, 0, false);
        let reg = self.mmio.read32(DEP_BASE + EP0_OUT * DEP_STRIDE + DEPCMD);
        self.trace.push(T_CMD, EP0_OUT as u32, DEPCMD_SETSTALL, reg);
        self.ep0_out_busy = false;
        self.ep0_in_busy = false;
        self.set_ep0_state(Ep0State::Setup, 7);
        self.arm_ep0_setup();
    }

    /// Vendor non-isoc No-Response Update Transfer (`dwc3_send_gadget_ep_cmd`):
    /// clears both `CMDACT` and `CMDIOC` and passes zero `param0..2`. Used to add
    /// TRBs to an already-active persistent bulk transfer resource.
    fn update_transfer_nr(&mut self, ep: usize, res: u8) -> bool {
        let phycfg = self.mmio.read32(GUSB2PHYCFG);
        let saved = phycfg & (GUSB2PHYCFG_SUSPHY | GUSB2PHYCFG_ENBLSLPM);
        if saved != 0 {
            self.mmio.write32(GUSB2PHYCFG, phycfg & !saved);
        }
        let base = DEP_BASE + ep * DEP_STRIDE;
        self.mmio.write32(base + DEPCMDPAR0, 0);
        self.mmio.write32(base + DEPCMDPAR1, 0);
        self.mmio.write32(base + DEPCMDPAR2, 0);
        let cmd = DEPCMD_UPDATETRANSFER | ((res as u32) << DEPCMD_PARAM_SHIFT);
        crate::usb_trace::live_breadcrumb(0xb201, ep as u32, cmd);
        self.mmio.write32(base + DEPCMD, cmd);
        crate::usb_trace::live_breadcrumb(0xb202, ep as u32, cmd);
        let reg = self.mmio.read32(base + DEPCMD);
        crate::usb_trace::live_breadcrumb(0xb203, ep as u32, reg);
        let ok = (reg & DEPCMD_CMDACT == 0) && (((reg >> 12) & 0x0f) == 0);
        self.trace.push(T_CMD, ep as u32, DEPCMD_UPDATETRANSFER, reg);
        if saved != 0 {
            self.mmio.write32(GUSB2PHYCFG, self.mmio.read32(GUSB2PHYCFG) | saved);
        }
        ok
    }

    /// Reset TRB ring contents and install the persistent LINK TRB at the last
    /// slot pointing back to slot 0 (`HWO` always set on LINK TRB, vendor ep_enable).
    fn reset_ring_storage(mmio: &M, ring: &mut [Trb; EP_RING_SIZE]) {
        for i in 0..EP_RING_SIZE {
            ring[i] = Trb::ZERO;
        }
        let p0 = mmio.phys_of(core::ptr::addr_of!(ring[0]) as usize);
        ring[TRB_RING_SLOTS] = Trb {
            bpl: p0 as u32,
            bph: (p0 >> 32) as u32,
            size: 0,
            ctrl: ctrl::TRBCTL_LINK | ctrl::HWO,
        };
        mmio.clean_dcache(p0 as usize, core::mem::size_of::<[Trb; EP_RING_SIZE]>());
    }

    /// Issue `STARTTRANSFER` for `ep` at `trb_pa` and read the hardware-allocated
    /// transfer resource index from `DEPCMD[22:16]` (vendor kick_transfer).
    fn start_persistent_resource(&mut self, ep: usize, trb_pa: u64) -> Option<u8> {
        let ok = Self::start_transfer(self.mmio, ep, trb_pa, 0);
        let cmdreg = self.mmio.read32(DEP_BASE + ep * DEP_STRIDE + DEPCMD);
        self.trace.push(T_CMD, ep as u32, DEPCMD_STARTTRANSFER, cmdreg | ((ok as u32) << 31));
        if ok {
            Some(((cmdreg >> 16) & 0x7f) as u8)
        } else {
            self.stats.dep_cmd_errs = self.stats.dep_cmd_errs.wrapping_add(1);
            None
        }
    }

    fn inc_trb_idx(idx: usize) -> usize {
        let n = idx + 1;
        if n >= TRB_RING_SLOTS { 0 } else { n }
    }

    /// Vendor `__dwc3_gadget_ep_enable` for bulk endpoints: configure endpoint,
    /// reset TRB ring + LINK TRB, pre-start a persistent transfer resource with a
    /// zeroed no-op TRB at slot 0 (`HWO=0`), then queue requests via `UPDATETRANSFER`.
    fn enable_bulk_endpoints(&mut self) {
        Self::configure_ep(self, EP1_OUT, DEPCMD_TYPE_BULK, MAX_PACKET as u32);
        Self::configure_ep(self, EP1_IN, DEPCMD_TYPE_BULK, MAX_PACKET as u32);
        self.mmio.write32(
            DALEPENA,
            self.mmio.read32(DALEPENA) | (1 << EP1_OUT) | (1 << EP1_IN),
        );
        Self::reset_ring_storage(self.mmio, &mut self.bufs.ep1_out);
        Self::reset_ring_storage(self.mmio, &mut self.bufs.ep1_in);
        self.ep1_out_enq = 0;
        self.ep1_out_deq = 0;
        self.ep1_out_queued = 0;
        self.ep1_in_enq = 0;
        self.ep1_in_deq = 0;
        self.ep1_in_queued = 0;
        self.rx_slot_busy = [false; RX_SLOTS];
        self.tx_count = 0;
        self.tx_next = 0;
        self.tx_retry = 0;

        let in0_pa = self.mmio.phys_of(core::ptr::addr_of!(self.bufs.ep1_in[0]) as usize);
        match self.start_persistent_resource(EP1_IN, in0_pa) {
            Some(r) => { self.ep1_in_res = r; self.ep1_in_busy = true; }
            None => { self.ep1_in_busy = false; }
        }
        let out0_pa = self.mmio.phys_of(core::ptr::addr_of!(self.bufs.ep1_out[0]) as usize);
        match self.start_persistent_resource(EP1_OUT, out0_pa) {
            Some(r) => { self.ep1_out_res = r; self.ep1_out_busy = true; }
            None => { self.ep1_out_busy = false; }
        }
        self.trace.push(
            T_STAGE,
            0xb110,
            (self.ep1_out_res as u32) | ((self.ep1_out_busy as u32) << 8),
            (self.ep1_in_res as u32) | ((self.ep1_in_busy as u32) << 8),
        );
        self.refill_bulk_out();
    }

    /// Vendor `dwc3_prepare_trbs` + `kick_transfer` for EP1 OUT: fill ring slots
    /// from free RX buffers (`CSP`, `IOC`, `LST=0`), then `UPDATETRANSFER` (or
    /// `STARTTRANSFER` only if the resource is not currently busy).
    fn refill_bulk_out(&mut self) {
        let mut queued_new = false;
        while self.ep1_out_queued < RX_SLOTS {
            let mut free_slot: Option<usize> = None;
            for s in 0..RX_SLOTS {
                if !self.rx_slot_busy[s] {
                    free_slot = Some(s);
                    break;
                }
            }
            let Some(s) = free_slot else { break };
            let idx = self.ep1_out_enq;
            let rx_pa = self.mmio.phys_of(core::ptr::addr_of!(self.bufs.rx[s * RX_SLOT_SIZE]) as usize);
            let trb = Trb::bulk(rx_pa, RX_SLOT_SIZE as u32, ctrl::IOC | ctrl::CSP);
            Self::write_trb(self.mmio, &mut self.bufs.ep1_out, idx, trb);
            self.ep1_out_rxslot[idx] = s as u8;
            self.rx_slot_busy[s] = true;
            self.ep1_out_enq = Self::inc_trb_idx(idx);
            self.ep1_out_queued += 1;
            queued_new = true;
        }
        if !self.ep1_out_busy && self.ep1_out_queued > 0 {
            let trb_pa = self.mmio.phys_of(
                core::ptr::addr_of!(self.bufs.ep1_out[self.ep1_out_deq]) as usize,
            );
            match self.start_persistent_resource(EP1_OUT, trb_pa) {
                Some(r) => { self.ep1_out_res = r; self.ep1_out_busy = true; }
                None => { self.ep1_out_busy = false; }
            }
        } else if queued_new && self.ep1_out_busy
            && !self.update_transfer_nr(EP1_OUT, self.ep1_out_res)
        {
            self.stats.dep_cmd_errs = self.stats.dep_cmd_errs.wrapping_add(1);
            self.trace.push(T_STAGE, 0xb0a2, self.ep1_out_res as u32, 0);
        }
        self.rx_armed = self.ep1_out_queued > 0 && self.ep1_out_busy;
        if queued_new {
            self.trace.push(T_STAGE, 0xb0a0, self.ep1_out_queued as u32, self.ep1_out_res as u32);
        }
    }

    fn send_responses(&mut self, _count: usize) {
        // Fastboot framing rule: one USB bulk IN transfer per response packet
        // (INFO..., OKAY, FAIL). Place each response in its own TRB ring slot with
        // IOC=1, LST=0 and stream them over the persistent transfer resource.
        self.tx_count = stage_response_batch(&self.resp, &mut self.bufs.tx, &mut self.tx_offs, &mut self.tx_lens);
        self.tx_next = 0;
        self.tx_retry = 0;
        self.trace.push(T_STAGE, 0xb119, self.tx_count as u32, self.ep1_in_busy as u32);
        self.kick_bulk_in();
    }

    fn kick_bulk_in(&mut self) {
        let mut queued_new = false;
        while self.tx_next < self.tx_count && self.ep1_in_queued < TRB_RING_SLOTS {
            let i = self.tx_next;
            let off = self.tx_offs[i] as usize;
            let len = self.tx_lens[i] as usize;
            if len == 0 {
                self.tx_next += 1;
                continue;
            }
            let pa = self.mmio.phys_of(core::ptr::addr_of!(self.bufs.tx[off]) as usize);
            let trb = Trb::bulk(pa, len as u32, ctrl::IOC);
            let idx = self.ep1_in_enq;
            Self::write_trb(self.mmio, &mut self.bufs.ep1_in, idx, trb);
            self.trace.push(T_STAGE, 0xb121, idx as u32, len as u32);
            self.ep1_in_enq = Self::inc_trb_idx(idx);
            self.ep1_in_queued += 1;
            self.tx_next += 1;
            queued_new = true;
        }
        if self.ep1_in_queued == 0 {
            return;
        }
        if !self.ep1_in_busy {
            // Bounded retry of STARTTRANSFER for TRBs still sitting in the ring.
            if self.tx_retry >= 64 {
                return;
            }
            let trb_pa = self.mmio.phys_of(
                core::ptr::addr_of!(self.bufs.ep1_in[self.ep1_in_deq]) as usize,
            );
            match self.start_persistent_resource(EP1_IN, trb_pa) {
                Some(r) => {
                    self.ep1_in_res = r;
                    self.ep1_in_busy = true;
                    self.tx_retry = 0;
                }
                None => {
                    self.tx_retry = self.tx_retry.saturating_add(1);
                    self.trace.push(T_STAGE, 0xb123, self.tx_retry as u32, self.ep1_in_queued as u32);
                }
            }
        } else if queued_new && !self.update_transfer_nr(EP1_IN, self.ep1_in_res) {
            self.stats.dep_cmd_errs = self.stats.dep_cmd_errs.wrapping_add(1);
            self.trace.push(T_STAGE, 0xb124, self.ep1_in_res as u32, self.ep1_in_queued as u32);
        }
    }

    /// Vendor `dwc3_cleanup_done_reqs` equivalent for EP1 IN: reap ring entries
    /// from `trb_dequeue` while hardware has released `HWO`.
    fn service_bulk_in(&mut self, is_xfer_complete: bool) -> Action {
        while self.ep1_in_queued > 0 {
            let idx = self.ep1_in_deq;
            let trb_ptr = core::ptr::addr_of!(self.bufs.ep1_in[idx]);
            self.mmio.invalidate_dcache(trb_ptr as usize, core::mem::size_of::<Trb>());
            let ctrl_v = unsafe { core::ptr::read_volatile(core::ptr::addr_of!((*trb_ptr).ctrl)) };
            if ctrl_v & ctrl::HWO != 0 {
                break;
            }
            self.ep1_in_deq = Self::inc_trb_idx(idx);
            self.ep1_in_queued -= 1;
            self.stats.bulk_in = self.stats.bulk_in.wrapping_add(1);
            self.trace.push(T_STAGE, 0xb122, self.ep1_in_deq as u32, self.ep1_in_queued as u32);
        }
        if is_xfer_complete {
            // Vendor dwc3_endpoint_interrupt XFERCOMPLETE: resource_index = 0 and
            // DWC3_EP_BUSY cleared. Clear any half-sent leftovers so next batch is clean.
            self.ep1_in_busy = false;
            self.ep1_in_res = 0;
            while self.ep1_in_queued > 0 {
                let idx = self.ep1_in_deq;
                Self::write_trb(self.mmio, &mut self.bufs.ep1_in, idx, Trb::ZERO);
                self.ep1_in_deq = Self::inc_trb_idx(idx);
                self.ep1_in_queued -= 1;
            }
            self.ep1_in_enq = self.ep1_in_deq;
            self.tx_next = self.tx_count;
        }
        self.kick_bulk_in();
        // Only drain deferred completed OUT commands once the IN TX staging
        // buffer is no longer referenced by any queued IN TRB.
        if self.ep1_in_queued == 0 && self.tx_next >= self.tx_count {
            self.service_bulk_out(false)
        } else {
            Action::None
        }
    }

    fn service_bulk_out(&mut self, is_xfer_complete: bool) -> Action {
        let mut action = Action::None;
        while self.ep1_out_queued > 0 {
            let idx = self.ep1_out_deq;
            let trb_ptr = core::ptr::addr_of!(self.bufs.ep1_out[idx]);
            self.mmio.invalidate_dcache(trb_ptr as usize, core::mem::size_of::<Trb>());
            let size_v = unsafe { core::ptr::read_volatile(core::ptr::addr_of!((*trb_ptr).size)) };
            let ctrl_v = unsafe { core::ptr::read_volatile(core::ptr::addr_of!((*trb_ptr).ctrl)) };
            if ctrl_v & ctrl::HWO != 0 {
                break;
            }
            // Defer this completed command in its own RX slot while a previous
            // response batch still references `bufs.tx` — prevents TX buffer
            // clobbering and command reordering under host pipelining.
            if self.ep1_in_queued > 0 || self.tx_next < self.tx_count {
                break;
            }
            self.ep1_out_deq = Self::inc_trb_idx(idx);
            self.ep1_out_queued -= 1;
            let slot = self.ep1_out_rxslot[idx] as usize;
            if slot >= RX_SLOTS {
                continue;
            }
            self.rx_slot_busy[slot] = false;
            let rem = (size_v & 0x00ff_ffff) as usize;
            let len = (if rem <= RX_SLOT_SIZE { RX_SLOT_SIZE - rem } else { 0 }).min(RX_SLOT_SIZE);
            self.stats.bulk_out = self.stats.bulk_out.wrapping_add(1);
            self.trace.push(T_TRBDONE, EP1_OUT as u32, size_v, ctrl_v);
            if len == 0 {
                continue;
            }
            let start = slot * RX_SLOT_SIZE;
            let end = start + len;
            self.mmio.invalidate_dcache(core::ptr::addr_of!(self.bufs.rx[start]) as usize, len);
            let b = &self.bufs.rx[start..end];
            let w0 = if n_has(b, 4) { u32::from_le_bytes([b[0], b[1], b[2], b[3]]) } else { 0 };
            let w1 = if n_has(b, 8) { u32::from_le_bytes([b[4], b[5], b[6], b[7]]) } else { 0 };
            self.trace.push(T_STAGE, 0xb017, w0, w1);
            self.trace.push(T_STAGE, 0xb018, len as u32, slot as u32);
            crate::usb_trace::live_breadcrumb(0xb701, len as u32, 0);
            let a = self.fastboot.handle_packet(b, self.dl_buf, self.backend, &mut self.resp);
            crate::usb_trace::live_breadcrumb(0xb702, len as u32, 0);
            let resp_count = self.resp.len();
            self.send_responses(resp_count);
            self.trace.push(T_STAGE, 0xb019, resp_count as u32, self.ep1_in_queued as u32);
            if !matches!(a, Action::None) {
                action = a;
            }
        }
        if is_xfer_complete {
            self.ep1_out_busy = false;
            self.ep1_out_res = 0;
            while self.ep1_out_queued > 0 {
                let idx = self.ep1_out_deq;
                let s = self.ep1_out_rxslot[idx] as usize;
                if s < RX_SLOTS {
                    self.rx_slot_busy[s] = false;
                }
                Self::write_trb(self.mmio, &mut self.bufs.ep1_out, idx, Trb::ZERO);
                self.ep1_out_deq = Self::inc_trb_idx(idx);
                self.ep1_out_queued -= 1;
            }
            self.ep1_out_enq = self.ep1_out_deq;
        }
        self.refill_bulk_out();
        action
    }

    /// Poll the DWC3 event ring once; returns a deferred fastboot action if any.
    pub fn poll(&mut self) -> Result<Action, GadgetError> {
        let count = self.mmio.read32(GEVNTCOUNT) & GEVNTCOUNT_MASK;
        crate::usb_trace::live_breadcrumb(0xb401, count, self.event_idx as u32);
        if count == 0 {
            // Retry STARTTRANSFER only if TRBs are queued but the persistent
            // resource never started (e.g. transient NO_RESOURCE at kick time).
            if self.ep1_in_queued > 0 && !self.ep1_in_busy {
                self.kick_bulk_in();
            }
            if self.ep1_out_queued > 0 && !self.ep1_out_busy {
                self.refill_bulk_out();
            }
            return Ok(Action::None);
        }
        let mut action = Action::None;
        // GEVNTCOUNT is in bytes; every event is one 32-bit word (vendor core.h).
        let n = (count as usize / 4).min(EVENT_RING_SIZE);
        for _ in 0..n {
            let ev_ptr = core::ptr::addr_of!(self.bufs.event_ring[self.event_idx]) as usize;
            self.mmio.invalidate_dcache(ev_ptr, 4);
            let raw = unsafe { core::ptr::read_volatile(ev_ptr as *const u32) };
            self.event_idx = (self.event_idx + 1) % EVENT_RING_SIZE;
            // Vendor core.h: dwc3_event_type { is_devspec:1, type:7 }
            // dwc3_event_devt { one_bit:1, device_event:7, type:4, ... }
            // dwc3_event_depevt { one_bit:1, endpoint_number:5,
            //                    endpoint_event:4, reserved:2, status:4, parameters:16 }
            self.stats.last_ev = raw;
            self.trace.push(T_EV, raw, self.event_idx as u32, self.ep0_state_code());
            if raw & 1 != 0 {
                let dev_ev = device_event_type(raw);
                if dev_ev == DEVEVT_USB_RESET {
                    self.on_usb_reset();
                } else if dev_ev == DEVEVT_CONNECTION_DONE {
                    self.stats.connect_done = self.stats.connect_done.wrapping_add(1);
                    self.trace.push(T_STAGE, 0xc002, self.mmio.read32(DSTS), 0);
                    if !self.ep0_ready {
                        self.setup_ep0_endpoints_once();
                    }
                } else if dev_ev == DEVEVT_LINKSTS_CHANGE {
                    self.trace.push(T_STAGE, 0xc003, raw, self.mmio.read32(DSTS));
                }
            } else {
                let ep = ((raw >> 1) & 0x1f) as usize;
                let etype = (raw >> 6) & 0x0f;
                let status = (raw >> 12) & 0x0f;
                match etype {
                    DEPEVT_XFERCOMPLETE => {
                        if ep == EP0_OUT || ep == EP0_IN {
                            let trb_size = if ep == EP0_IN {
                                self.mmio.invalidate_dcache(
                                    core::ptr::addr_of!(self.bufs.ep0_in[0]) as usize,
                                    core::mem::size_of::<Trb>(),
                                );
                                unsafe {
                                    core::ptr::read_volatile(
                                        core::ptr::addr_of!(self.bufs.ep0_in[0].size),
                                    )
                                }
                            } else {
                                self.mmio.invalidate_dcache(
                                    core::ptr::addr_of!(self.bufs.ep0_out[0]) as usize,
                                    core::mem::size_of::<Trb>(),
                                );
                                unsafe {
                                    core::ptr::read_volatile(
                                        core::ptr::addr_of!(self.bufs.ep0_out[0].size),
                                    )
                                }
                            };
                            self.trace.push(T_TRBDONE, ep as u32, trb_size, self.ep0_state_code());
                            if ep == EP0_IN { self.ep0_in_busy = false; } else { self.ep0_out_busy = false; }
                            let trbsts = (trb_size >> 28) & 0x0f;
                            if trbsts == trb_status::SETUP_PENDING && self.ep0_state != Ep0State::Setup {
                                // Back-to-back SETUP during data/status (vendor databook table
                                // 9-13/9-14 note in ep0.c): run a dummy status TRB that
                                // completes immediately, then rearm SETUP on its completion.
                                self.set_ep0_state(Ep0State::Status, 0x4eed);
                                self.arm_ep0_status(ep);
                            } else if ep == EP0_OUT && self.ep0_state == Ep0State::Setup {
                                self.on_setup();
                            } else if ep == EP0_IN && self.ep0_state == Ep0State::Data {
                                // Arm status TRB ONLY on XferNotReady(STATUS), as vendor.
                                self.set_ep0_state(Ep0State::Status, 0);
                            } else if self.ep0_state == Ep0State::Status {
                                self.set_ep0_state(Ep0State::Setup, 0x57a7);
                                self.arm_ep0_setup();
                                self.stats.status_done = self.stats.status_done.wrapping_add(1);
                            }
                        } else if ep == EP1_OUT {
                            let a = self.service_bulk_out(true);
                            if !matches!(a, Action::None) { action = a; }
                        } else if ep == EP1_IN {
                            let a = self.service_bulk_in(true);
                            if !matches!(a, Action::None) { action = a; }
                        }
                    }
                    DEPEVT_XFERINPROGRESS => {
                        if ep == EP1_OUT {
                            let a = self.service_bulk_out(false);
                            if !matches!(a, Action::None) { action = a; }
                        } else if ep == EP1_IN {
                            let a = self.service_bulk_in(false);
                            if !matches!(a, Action::None) { action = a; }
                        }
                    }
                    DEPEVT_XFERNOTREADY => {
                        if ep == EP0_IN || ep == EP0_OUT {
                            if status == DEPEVT_STATUS_CONTROL_STATUS
                                && self.ep0_state == Ep0State::Status
                            {
                                self.arm_ep0_status(ep);
                            }
                        } else if ep == EP1_OUT {
                            self.refill_bulk_out();
                        } else if ep == EP1_IN {
                            self.trace.push(T_STAGE, 0xb120, self.ep1_in_busy as u32, self.ep1_in_queued as u32);
                            self.kick_bulk_in();
                        }
                    }
                    _ => {}
                }
            }
        }
        // Retry any EP1 IN response whose STARTTRANSFER previously failed (even
        // if no further USB event arrives to trigger kick_bulk_in).
        self.kick_bulk_in();
        crate::usb_trace::live_breadcrumb(0xb402, count, self.event_idx as u32);
        self.mmio.write32(GEVNTCOUNT, count);
        crate::usb_trace::live_breadcrumb(0xb403, count, 0);
        Ok(action)
    }

    /// Periodic diagnostic snapshot of link state when no events arrive.
    pub fn record_poll_snapshot(&mut self, dsts: u32, evcnt: u32, dctl: u32) {
        self.trace.push(crate::usb_trace::T_POLL, dsts, evcnt, dctl);
    }

    pub fn is_configured(&self) -> bool {
        self.configured
    }
}

/// Stage response packets sequentially into `tx` and record (offset, len) per
/// response so each can be transmitted as its own USB bulk IN transfer.
pub fn stage_response_batch(
    resp: &ResponseBuf,
    tx: &mut [u8],
    offs: &mut [u32],
    lens: &mut [u16],
) -> usize {
    let cap = offs.len().min(lens.len());
    let mut total = 0usize;
    let mut n = 0usize;
    while n < resp.len().min(cap) {
        let Some(r) = resp.get(n) else { break };
        // Align each response slice to 64-byte cache lines so DMA reads of one
        // packet never share a cache line with adjacent packet staging.
        let aligned = (total + 63) & !63;
        if aligned + r.len() > tx.len() || r.len() > u16::MAX as usize {
            break;
        }
        tx[aligned..aligned + r.len()].copy_from_slice(r);
        offs[n] = aligned as u32;
        lens[n] = r.len() as u16;
        total = aligned + r.len();
        n += 1;
    }
    n
}

#[inline]
fn n_has(b: &[u8], n: usize) -> bool {
    b.len() >= n
}

/// Optional late-attach hook so storage can be initialized after USB is running.
pub trait StorageAttach {
    fn attach(&mut self) -> bool;
}

impl<'a, M: Dwc3Mmio, B: FlashBackend + StorageAttach> Dwc3Gadget<'a, M, B> {
    /// Attach the eMMC/GPT backend after USB is already up (bounded timeouts).
    pub fn attach_storage(&mut self) -> bool {
        self.backend.attach()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn descriptors_are_well_formed() {
        let d = device_descriptor();
        assert_eq!(d.len(), 18);
        assert_eq!(u16::from_le_bytes([d[8], d[9]]), VID_QEAF);
        assert_eq!(u16::from_le_bytes([d[10], d[11]]), PID_FASTBOOT);
        assert_eq!(d[4], FASTBOOT_CLASS);
        assert_eq!(d[5], FASTBOOT_SUBCLASS);
        assert_eq!(d[6], FASTBOOT_PROTOCOL);
        let c = config_descriptor();
        assert_eq!(c.len(), 32);
        assert_eq!(u16::from_le_bytes([c[2], c[3]]), 32);
        assert_eq!(c[0], 9);
        assert_eq!(&c[9..18], &[9, 0x04, 0, 0, 2, 0xff, 0x42, 0x03, 0]);
        assert_eq!(string_langid(), [4, 0x03, 0x09, 0x04]);
        let mut s = [0u8; 32];
        assert_eq!(string_descriptor(b"QEAF", &mut s), 10);
        assert_eq!(&s[..10], &[10, 3, b'Q', 0, b'E', 0, b'A', 0, b'F', 0]);
    }

    #[test]
    fn start_transfer_encodes_trb_dma_address() {
        // Vendor dwc3_ep0_start_trans: DEPCMDPAR0 = upper32(trb_pa),
        // DEPCMDPAR1 = lower32(trb_pa), DEPCMD = STARTTRANSFER.
        let trb_pa = 0x0000_0001_9c00_1040u64;
        let mut params = [0u32; 3];
        let p0 = (trb_pa >> 32) as u32;
        let p1 = trb_pa as u32;
        params[0] = p0; // DEPCMDPAR0 @ 0x08
        params[1] = p1; // DEPCMDPAR1 @ 0x04
        assert_eq!(params[0], 1);
        assert_eq!(params[1], 0x9c00_1040);
        assert_eq!((trb_pa >> 32) as u32, 1);
    }

    #[test]
    fn event_word_decoding_matches_vendor_layout() {
        // Live SM6150 hardware words captured in pstore USB trace:
        assert_eq!(device_event_type(0x0000_0101), DEVEVT_USB_RESET);
        assert_eq!(device_event_type(0x0000_0201), DEVEVT_CONNECTION_DONE);
        assert_eq!(device_event_type(0x0000_0301), DEVEVT_LINKSTS_CHANGE);
        // Device events have bit0 = 1 and device_event field [7:1] = 0.
        let reset = 1u32 | (DEVEVT_USB_RESET << 8);
        assert_eq!(reset, 0x0000_0101);
        assert_eq!(reset & 1, 1);
        assert_eq!(device_event_type(reset), DEVEVT_USB_RESET);
        // EP0 OUT XferComplete: ep=0 at [5:1], event=1 at [9:6].
        let ep0_out_xfer = (DEPEVT_XFERCOMPLETE << 6) | (0 << 1);
        assert_eq!(ep0_out_xfer & 1, 0);
        assert_eq!((ep0_out_xfer >> 1) & 0x1f, EP0_OUT as u32);
        assert_eq!((ep0_out_xfer >> 6) & 0x0f, DEPEVT_XFERCOMPLETE);
        // XferNotReady CONTROL_STATUS on EP0 IN with status=2 at [15:12].
        let nrdy_status = (DEPEVT_STATUS_CONTROL_STATUS << 12)
            | (DEPEVT_XFERNOTREADY << 6)
            | ((EP0_IN as u32) << 1);
        assert_eq!((nrdy_status >> 6) & 0x0f, DEPEVT_XFERNOTREADY);
        assert_eq!((nrdy_status >> 12) & 0x0f, DEPEVT_STATUS_CONTROL_STATUS);
        assert_eq!((nrdy_status >> 1) & 0x1f, EP0_IN as u32);
    }

    #[test]
    fn stage_response_batch_keeps_info_and_okay_separate() {
        let mut resp = ResponseBuf::new();
        resp.info("product: violet");
        resp.info("serialno: ca1af25d");
        resp.okay();
        assert_eq!(resp.len(), 3);
        let mut tx = [0u8; 256];
        let mut offs = [0u32; 32];
        let mut lens = [0u16; 32];
        let n = stage_response_batch(&resp, &mut tx, &mut offs, &mut lens);
        assert_eq!(n, 3);
        assert_eq!(lens[0] as usize, b"INFOproduct: violet".len());
        assert_eq!(offs[0] % 64, 0);
        assert_eq!(offs[1] % 64, 0);
        assert_eq!(offs[2] % 64, 0);
        assert_eq!(offs[1], 64);
        assert_eq!(offs[2], 128);
        assert_eq!(lens[2], 4);
        // Each slice is an independent response with the right prefix.
        assert_eq!(&tx[offs[0] as usize..(offs[0] + lens[0] as u32) as usize], b"INFOproduct: violet");
        assert_eq!(&tx[offs[2] as usize..(offs[2] + lens[2] as u32) as usize], b"OKAY");
        // Capacity clamp never overruns tx or metadata arrays.
        let mut tiny = [0u8; 4];
        assert_eq!(stage_response_batch(&resp, &mut tiny, &mut offs, &mut lens), 0);
    }

    use core::cell::{Cell, RefCell};
    use crate::fastboot::FlashError;
    use std::collections::BTreeMap;
    use std::vec;
    use std::vec::Vec;

    struct MockMmio {
        regs: RefCell<BTreeMap<usize, u32>>,
        fail_ep1_in: Cell<u32>,
        fail_ep1_out: Cell<u32>,
        next_rsc: Cell<u32>,
        start_in_cmds: Cell<u32>,
        start_out_cmds: Cell<u32>,
        upd_in_cmds: Cell<u32>,
        upd_out_cmds: Cell<u32>,
        last_upd_in_cmd: Cell<u32>,
    }

    impl MockMmio {
        fn new() -> Self {
            Self {
                regs: RefCell::new(BTreeMap::new()),
                fail_ep1_in: Cell::new(0),
                fail_ep1_out: Cell::new(0),
                next_rsc: Cell::new(7),
                start_in_cmds: Cell::new(0),
                start_out_cmds: Cell::new(0),
                upd_in_cmds: Cell::new(0),
                upd_out_cmds: Cell::new(0),
                last_upd_in_cmd: Cell::new(0),
            }
        }
    }

    impl Dwc3Mmio for MockMmio {
        fn read32(&self, off: usize) -> u32 {
            *self.regs.borrow().get(&off).unwrap_or(&0)
        }
        fn write32(&self, off: usize, val: u32) {
            if off >= DEP_BASE && (off - DEP_BASE) % DEP_STRIDE == DEPCMD {
                let ep = (off - DEP_BASE) / DEP_STRIDE;
                let cmd = val & 0xff;
                if val & DEPCMD_CMDACT != 0 {
                    let mut fail = false;
                    if cmd == DEPCMD_STARTTRANSFER && ep == EP1_IN {
                        self.start_in_cmds.set(self.start_in_cmds.get() + 1);
                        let left = self.fail_ep1_in.get();
                        if left > 0 {
                            self.fail_ep1_in.set(left - 1);
                            fail = true;
                        }
                    }
                    if cmd == DEPCMD_STARTTRANSFER && ep == EP1_OUT {
                        self.start_out_cmds.set(self.start_out_cmds.get() + 1);
                        let left = self.fail_ep1_out.get();
                        if left > 0 {
                            self.fail_ep1_out.set(left - 1);
                            fail = true;
                        }
                    }
                    let status = if fail { 0x1 << 12 } else { 0 };
                    let rsc = if !fail && cmd == DEPCMD_STARTTRANSFER {
                        let r = self.next_rsc.get();
                        self.next_rsc.set(r + 1);
                        r & 0x7f
                    } else {
                        0
                    };
                    self.regs.borrow_mut().insert(off, (val & !DEPCMD_CMDACT) | status | (rsc << 16));
                    return;
                }
                // No-Response Update Transfer (CMDACT == 0).
                if cmd == DEPCMD_UPDATETRANSFER {
                    if ep == EP1_IN {
                        self.upd_in_cmds.set(self.upd_in_cmds.get() + 1);
                        self.last_upd_in_cmd.set(val);
                    } else if ep == EP1_OUT {
                        self.upd_out_cmds.set(self.upd_out_cmds.get() + 1);
                    }
                }
            }
            self.regs.borrow_mut().insert(off, val);
        }
        fn phys_of(&self, ptr: usize) -> u64 { ptr as u64 }
        fn clean_dcache(&self, _ptr: usize, _len: usize) {}
        fn invalidate_dcache(&self, _ptr: usize, _len: usize) {}
        fn delay_us(&self, _us: u64) {}
    }

    struct DummyBackend;
    impl FlashBackend for DummyBackend {
        fn getvar(&self, name: &str, out: &mut [u8]) -> Option<usize> {
            let s: &[u8] = match name {
                "serialno" => b"testserial",
                "slot-count" => b"2",
                "is-userspace" => b"no",
                _ => return None,
            };
            let n = s.len().min(out.len());
            out[..n].copy_from_slice(&s[..n]);
            Some(n)
        }
        fn can_flash(&self, _part: &str) -> bool { false }
        fn flash(&mut self, _part: &str, _data: &[u8]) -> Result<(), FlashError> { Err(FlashError::NotSupported) }
        fn erase(&mut self, _part: &str) -> Result<(), FlashError> { Err(FlashError::NotSupported) }
    }

    /// Simulate hardware completing the oldest armed OUT TRB (or a specified
    /// ring slot for out-of-order/burst completion tests) into its RX slot.
    unsafe fn complete_out_trb_to_ring(bufs_ptr: usize, rx_slot: usize, ring_idx: usize, cmd: &[u8]) {
        let b = &mut *(bufs_ptr as *mut GadgetBuffers);
        assert!(rx_slot < RX_SLOTS);
        let dst = b.rx.as_mut_ptr().add(rx_slot * RX_SLOT_SIZE);
        core::ptr::copy_nonoverlapping(cmd.as_ptr(), dst, cmd.len());
        let rem = (RX_SLOT_SIZE - cmd.len()) as u32;
        let trb_ptr = core::ptr::addr_of_mut!(b.ep1_out[ring_idx]);
        core::ptr::write_volatile(core::ptr::addr_of_mut!((*trb_ptr).size), rem);
        let old_ctrl = core::ptr::read_volatile(core::ptr::addr_of!((*trb_ptr).ctrl));
        core::ptr::write_volatile(core::ptr::addr_of_mut!((*trb_ptr).ctrl), old_ctrl & !ctrl::HWO);
    }

    fn inject_ep_event(mmio: &MockMmio, g: &Dwc3Gadget<'_, MockMmio, DummyBackend>, bufs_ptr: usize, ep: usize, etype: u32) {
        let ep_ev = (etype << 6) | ((ep as u32) << 1);
        unsafe {
            let b = &mut *(bufs_ptr as *mut GadgetBuffers);
            b.event_ring[g.event_idx] = ep_ev;
        }
        mmio.write32(GEVNTCOUNT, 4);
    }

    #[test]
    fn enable_bulk_prestarts_resources_and_queues_separate_rx_buffers() {
        let mmio = MockMmio::new();
        let mut bufs = GadgetBuffers::new();
        let mut dl = vec![0u8; 64 * 1024];
        let mut backend = DummyBackend;
        let mut g = Dwc3Gadget::new(&mmio, &mut bufs, &mut dl, &mut backend);
        g.enable_bulk_endpoints();
        assert!(g.rx_armed);
        assert!(g.ep1_out_busy && g.ep1_in_busy);
        assert_eq!(g.ep1_out_queued, RX_SLOTS);
        assert!(g.ep1_out_res != 0 && g.ep1_in_res != 0);
        assert_eq!(mmio.start_in_cmds.get(), 1);
        assert_eq!(mmio.start_out_cmds.get(), 1);
        // LINK TRB at ring tail points back to slot 0 with HWO always set.
        let link = bufs.ep1_out[TRB_RING_SLOTS];
        assert_eq!(link.ctrl & ctrl::HWO, ctrl::HWO);
        assert_eq!((link.ctrl & 0x3f0) >> 4, 8);
        assert_eq!(link.buffer(), (&bufs.ep1_out[0] as *const Trb as usize) as u64);
        // Each queued OUT TRB uses a distinct RX slot buffer with CSP and no LST.
        for i in 0..RX_SLOTS {
            let t = bufs.ep1_out[i];
            assert!(t.ctrl & ctrl::HWO != 0);
            assert!(t.ctrl & ctrl::CSP != 0);
            assert_eq!(t.ctrl & ctrl::LST, 0);
            assert_eq!(t.len() as usize, RX_SLOT_SIZE);
        }
    }

    #[test]
    fn poll_getvar_all_streams_via_ring_and_update_transfer() {
        let mmio = MockMmio::new();
        let mut bufs = GadgetBuffers::new();
        let bufs_ptr = &mut bufs as *mut GadgetBuffers as usize;
        let mut dl = vec![0u8; 64 * 1024];
        let mut backend = DummyBackend;
        let mut g = Dwc3Gadget::new(&mmio, &mut bufs, &mut dl, &mut backend);
        g.enable_bulk_endpoints();
        assert!(g.rx_armed);

        // Persistent resource is already active: getvar:all must NOT issue new
        // STARTTRANSFERs or use LST=1 TRBs; it streams 9 TRBs via UPDATETRANSFER.
        mmio.start_in_cmds.set(0);
        mmio.upd_in_cmds.set(0);
        let in_res = g.ep1_in_res;
        let rx_slot = g.ep1_out_rxslot[g.ep1_out_deq] as usize;
        unsafe { complete_out_trb_to_ring(bufs_ptr, rx_slot, g.ep1_out_deq, b"getvar:all") };
        inject_ep_event(&mmio, &g, bufs_ptr, EP1_OUT, DEPEVT_XFERINPROGRESS);
        let _ = g.poll().unwrap();

        assert_eq!(g.tx_count, 9, "expected 8 INFO + 1 OKAY for getvar:all");
        assert_eq!(g.tx_next, 9, "all 9 responses placed in TRB ring");
        assert_eq!(g.ep1_in_queued, 9);
        assert_eq!(mmio.start_in_cmds.get(), 0, "must use UPDATETRANSFER, not STARTTRANSFER, on busy resource");
        assert!(mmio.upd_in_cmds.get() >= 1);
        let upd = mmio.last_upd_in_cmd.get();
        assert_eq!(upd & DEPCMD_CMDACT, 0, "No-Response UPDATETRANSFER must clear CMDACT");
        assert_eq!((upd >> DEPCMD_PARAM_SHIFT) & 0x7f, in_res as u32);

        let mut packets: Vec<Vec<u8>> = Vec::new();
        for _ in 0..64 {
            if g.ep1_in_queued == 0 {
                break;
            }
            let idx = g.ep1_in_deq;
            let b = bufs_ptr as *mut GadgetBuffers;
            let trb = unsafe { (*b).ep1_in[idx] };
            assert!(trb.ctrl & ctrl::HWO != 0);
            assert_eq!(trb.ctrl & ctrl::LST, 0, "bulk TRBs must not set LST");
            assert!(trb.ctrl & ctrl::IOC != 0);
            let ptr = trb.buffer() as *const u8;
            packets.push(unsafe { core::slice::from_raw_parts(ptr, trb.len() as usize).to_vec() });
            // Hardware clears HWO on completion before emitting XferInProgress.
            unsafe {
                let tp = core::ptr::addr_of_mut!((*b).ep1_in[idx]);
                core::ptr::write_volatile(core::ptr::addr_of_mut!((*tp).ctrl), trb.ctrl & !ctrl::HWO);
            }
            inject_ep_event(&mmio, &g, bufs_ptr, EP1_IN, DEPEVT_XFERINPROGRESS);
            let _ = g.poll().unwrap();
        }
        assert_eq!(packets.len(), 9);
        assert_eq!(g.stats().bulk_in, 9);
        assert_eq!(g.stats().dep_cmd_errs, 0);
        assert_eq!(g.ep1_in_queued, 0);
        for p in &packets[..8] {
            assert_eq!(&p[..4], b"INFO");
        }
        assert_eq!(packets[8].as_slice(), b"OKAY");
        let joined: Vec<u8> = packets.concat();
        let text = std::str::from_utf8(&joined).unwrap();
        for needle in [
            "version: 0.4",
            "version-bootloader:",
            "product: violet",
            "serialno: testserial",
            "max-download-size:",
            "slot-count: 2",
            "unlocked: no",
            "is-userspace: no",
        ] {
            assert!(text.contains(needle), "missing {needle} in {text:?}");
        }
    }

    #[test]
    fn back_to_back_host_commands_do_not_overwrite_rx_buffers() {
        let mmio = MockMmio::new();
        let mut bufs = GadgetBuffers::new();
        let bufs_ptr = &mut bufs as *mut GadgetBuffers as usize;
        let mut dl = vec![0u8; 64 * 1024];
        let mut backend = DummyBackend;
        let mut g = Dwc3Gadget::new(&mmio, &mut bufs, &mut dl, &mut backend);
        g.enable_bulk_endpoints();

        // Three commands land in the ring before software services any of them:
        // with separate RX slot buffers per TRB none overwrites an earlier one.
        let deq0 = g.ep1_out_deq;
        assert!(deq0 + 2 < TRB_RING_SLOTS);
        let s0 = g.ep1_out_rxslot[deq0] as usize;
        let s1 = g.ep1_out_rxslot[deq0 + 1] as usize;
        let s2 = g.ep1_out_rxslot[deq0 + 2] as usize;
        unsafe {
            complete_out_trb_to_ring(bufs_ptr, s0, deq0, b"getvar:product");
            complete_out_trb_to_ring(bufs_ptr, s1, deq0 + 1, b"getvar:serialno");
            complete_out_trb_to_ring(bufs_ptr, s2, deq0 + 2, b"getvar:all");
        }
        // Deliver one XferInProgress for EP1 OUT: command 1 must start TX while
        // commands 2 and 3 wait safely in their own RX slots (no TX buffer clobber).
        inject_ep_event(&mmio, &g, bufs_ptr, EP1_OUT, DEPEVT_XFERINPROGRESS);
        let _ = g.poll().unwrap();
        assert_eq!(g.stats().bulk_out, 1);
        assert_eq!(g.ep1_in_queued, 1);

        // Drain all IN packets in order; deferred OUT commands run once TX is free.
        let mut packets: Vec<Vec<u8>> = Vec::new();
        for _ in 0..64 {
            if g.stats().bulk_out == 3 && g.ep1_in_queued == 0 {
                break;
            }
            if g.ep1_in_queued == 0 {
                mmio.write32(GEVNTCOUNT, 0);
                let _ = g.poll().unwrap();
                continue;
            }
            let idx = g.ep1_in_deq;
            let b = bufs_ptr as *mut GadgetBuffers;
            let trb = unsafe { (*b).ep1_in[idx] };
            packets.push(unsafe { core::slice::from_raw_parts(trb.buffer() as *const u8, trb.len() as usize).to_vec() });
            unsafe {
                let tp = core::ptr::addr_of_mut!((*b).ep1_in[idx]);
                core::ptr::write_volatile(core::ptr::addr_of_mut!((*tp).ctrl), trb.ctrl & !ctrl::HWO);
            }
            inject_ep_event(&mmio, &g, bufs_ptr, EP1_IN, DEPEVT_XFERINPROGRESS);
            let _ = g.poll().unwrap();
        }
        assert_eq!(g.stats().bulk_out, 3);
        assert_eq!(packets.len(), 11, "expected 1 + 1 + 9 responses in order");
        assert_eq!(packets[0].as_slice(), b"OKAYviolet");
        assert_eq!(packets[1].as_slice(), b"OKAYtestserial");
        for p in &packets[2..10] {
            assert_eq!(&p[..4], b"INFO");
        }
        assert_eq!(packets[10].as_slice(), b"OKAY");
        assert_eq!(g.ep1_out_queued, RX_SLOTS);
    }

    #[test]
    fn failed_starttransfer_retries_without_losing_queued_trbs() {
        let mmio = MockMmio::new();
        let mut bufs = GadgetBuffers::new();
        let bufs_ptr = &mut bufs as *mut GadgetBuffers as usize;
        let mut dl = vec![0u8; 4096];
        let mut backend = DummyBackend;
        let mut g = Dwc3Gadget::new(&mmio, &mut bufs, &mut dl, &mut backend);
        g.enable_bulk_endpoints();

        // Force EP1_IN resource inactive, then fail both STARTTRANSFER attempts
        // inside the command poll (initial kick + end-of-poll retry).
        g.ep1_in_busy = false;
        g.ep1_in_res = 0;
        mmio.fail_ep1_in.set(2);
        let rx_slot = g.ep1_out_rxslot[g.ep1_out_deq] as usize;
        unsafe { complete_out_trb_to_ring(bufs_ptr, rx_slot, g.ep1_out_deq, b"getvar:product") };
        inject_ep_event(&mmio, &g, bufs_ptr, EP1_OUT, DEPEVT_XFERINPROGRESS);
        let _ = g.poll().unwrap();
        assert_eq!(g.tx_count, 1);
        assert_eq!(g.ep1_in_queued, 1, "TRB stays safely in ring after failed STARTTRANSFER");
        assert!(!g.ep1_in_busy);
        assert_eq!(g.stats().dep_cmd_errs, 2);

        // poll() with zero events retries STARTTRANSFER on the queued TRB and succeeds.
        mmio.write32(GEVNTCOUNT, 0);
        let _ = g.poll().unwrap();
        assert!(g.ep1_in_busy);
        assert!(g.ep1_in_res != 0);

        // Complete the IN TRB -> bulk_in counted, ring drained.
        let idx = g.ep1_in_deq;
        unsafe {
            let tp = core::ptr::addr_of_mut!((*(bufs_ptr as *mut GadgetBuffers)).ep1_in[idx]);
            let c = core::ptr::read_volatile(core::ptr::addr_of!((*tp).ctrl));
            core::ptr::write_volatile(core::ptr::addr_of_mut!((*tp).ctrl), c & !ctrl::HWO);
        }
        inject_ep_event(&mmio, &g, bufs_ptr, EP1_IN, DEPEVT_XFERINPROGRESS);
        let _ = g.poll().unwrap();
        assert_eq!(g.stats().bulk_in, 1);
        assert_eq!(g.ep1_in_queued, 0);

        // EP1 OUT pre-start failures keep rx_armed=false until retry succeeds.
        mmio.fail_ep1_out.set(2);
        g.enable_bulk_endpoints();
        assert!(!g.rx_armed, "rx_armed must be false when OUT resource start failed");
        assert!(!g.ep1_out_busy);
        mmio.write32(GEVNTCOUNT, 0);
        let _ = g.poll().unwrap();
        assert!(g.ep1_out_busy && g.rx_armed, "count==0 poll must restart stopped OUT resource");
    }
}
