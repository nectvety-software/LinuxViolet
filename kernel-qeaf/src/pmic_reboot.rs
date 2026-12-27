//! Vendor-exact Qualcomm PMIC PON warm-reset-to-recovery sequence (SM6150 / pm6150).
//!
//! Ground truth: `drivers/power/reset/msm-poweroff.c` (`msm_restart_prepare("recovery")`
//! + `deassert_ps_hold`) and `drivers/input/misc/qpnp-power-on.c`:
//!  * `pm6150` PON at SPMI `sid = 0`, `addr = 0x800` (`ppid = 0x0008`, `qcom,ee = 0`).
//!  * `subtype` (`base+0x05`): live = `0x04` (`PON_GEN2_PRIMARY`). Gen2 with no
//!    `qcom,use-legacy-hard-reset-offset` stores restart reason in
//!    `SOFT_RB_SPARE` (`base+0x8f`) via `GENMASK(7,1)` and `(reason << 1)`, with
//!    `PON_RESTART_REASON_RECOVERY = 1` -> value `0x02`.
//!  * `qpnp_pon_system_pwr_off(PON_POWER_OFF_WARM_RESET)` (`type = 0x01`):
//!    `rst_en_reg` = `PS_HOLD_RST_CTL` (`base+0x5a`) when `pon_ver == GEN1_V1(0)`,
//!    else `PS_HOLD_RST_CTL2` (`base+0x5b`); sequence is clear `RESET_EN` (`0x80`),
//!    500 us delay, set `PS_HOLD_RST_CTL` low nibble (`0x0f`) to `WARM_RESET` (`0x01`),
//!    then set `RESET_EN` (`0x80`) on `rst_en_reg`.
//!  * IMEM `restart_reason` (`0x146aa65c`) = `0x77665502`.
//!  * `deassert_ps_hold()`: SCM `SCM_IO_DEASSERT_PS_HOLD` (`svc=0x9, cmd=2`) then
//!    `__raw_writel(0, pshold-base)` (`0x0c264000`) — PMIC performs a warm reset
//!    (RAM preserved, including `ramoops` at `0xa1600000`) with recovery reason.
//!
//! SPMI transactions match `regmap_spmi_ext` (`reg_bits = 16`, `addr > 0xff` uses
//! `SPMI_CMD_EXT_READL`/`SPMI_CMD_EXT_WRITEL` -> `OP_EXT_READL=1` / `OP_EXT_WRITEL=0`).

pub const PON_BASE_PM6150: u16 = 0x0800;
pub const PON_SID_PM6150: u8 = 0;
pub const IMEM_RESTART_REASON_PHYS: usize = 0x146a_a65c;
pub const IMEM_RESTART_REASON_RECOVERY: u32 = 0x7766_5502;
pub const PSHOLD_BASE_PHYS: usize = 0x0c26_4000;

const PERPH_SUBTYPE: u16 = 0x05;
const REV2: u16 = 0x01;
const SOFT_RB_SPARE: u16 = 0x8f;
const PS_HOLD_RST_CTL: u16 = 0x5a;
const PS_HOLD_RST_CTL2: u16 = 0x5b;

const SUBTYPE_GEN1_PRIMARY: u8 = 0x01;
const SUBTYPE_GEN1_SECONDARY: u8 = 0x02;
const SUBTYPE_GEN2_PRIMARY: u8 = 0x04;
const SUBTYPE_GEN2_SECONDARY: u8 = 0x05;

const RST_EN: u8 = 0x80;
const POFF_MASK: u8 = 0x0f;
const POFF_WARM_RESET: u8 = 0x01;
const PON_RESTART_REASON_RECOVERY: u8 = 0x01;

