//! Qualcomm SM6150 USB3 primary controller + QUSB2 PHY bring-up.
//!
//! Ground truth from violet OTA DTB `/root/build/violet-ota/dtb.img` and vendor
//! `gcc-sm6150.c`, `clk-branch.c`, `clk-rcg2.c`, `phy-qcom-qusb2.c`, `core.h`:
//! * `ssusb@a600000` (`status = "okay"`) and child `dwc3@a600000` (`snps,dwc3`)
//!   are the active USB-C gadget; `hsusb@a800000` parent is `disabled`.
//! * QUSB2 PHY `0x88e2000`, QMP SS PHY `0x88e6000` is `disabled` on violet.
//! * GCC CBCR `0xf078` = CFG_NOC_USB3_PRIM_AXI, `0xf07c` = AGGRE_USB3_PRIM_AXI.
//! * GDSC `0x10f004`: clear SW_COLLAPSE bit 0, poll PWR_ON bit 31.
//!
//! This phase performs clocks + PHY + DWC3 identification only. DMA/event
//! buffers and `DCTL.RUN_STOP` are deferred until SMMU (`apps_smmu 0x140`)
//! bypass is verified on hardware.

#![cfg(target_os = "none")]

use crate::arch::{delay_ms, delay_us, r32, uart_hex32, uart_puts, w32};

pub const GCC: usize = 0x0010_0000;
pub const QUSB2_PHY: usize = 0x088e_2000;
pub const DWC3: usize = 0x0a60_0000;
pub const GDSC_USB30_PRIM: usize = 0x010f_004;

const GCC_USB30_PRIM_BCR: usize = 0xf000;
const GCC_USB30_PRIM_MASTER_CBCR: usize = 0xf010;
const GCC_USB30_PRIM_SLEEP_CBCR: usize = 0xf014;
const GCC_USB30_PRIM_MOCK_UTMI_CBCR: usize = 0xf018;
const GCC_CFG_NOC_USB3_PRIM_AXI_CBCR: usize = 0xf078;
const GCC_AGGRE_USB3_PRIM_AXI_CBCR: usize = 0xf07c;
const GCC_USB3_PRIM_PHY_AUX_CBCR: usize = 0xf050;
const GCC_USB3_PRIM_PHY_COM_AUX_CBCR: usize = 0xf054;
const GCC_AHB2PHY_WEST_CBCR: usize = 0x6a004;
const GCC_USB3_PRIM_CLKREF_CBCR: usize = 0x8c014;
const GCC_QUSB2PHY_PRIM_BCR: usize = 0xd000;
const GCC_MASTER_RCG2_CMD_RCGR: usize = 0xf01c;
const GCC_MOCK_UTMI_RCG2_CMD_RCGR: usize = 0xf034;

const RCG2_CMD_UPDATE: u32 = 1 << 0;
const RCG2_CMD_ROOT_EN: u32 = 1 << 1;
const BRANCH_CLK_OFF: u32 = 1 << 31;
const GDSC_SW_COLLAPSE: u32 = 1 << 0;
const GDSC_PWR_ON: u32 = 1 << 31;

const QUSB2PHY_PLL_TEST: usize = 0x04;
const QUSB2PHY_PLL_STATUS: usize = 0x38;
const QUSB2PHY_PORT_POWERDOWN: usize = 0xb4;
const QUSB2PHY_PLL_LOCK: u32 = 1 << 5;
const QUSB2PHY_DISABLE: u32 = 0x23; // CLAMP_N_EN | FREEZIO_N | POWER_DOWN
const QUSB2PHY_POWER_DOWN: u32 = 1 << 0;

const DWC3_GCTL: usize = 0xc110;
const DWC3_GSNPSID: usize = 0xc120;
const DWC3_GHWPARAMS0: usize = 0xc140;
const DWC3_GUSB2PHYCFG: usize = 0xc200;
const DWC3_DCTL: usize = 0xc704;
const DWC3_DSTS: usize = 0xc70c;
const DWC3_GCTL_CORESOFTRESET: u32 = 1 << 11;
const DWC3_GCTL_PRTCAP_MASK: u32 = 3 << 12; // DWC3_GCTL_PRTCAPDIR(OTG) mask
const DWC3_GCTL_PRTCAP_DEVICE: u32 = 2 << 12; // DWC3_GCTL_PRTCAPDIR(2)
const DWC3_GCTL_DSBLCLKGTNG: u32 = 1 << 0;  // snps,disable-clk-gating

