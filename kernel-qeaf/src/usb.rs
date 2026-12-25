//! USB bring-up for kernel QEAF (SM6150 / Redmi Note 7 Pro).
//!
//! Step B1: gate the USB30 prim clocks, release the block reset, then probe
//! the Synopsys DWC3 core to confirm it answers on MMIO. The gadget side of
//! the driver (GCTL/DCTL, event buffer, TRB ring, EP0 + CDC-ACM) builds on
//! this probe; the numbers it returns are shown on the boot card so progress
//! is visible without a serial cable.
//!
//! Register addresses come from the SM6150 device tree
//! (`arch/arm64/boot/dts/qcom/sm6150-usb.dtsi`) and the upstream GCC/DWC3
//! register maps (`drivers/clk/qcom/gcc-sm6150.c`, `drivers/usb/dwc3/core.h`).

pub const GCC: usize = 0x0010_0000;
pub const QUSB2_PHY: usize = 0x088e_2000;
pub const DWC3: usize = 0x0a60_0000;

const GCC_USB30_PRIM_BCR: usize = 0xf000;
const GCC_USB30_PRIM_MASTER_CLK: usize = 0xf010;
const GCC_USB30_PRIM_SLEEP_CLK: usize = 0xf014;
const GCC_USB30_PRIM_MOCK_UTMI_CLK: usize = 0xf018;
const GCC_AGGRE_USB3_PRIM_AXI_CLK: usize = 0xf078;
const GCC_CFG_NOC_USB3_PRIM_AXI_CLK: usize = 0xf07c;
const GCC_USB3_PRIM_CLKREF_CLK: usize = 0x8c014;

const DWC3_GCTL: usize = 0xc110;
const DWC3_GSNPSID: usize = 0xc120;
const DWC3_GHWPARAMS0: usize = 0xc140;
const DWC3_DCTL: usize = 0xc704;
const DWC3_DALEPENA: usize = 0xc720;

const DWC3_DCTL_CSFTRST: u32 = 1 << 30;
const DWC3_DCTL_RUN_STOP: u32 = 1 << 31;
const DWC3_GCTL_CORESOFTRESET: u32 = 1 << 11;
const DWC3_GCTL_PRTCAPDIR_GADGET: u32 = 1 << 12;
const DWC3_GCTL_PRTCAPDIR_DRD: u32 = 1 << 13;

#[inline(always)]
pub unsafe fn r32(addr: usize) -> u32 {
    core::ptr::read_volatile(addr as *const u32)
}

#[inline(always)]
pub unsafe fn w32(addr: usize, v: u32) {
    core::ptr::write_volatile(addr as *mut u32, v);
}

/// Enables the USB30 primary clock branches and releases the block reset.
/// The PLL (GPLL0) is already running from the boot chain, so only the GCC
/// branch gates and the reset line need to be touched.
pub fn clock_init() {
    unsafe {
        for reg in [
            GCC_USB30_PRIM_MASTER_CLK,
            GCC_USB30_PRIM_SLEEP_CLK,
            GCC_USB30_PRIM_MOCK_UTMI_CLK,
            GCC_AGGRE_USB3_PRIM_AXI_CLK,
            GCC_CFG_NOC_USB3_PRIM_AXI_CLK,
            GCC_USB3_PRIM_CLKREF_CLK,
        ] {
            let v = r32(GCC + reg);
            w32(GCC + reg, v | 1);
        }
        // Block reset: assert then release (bit 0 toggles the USB30 prim BCR).
        let bcr = r32(GCC + GCC_USB30_PRIM_BCR);
        w32(GCC + GCC_USB30_PRIM_BCR, bcr | 1);
        w32(GCC + GCC_USB30_PRIM_BCR, bcr & !1);
    }
}

pub struct Probe {
    pub gsnpsid: u32,
    pub ghwparams0: u32,
    pub gctl: u32,
    pub dctl: u32,
}

/// Soft-resets the DWC3 core and reads its identification registers.
pub fn probe() -> Probe {
    unsafe {
        // Core soft reset + gadget-only mode in GCTL.
        let gctl = r32(DWC3 + DWC3_GCTL);
        w32(DWC3 + DWC3_GCTL, gctl | DWC3_GCTL_CORESOFTRESET);
        for _ in 0..100_000 {
            core::arch::asm!("nop");
        }
        w32(DWC3 + DWC3_GCTL,
            (gctl & !DWC3_GCTL_CORESOFTRESET) | DWC3_GCTL_PRTCAPDIR_GADGET);
        for _ in 0..100_000 {
            core::arch::asm!("nop");
        }
        let dctl = r32(DWC3 + DWC3_DCTL);
        // Device controller soft reset, then drop Run/Stop so the core is
        // ready to be configured by the gadget code that follows.
        w32(DWC3 + DWC3_DCTL, dctl | DWC3_DCTL_CSFTRST);
        for _ in 0..100_000 {
            core::arch::asm!("nop");
        }
        w32(DWC3 + DWC3_DCTL, (dctl & !(DWC3_DCTL_CSFTRST | DWC3_DCTL_RUN_STOP)));
        Probe {
            gsnpsid: r32(DWC3 + DWC3_GSNPSID),
            ghwparams0: r32(DWC3 + DWC3_GHWPARAMS0),
            gctl: r32(DWC3 + DWC3_GCTL),
            dctl: r32(DWC3 + DWC3_DCTL),
        }
    }
}

pub fn phy_present() -> bool {
    unsafe { r32(QUSB2_PHY) != 0xffff_ffff }
}