pub trait PonBus {
    fn read_byte(&mut self, addr: u16) -> Result<u8, u32>;
    fn write_byte(&mut self, addr: u16, val: u8) -> Result<(), u32>;
    fn delay_us(&mut self, _us: u32) {}
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PmicConfigReport {
    pub subtype: u8,
    pub rev2: u8,
    pub orig_spare: u8,
    pub post_spare: u8,
    pub orig_ctl: u8,
    pub post_ctl: u8,
    pub orig_ctl2: u8,
    pub post_ctl2: u8,
}

fn masked_write<B: PonBus>(bus: &mut B, addr: u16, mask: u8, val: u8) -> Result<u8, u32> {
    let old = bus.read_byte(addr)?;
    let new = (old & !mask) | (val & mask);
    bus.write_byte(addr, new)?;
    let verify = bus.read_byte(addr)?;
    if (verify & mask) != (val & mask) {
        return Err(0xe100_0000 | ((addr as u32) << 8) | verify as u32);
    }
    Ok(verify)
}

/// Configure `SOFT_RB_SPARE` restart reason = recovery and `PS_HOLD` power-off
/// type = warm reset. Performs verified read-modify-write steps in vendor order
/// and aborts immediately on any SPMI transport or readback error so we never
/// drop `PS_HOLD` with an unconfigured power-off type.
pub fn configure_recovery_warm_reset<B: PonBus>(
    bus: &mut B,
    pon_base: u16,
) -> Result<PmicConfigReport, u32> {
    let subtype = bus.read_byte(pon_base + PERPH_SUBTYPE)?;
    let rev2 = bus.read_byte(pon_base + REV2)?;
    let is_gen2 = subtype == SUBTYPE_GEN2_PRIMARY || subtype == SUBTYPE_GEN2_SECONDARY;
    let is_gen1 = subtype == SUBTYPE_GEN1_PRIMARY || subtype == SUBTYPE_GEN1_SECONDARY;
    if !is_gen2 && !is_gen1 {
        return Err(0xe001_0000 | subtype as u32);
    }
    // `enum qpnp_pon_version`: GEN1_V1=0, GEN1_V2=1, GEN2=2.
    let pon_ver: u8 = if is_gen1 { if rev2 == 0 { 0 } else { 1 } } else { 2 };
    let rst_en_reg = pon_base + if pon_ver == 0 { PS_HOLD_RST_CTL } else { PS_HOLD_RST_CTL2 };

    // 1. qpnp_pon_set_restart_reason(PON_RESTART_REASON_RECOVERY), store-hard-reset-reason set.
    let (spare_mask, spare_val) = if is_gen2 {
        (0xfeu8, PON_RESTART_REASON_RECOVERY << 1)
    } else {
        (0xfcu8, PON_RESTART_REASON_RECOVERY << 2)
    };
    let spare_addr = pon_base + SOFT_RB_SPARE;
    let orig_spare = bus.read_byte(spare_addr)?;
    let post_spare = masked_write(bus, spare_addr, spare_mask, spare_val)?;

    // 2. qpnp_pon_reset_config(pon, PON_POWER_OFF_WARM_RESET).
    let ctl_addr = pon_base + PS_HOLD_RST_CTL;
    let ctl2_addr = pon_base + PS_HOLD_RST_CTL2;
    let orig_ctl = bus.read_byte(ctl_addr)?;
    let orig_ctl2 = bus.read_byte(ctl2_addr)?;

    masked_write(bus, rst_en_reg, RST_EN, 0)?;
    bus.delay_us(500);
    masked_write(bus, ctl_addr, POFF_MASK, POFF_WARM_RESET)?;
    let post_ctl2_check = masked_write(bus, rst_en_reg, RST_EN, RST_EN)?;

    let post_ctl = bus.read_byte(ctl_addr)?;
    let post_ctl2 = if rst_en_reg == ctl2_addr { post_ctl2_check } else { bus.read_byte(ctl2_addr)? };

    Ok(PmicConfigReport {
        subtype,
        rev2,
        orig_spare,
        post_spare,
        orig_ctl,
        post_ctl,
        orig_ctl2,
        post_ctl2,
    })
}

/// Hardware SPMI v5 bus bound to a single peripheral page (e.g. pm6150 PON `0x800`).
#[cfg(target_os = "none")]
pub struct Sm6150SpmiBus {
    pub apid: u16,
    wr_ch: usize,
    rd_ch: usize,
}

#[cfg(target_os = "none")]
impl Sm6150SpmiBus {
    pub fn new(sid: u8, pon_page_addr: u16) -> Result<Self, u32> {
        use crate::arch::r32;
        use crate::spmi_fmt as fmt;
        unsafe {
            let ver = r32(fmt::CORE_BASE);
            if ver < 0x5000_0000 {
                return Err(0x5000_0000 | (ver >> 24));
            }
            let want_ppid = fmt::ppid(sid, pon_page_addr);
            let apid = fmt::apid_for_ppid_v5(
                |off| r32(fmt::CORE_BASE + off as usize),
                |off| r32(fmt::CNFG_BASE + off as usize),
                want_ppid,
                fmt::EE,
            )
            .ok_or(0xdead_0000u32 | (want_ppid as u32))?;
            let wr_ch = fmt::CHNLS_BASE + fmt::channel_offset_v5(apid, fmt::EE, false) as usize;
            let rd_ch = fmt::OBSRVR_BASE + fmt::channel_offset_v5(apid, fmt::EE, true) as usize;
            Ok(Self { apid, wr_ch, rd_ch })
        }
    }