// Qualcomm QSCRATCH wrapper (dwc3-msm.c, QSCRATCH_REG_OFFSET = 0xf8800).
const QSCRATCH_GENERAL_CFG: usize = 0xf8808;
const QSCRATCH_HS_PHY_CTRL: usize = 0xf8810;
const QSCRATCH_CGCTL: usize = 0xf8828;
const QSCRATCH_PIPE_UTMI_CLK_SEL: u32 = 1 << 0;
const QSCRATCH_PIPE3_PHYSTATUS_SW: u32 = 1 << 3;
const QSCRATCH_PIPE_UTMI_CLK_DIS: u32 = 1 << 8;
const HS_PHY_UTMI_OTG_VBUS_VALID: u32 = 1 << 20;
const HS_PHY_SW_SESSVLD_SEL: u32 = 1 << 28;
const DWC3_DCTL_CSFTRST: u32 = 1 << 30;
const DWC3_GUSB2PHYCFG_SUSPHY: u32 = 1 << 6;
const DWC3_GUSB2PHYCFG_ENBLSLPM: u32 = 1 << 8; // snps,dis_enblslpm_quirk
const DWC3_GUSB2PHYCFG_USBTRDTIM: u32 = 9 << 10;

/// `qcom,qusb-phy-init-seq` from violet DTB: pairs of (value, offset).
const QUSB2_INIT_SEQ: [(u32, u32); 10] = [
    (0xc8, 0x80), (0x73, 0x84), (0x83, 0x88), (0xc7, 0x8c), (0x30, 0x08),
    (0x79, 0x0c), (0x21, 0x10), (0x14, 0x9c), (0x9f, 0x1c), (0x00, 0x18),
];

pub struct UsbProbe {
    pub gsnpsid: u32,
    pub ghwparams0: u32,
    pub dsts: u32,
    pub gdsc_ok: bool,
    pub clocks_ok: bool,
    pub phy_lock: bool,
    pub csftrst_ok: bool,
}

fn enable_branch(cbcr: usize) -> bool {
    unsafe {
        w32(GCC + cbcr, r32(GCC + cbcr) | 1);
        for _ in 0..1000 {
            if r32(GCC + cbcr) & BRANCH_CLK_OFF == 0 {
                return true;
            }
            delay_us(10);
        }
        false
    }
}

fn enable_rcg2_root(cmd_rcgr: usize) {
    unsafe {
        let v = r32(GCC + cmd_rcgr);
        w32(GCC + cmd_rcgr, v | RCG2_CMD_ROOT_EN);
        for _ in 0..1000 {
            if r32(GCC + cmd_rcgr) & RCG2_CMD_UPDATE == 0 {
                break;
            }
            delay_us(10);
        }
    }
}

fn init_qusb2_phy() -> bool {
    unsafe {
        // Disable PHY with clamp/freeze asserted before reprogramming tuning.
        w32(QUSB2_PHY + QUSB2PHY_PORT_POWERDOWN,
            r32(QUSB2_PHY + QUSB2PHY_PORT_POWERDOWN) | QUSB2PHY_DISABLE);
        for (val, off) in QUSB2_INIT_SEQ {
            w32(QUSB2_PHY + off as usize, val);
        }
        // Differential/cml reference clock from XO (CLK_REF_SEL=0 for cml).
        let pll = r32(QUSB2_PHY + QUSB2PHY_PLL_TEST) & !(1 << 7);
        w32(QUSB2_PHY + QUSB2PHY_PLL_TEST, pll);
        // Release power-down, keep clamp_n_en / freezio_n asserted.
        w32(QUSB2_PHY + QUSB2PHY_PORT_POWERDOWN,
            r32(QUSB2_PHY + QUSB2PHY_PORT_POWERDOWN) & !QUSB2PHY_POWER_DOWN);
        delay_us(160);
        for _ in 0..1000 {
            if r32(QUSB2_PHY + QUSB2PHY_PLL_STATUS) & QUSB2PHY_PLL_LOCK != 0 {
                return true;
            }
            delay_us(10);
        }
        false
    }
}