    fn wait_done(&self, base: usize) -> Result<u32, u32> {
        use crate::arch::{delay_us, r32};
        use crate::spmi_fmt as fmt;
        for _ in 0..2000 {
            let st = unsafe { r32(base + fmt::STATUS as usize) };
            if st & fmt::STATUS_DONE != 0 {
                if let Some(_) = fmt::status_error(st) {
                    return Err(0x2000_0000 | (st & 0xffff));
                }
                return Ok(st);
            }
            delay_us(1);
        }
        Err(0x2fff_0000 | (unsafe { r32(base + fmt::STATUS as usize) } & 0xff))
    }
}

#[cfg(target_os = "none")]
impl PonBus for Sm6150SpmiBus {
    fn read_byte(&mut self, addr: u16) -> Result<u8, u32> {
        use crate::arch::{dsb_sy, r32, w32};
        use crate::spmi_fmt as fmt;
        let opc = fmt::map_read_opcode(addr);
        let cmd = fmt::fmt_cmd_v2(opc, addr, 0);
        unsafe {
            w32(self.rd_ch + fmt::CMD as usize, cmd);
            dsb_sy();
        }
        self.wait_done(self.rd_ch)?;
        let v = unsafe { r32(self.rd_ch + fmt::RDATA0 as usize) };
        Ok((v & 0xff) as u8)
    }

    fn write_byte(&mut self, addr: u16, val: u8) -> Result<(), u32> {
        use crate::arch::{dsb_sy, w32};
        use crate::spmi_fmt as fmt;
        let opc = fmt::map_write_opcode(addr);
        let cmd = fmt::fmt_cmd_v2(opc, addr, 0);
        unsafe {
            w32(self.wr_ch + fmt::WDATA0 as usize, val as u32);
            w32(self.wr_ch + fmt::CMD as usize, cmd);
            dsb_sy();
        }
        self.wait_done(self.wr_ch)?;
        Ok(())
    }

    fn delay_us(&mut self, us: u32) {
        crate::arch::delay_us(us as u64);
    }
}

/// Vendor `deassert_ps_hold()` + `do_msm_restart` fall-through; never returns.
#[cfg(target_os = "none")]
pub fn deassert_ps_hold_and_reboot() -> ! {
    unsafe {
        // SCM_SIP_FNID(SCM_SVC_PWR=0x9, SCM_IO_DEASSERT_PS_HOLD=2) = 0x02000902
        // | SMC64_MASK (0x40000000) | SMC_ATOMIC_SYSCALL (1 << 31) = 0xe2000902.
        // SCM_ARGS(1) = 0x1, arg0 = 0 (matches msm-poweroff.c `desc`).
        core::arch::asm!(
            "smc #0",
            inout("x0") 0xe200_0902u64 => _,
            inout("x1") 1u64 => _,
            inout("x2") 0u64 => _,
            inout("x3") 0u64 => _,
            options(nostack)
        );
        crate::arch::w32(PSHOLD_BASE_PHYS, 0);
        crate::arch::dsb_sy();
    }
    crate::arch::delay_ms(2000);
    // Last-resort warm reset via PSCI (PMIC SOFT_RB_SPARE + IMEM already set).
    let _ = crate::arch::psci_system_reset();
    loop {
        unsafe { core::arch::asm!("wfi", options(nostack, preserves_flags)); }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::spmi_fmt as fmt;
    use std::collections::BTreeMap;

    struct MockPon {
        regs: BTreeMap<u16, u8>,
        writes: Vec<(u16, u8)>,
        fail_write_at: Option<u16>,
        delays: Vec<u32>,
    }

    impl MockPon {
        fn pm6150() -> Self {
            let mut regs = BTreeMap::new();
            regs.insert(0x805, 0x04);
            regs.insert(0x801, 0x01);
            regs.insert(0x88f, 0x00);
            regs.insert(0x85a, 0x07);
            regs.insert(0x85b, 0x80);
            Self { regs, writes: Vec::new(), fail_write_at: None, delays: Vec::new() }
        }
    }

    impl PonBus for MockPon {
        fn read_byte(&mut self, addr: u16) -> Result<u8, u32> {
            Ok(*self.regs.get(&addr).unwrap_or(&0))
        }
        fn write_byte(&mut self, addr: u16, val: u8) -> Result<(), u32> {
            if self.fail_write_at == Some(addr) {
                return Err(0x2bad);
            }
            self.writes.push((addr, val));
            self.regs.insert(addr, val);
            Ok(())
        }
        fn delay_us(&mut self, us: u32) {
            self.delays.push(us);
        }
    }

    #[test]
    fn pm6150_gen2_warm_reset_sequence_matches_vendor() {
        let mut m = MockPon::pm6150();
        let r = configure_recovery_warm_reset(&mut m, 0x0800).unwrap();
        assert_eq!(r.subtype, 0x04);
        assert_eq!(r.post_spare, 0x02); // (1 << 1), mask 0xfe
        assert_eq!(r.post_ctl, 0x01); // low nibble WARM_RESET = 1
        assert_eq!(r.post_ctl2, 0x80); // RESET_EN re-enabled on 0x85b
        assert_eq!(m.delays, vec![500]);
        // rst_en_reg 0x85b toggled 0x80 -> 0x00 -> 0x80, and 0x85a was not touched with 0x80.
        assert!(m.writes.contains(&(0x85b, 0x00)));
        assert!(m.writes.contains(&(0x85b, 0x80)));
        assert!(m.writes.contains(&(0x85a, 0x01)));
        assert!(!m.writes.iter().any(|&(a, v)| a == 0x85a && (v & 0x80) != 0));
        // Sequence order: rst_en_reg clear happens before ctl type write before set.
        let i_clr = m.writes.iter().position(|&(a, v)| a == 0x85b && v == 0x00).unwrap();
        let i_typ = m.writes.iter().position(|&(a, v)| a == 0x85a && v == 0x01).unwrap();
        let i_set = m.writes.iter().position(|&(a, v)| a == 0x85b && v == 0x80).unwrap();
        assert!(i_clr < i_typ && i_typ < i_set);
    }

    #[test]
    fn masked_writes_preserve_unrelated_bits_and_abort_on_error() {
        let mut m = MockPon::pm6150();
        m.regs.insert(0x88f, 0x81);
        m.regs.insert(0x85a, 0xf7);
        let r = configure_recovery_warm_reset(&mut m, 0x0800).unwrap();
        assert_eq!(r.post_spare, 0x03); // bit0 preserved, bits7:1 = 1
        assert_eq!(r.post_ctl, 0xf1); // high nibble preserved, low nibble = 1

        let mut bad = MockPon::pm6150();
        bad.fail_write_at = Some(0x85a);
        assert!(configure_recovery_warm_reset(&mut bad, 0x0800).is_err());
        // Aborted before re-enabling RESET_EN on 0x85b, and SOFT_RB_SPARE was written first.
        assert!(bad.writes.iter().any(|&(a, _)| a == 0x88f));
        assert!(!bad.writes.iter().any(|&(a, v)| a == 0x85b && v == 0x80));
    }

    #[test]
    fn gen1_v1_uses_ctl_as_rst_en_and_spare_shift2() {
        let mut m = MockPon::pm6150();
        m.regs.insert(0x805, 0x01);
        m.regs.insert(0x801, 0x00); // rev2 == 0 -> GEN1_V1 (0)
        let r = configure_recovery_warm_reset(&mut m, 0x0800).unwrap();
        assert_eq!(r.post_spare, 0x04); // 1 << 2, mask 0xfc
        assert_eq!(r.post_ctl, 0x81); // 0x01 WARM_RESET + 0x80 RESET_EN on 0x85a
    }

    #[test]
    fn spmi_write_opcodes_match_regmap_ext() {
        assert_eq!(fmt::map_write_opcode(0x805), fmt::OP_EXT_WRITEL);
        assert_eq!(fmt::map_write_opcode(0x00ff), fmt::OP_EXT_WRITE);
        assert_eq!(fmt::map_read_opcode(0x88f), fmt::OP_EXT_READL);
        assert_eq!(fmt::map_read_opcode(0x10), fmt::OP_EXT_READ);
    }
}