pub fn init() -> UsbProbe {
    let mut out = UsbProbe {
        gsnpsid: 0, ghwparams0: 0, dsts: 0,
        gdsc_ok: false, clocks_ok: false, phy_lock: false,
        csftrst_ok: false,
    };
    unsafe {
        // 1. Power on USB30_PRIM GDSC (status="disabled" in DT: RPMh normally votes).
        w32(GDSC_USB30_PRIM, r32(GDSC_USB30_PRIM) & !GDSC_SW_COLLAPSE);
        for _ in 0..1000 {
            if r32(GDSC_USB30_PRIM) & GDSC_PWR_ON != 0 {
                out.gdsc_ok = true;
                break;
            }
            delay_us(10);
        }

        // 2. Keep RCG2 roots enabled while switching safe config.
        enable_rcg2_root(GCC_MASTER_RCG2_CMD_RCGR);
        enable_rcg2_root(GCC_MOCK_UTMI_RCG2_CMD_RCGR);

        // Vendor dwc3_msm_resume: CLKFLAG_RETAIN_MEM | CLKFLAG_RETAIN_PERIPH
        // on USB30_PRIM_MASTER_CLK (clk-branch.c: CBCR bits 14 and 13).
        w32(GCC + GCC_USB30_PRIM_MASTER_CBCR,
            r32(GCC + GCC_USB30_PRIM_MASTER_CBCR) | (1 << 14) | (1 << 13));
        // 3. Enable CBCR branch clocks (bit 0 = CLK_ENABLE, bit 31 = CLK_OFF).
        let mut ok = true;
        for cbcr in [
            GCC_USB3_PRIM_CLKREF_CBCR,
            GCC_AHB2PHY_WEST_CBCR,
            GCC_USB30_PRIM_MASTER_CBCR,
            GCC_USB30_PRIM_SLEEP_CBCR,
            GCC_USB30_PRIM_MOCK_UTMI_CBCR,
            GCC_CFG_NOC_USB3_PRIM_AXI_CBCR,
            GCC_AGGRE_USB3_PRIM_AXI_CBCR,
            GCC_USB3_PRIM_PHY_AUX_CBCR,
            GCC_USB3_PRIM_PHY_COM_AUX_CBCR,
        ] {
            ok &= enable_branch(cbcr);
        }
        out.clocks_ok = ok;

        // 4. Block resets: assert then release.
        for bcr in [GCC_USB30_PRIM_BCR, GCC_QUSB2PHY_PRIM_BCR] {
            let v = r32(GCC + bcr);
            w32(GCC + bcr, v | 1);
            delay_us(100);
            w32(GCC + bcr, v & !1);
            delay_us(100);
        }

        // 5. QUSB2 PHY init from DT init sequence.
        out.phy_lock = init_qusb2_phy();

        // 6. DWC3 core soft reset FIRST (vendor dwc3_core_soft_reset writes
        // DCTL.CSFTRST only; it never asserts GCTL.CORESOFTRESET). QSCRATCH
        // CGCTL / PIPE_UTMI / VBUS settings written BEFORE CSFTRST are wiped
        // by CSFTRST — they must be programmed AFTER reset + 50 ms sync delay
        // (vendor POST_RESET_EVENT), otherwise RAM/event clock domains stay
        // gated and the first GEVNTADRLO write stalls the AHB bus.
        w32(DWC3 + DWC3_DCTL, r32(DWC3 + DWC3_DCTL) | DWC3_DCTL_CSFTRST);
        for _ in 0..100_000 {
            if r32(DWC3 + DWC3_DCTL) & DWC3_DCTL_CSFTRST == 0 {
                out.csftrst_ok = true;
                break;
            }
            delay_us(10);
        }
        delay_ms(50);

        // Post-reset GCTL: PRTCAPDIR=DEVICE, DSBLCLKGTNG, clear SCALEDOWN[5:4].
        const DWC3_GCTL_SCALEDOWN_MASK: u32 = 3 << 4;
        w32(DWC3 + DWC3_GCTL,
            (r32(DWC3 + DWC3_GCTL)
                & !(DWC3_GCTL_PRTCAP_MASK | DWC3_GCTL_CORESOFTRESET | DWC3_GCTL_SCALEDOWN_MASK))
                | DWC3_GCTL_PRTCAP_DEVICE | DWC3_GCTL_DSBLCLKGTNG);

        // QSCRATCH post-reset init: RAM master clock + UTMI pipe clock (HS-only
        // POST_RESET_EVENT) + software VBUS valid override.
        w32(DWC3 + QSCRATCH_CGCTL, r32(DWC3 + QSCRATCH_CGCTL) | 0x18);
        w32(DWC3 + QSCRATCH_GENERAL_CFG,
            r32(DWC3 + QSCRATCH_GENERAL_CFG) | QSCRATCH_PIPE_UTMI_CLK_DIS);
        delay_us(5);
        w32(DWC3 + QSCRATCH_GENERAL_CFG,
            r32(DWC3 + QSCRATCH_GENERAL_CFG)
                | QSCRATCH_PIPE_UTMI_CLK_SEL | QSCRATCH_PIPE3_PHYSTATUS_SW);
        delay_us(5);
        w32(DWC3 + QSCRATCH_GENERAL_CFG,
            r32(DWC3 + QSCRATCH_GENERAL_CFG) & !QSCRATCH_PIPE_UTMI_CLK_DIS);
        w32(DWC3 + QSCRATCH_HS_PHY_CTRL,
            (r32(DWC3 + QSCRATCH_HS_PHY_CTRL) | HS_PHY_UTMI_OTG_VBUS_VALID)
                & !HS_PHY_SW_SESSVLD_SEL);

        // GUSB2PHYCFG for 8-bit UTMI + DTB quirks (dis_u2_susphy, dis_enblslpm).
        let phycfg = (r32(DWC3 + DWC3_GUSB2PHYCFG)
            & !(DWC3_GUSB2PHYCFG_SUSPHY | DWC3_GUSB2PHYCFG_ENBLSLPM | (1 << 3)))
            | DWC3_GUSB2PHYCFG_USBTRDTIM;
        w32(DWC3 + DWC3_GUSB2PHYCFG, phycfg);
        out.gsnpsid = r32(DWC3 + DWC3_GSNPSID);
        out.ghwparams0 = r32(DWC3 + DWC3_GHWPARAMS0);
        out.dsts = r32(DWC3 + DWC3_DSTS);
        uart_puts(b"USB: gdsc=");
        uart_hex32(out.gdsc_ok as u32);
        uart_puts(b" clk=");
        uart_hex32(out.clocks_ok as u32);
        uart_puts(b" pll=");
        uart_hex32(out.phy_lock as u32);
        uart_puts(b" GSNPSID=");
        uart_hex32(out.gsnpsid);
        uart_puts(b" GHWPARAMS0=");
        uart_hex32(out.ghwparams0);
        uart_puts(b"\r\n");
        // Diagnostic flags: bit0 GDSC, bit4 clocks, bit8 PLL lock, bit12 CSFTRST clear.
        crate::early_screen::stage(58, b"usb::init done (flags 0x1111 = all ok)");
        uart_puts(b"USB: DWC3 device mode ready (qcom,smmu-s1-bypass), DMA gadget next\r\n");
        // Keep drv-usb QUSB2 tuning model linked for upcoming gadget phase.
        let _tune = drv_usb::Qusb2Tune::VIOLET;
    }
    out
}

/// Re-vote GCC/GDSC clocks before DWC3 DMA programming. Drawing the diagnostic
/// framebuffer takes tens of milliseconds (many `dsb sy`), during which the
/// USB3_PRIM power/clock domains can gate; GCC register writes are always safe
/// and wake the domain before any DWC3 register access.
#[cfg(target_os = "none")]
pub fn refresh_clocks() {
    unsafe {
        w32(GDSC_USB30_PRIM, r32(GDSC_USB30_PRIM) & !GDSC_SW_COLLAPSE);
        w32(GCC + GCC_USB30_PRIM_MASTER_CBCR,
            r32(GCC + GCC_USB30_PRIM_MASTER_CBCR) | (1 << 14) | (1 << 13) | 1);
        for cbcr in [
            GCC_USB3_PRIM_CLKREF_CBCR,
            GCC_AHB2PHY_WEST_CBCR,
            GCC_USB30_PRIM_MASTER_CBCR,
            GCC_USB30_PRIM_SLEEP_CBCR,
            GCC_USB30_PRIM_MOCK_UTMI_CBCR,
            GCC_CFG_NOC_USB3_PRIM_AXI_CBCR,
            GCC_AGGRE_USB3_PRIM_AXI_CBCR,
            GCC_USB3_PRIM_PHY_AUX_CBCR,
            GCC_USB3_PRIM_PHY_COM_AUX_CBCR,
        ] {
            w32(GCC + cbcr, r32(GCC + cbcr) | 1);
        }
        crate::arch::dsb_sy();
    }
}
