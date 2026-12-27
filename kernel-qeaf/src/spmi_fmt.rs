//! Qualcomm SPMI PMIC Arbiter v5 read-only probe helpers (SM6150).
//!
//! Hardware facts from `drivers/spmi/spmi-pmic-arb.c` (vendor kernel):
//! * `core` `0xc440000` (0x1100), `chnls` `0xc600000` (WR base),
//!   `obsrvr` `0xe600000` (RD base), `cnfg` `0xc40a000`, `qcom,ee = <0>`.
//! * v5 APID map at `core + 0x900 + 4*i`; `ppid = (val >> 8) & 0xfff`,
//!   `irq_owner = val & BIT(24)`, ownership at `cnfg + 0x700 + 4*i`
//!   (`write_ee = val & 7`).
//! * v5 channel offsets: OBS = `0x10000*ee + 0x80*apid`,
//!   RW = `0x10000*apid` (only legal when `write_ee == ee`).
//! * Read command (v2): `(opc << 27) | ((addr & 0xff) << 4) | (bc & 7)`,
//!   `bc = len - 1` (1..=8). Only read opcodes are exposed here: we never
//!   write PMIC registers without board-specific regulator validation.

pub const CORE_BASE: usize = 0x0c44_0000;
pub const CHNLS_BASE: usize = 0x0c60_0000;
pub const OBSRVR_BASE: usize = 0x0e60_0000;
pub const CNFG_BASE: usize = 0x0c40_a000;
pub const CORE_SIZE: u32 = 0x1100;
pub const EE: u32 = 0;

pub const APID_MAP_OFF: u32 = 0x900;
pub const OWNERSHIP_OFF: u32 = 0x700;
pub const MAX_APIDS: usize = 512;

pub const CMD: u32 = 0x00;
pub const STATUS: u32 = 0x08;
pub const WDATA0: u32 = 0x10;
pub const RDATA0: u32 = 0x18;
pub const RDATA1: u32 = 0x1c;

pub const STATUS_DONE: u32 = 1 << 0;
pub const STATUS_FAILURE: u32 = 1 << 1;
pub const STATUS_DENIED: u32 = 1 << 2;
pub const STATUS_DROPPED: u32 = 1 << 3;

pub const OP_EXT_WRITEL: u8 = 0;
pub const OP_EXT_READL: u8 = 1;
pub const OP_EXT_WRITE: u8 = 2;
pub const OP_EXT_READ: u8 = 13;
pub const OP_READ: u8 = 15;

/// Linux `regmap_spmi_ext` for 16-bit register addresses (`qpnp` PON):
/// `addr <= 0xff` uses `EXT_WRITE`/`EXT_READ`, higher pages use `EXT_WRITEL`/`EXT_READL`.
pub fn map_write_opcode(addr: u16) -> u8 {
    if addr <= 0xff { OP_EXT_WRITE } else { OP_EXT_WRITEL }
}

pub fn map_read_opcode(addr: u16) -> u8 {
    if addr <= 0xff { OP_EXT_READ } else { OP_EXT_READL }
}

#[inline]
pub const fn ppid(sid: u8, addr: u16) -> u16 {
    ((sid as u16) << 8) | (addr >> 8)
}

pub fn map_spmi_opcode(opc: u8) -> Option<u8> {
    match opc {
        0x60..=0x7f => Some(OP_READ),
        0x20..=0x2f => Some(OP_EXT_READ),
        0x38..=0x3f => Some(OP_EXT_READL),
        _ => None,
    }
}

pub const fn fmt_cmd_v2(opc: u8, addr: u16, byte_count: u8) -> u32 {
    ((opc as u32) << 27) | (((addr & 0xff) as u32) << 4) | ((byte_count & 7) as u32)
}

pub const fn channel_offset_v5(apid: u16, ee: u32, observer: bool) -> u32 {
    if observer {
        0x1_0000 * ee + 0x80 * apid as u32
    } else {
        0x1_0000 * apid as u32
    }
}

pub const fn status_error(status: u32) -> Option<&'static str> {
    if (status & STATUS_DONE) == 0 {
        return Some("busy");
    }
    if status & STATUS_FAILURE != 0 { return Some("failure"); }
    if status & STATUS_DENIED != 0 { return Some("denied"); }
    if status & STATUS_DROPPED != 0 { return Some("dropped"); }
    None
}

/// Resolve the highest APID mapped to `want_ppid` whose `write_ee == ee`,
/// matching `pmic_arb_read_apid_map_v5` semantics.
pub fn apid_for_ppid_v5(
    read_core: impl Fn(u32) -> u32,
    read_cnfg: impl Fn(u32) -> u32,
    want_ppid: u16,
    ee: u32,
) -> Option<u16> {
    let mut best: Option<u16> = None;
    for i in 0..MAX_APIDS {
        let off = APID_MAP_OFF + 4 * i as u32;
        if off >= CORE_SIZE {
            break;
        }
        let val = read_core(off);
        if val == 0 {
            continue;
        }
        let p = ((val >> 8) & 0xfff) as u16;
        if p != want_ppid {
            continue;
        }
        let owner = read_cnfg(OWNERSHIP_OFF + 4 * i as u32) & 7;
        if owner == ee {
            best = Some(i as u16);
        }
    }
    best
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn command_and_status_encoding() {
        assert_eq!(map_spmi_opcode(0x60), Some(OP_READ));
        assert_eq!(map_spmi_opcode(0x24), Some(OP_EXT_READ));
        assert_eq!(map_spmi_opcode(0x3a), Some(OP_EXT_READL));
        assert_eq!(map_spmi_opcode(0x55), None);
        assert_eq!(fmt_cmd_v2(OP_READ, 0x0100, 3), (15 << 27) | (0 << 4) | 3);
        assert_eq!(status_error(STATUS_DONE), None);
        assert_eq!(status_error(STATUS_DONE | STATUS_DENIED), Some("denied"));
        assert_eq!(status_error(0), Some("busy"));
        assert_eq!(ppid(0, 0x0100), 1);
        assert_eq!(ppid(4, 0x1000), 0x0410);
    }

    #[test]
    fn v5_apid_tree_lookup_with_fake_mmio() {
        let mut core = [0u32; CORE_SIZE as usize / 4];
        let mut cnfg = [0u32; 0x800 / 4];
        // APID 7 -> PPID 0x010 (PM6150 revid), owned by EE 0
        core[(APID_MAP_OFF / 4) as usize + 7] = (0x010 << 8) | (1 << 24);
        cnfg[(OWNERSHIP_OFF / 4) as usize + 7] = 0;
        // APID 19 -> same PPID, owned by EE 3 (not ours)
        core[(APID_MAP_OFF / 4) as usize + 19] = 0x010 << 8;
        cnfg[(OWNERSHIP_OFF / 4) as usize + 19] = 3;
        // APID 40 -> PPID 0x100, EE 0
        core[(APID_MAP_OFF / 4) as usize + 40] = 0x100 << 8;
        cnfg[(OWNERSHIP_OFF / 4) as usize + 40] = 0;

        let rc = |off: u32| core[(off / 4) as usize];
        let cc = |off: u32| cnfg[(off / 4) as usize];
        assert_eq!(apid_for_ppid_v5(rc, cc, 0x010, EE), Some(7));
        assert_eq!(apid_for_ppid_v5(rc, cc, 0x100, EE), Some(40));
        assert_eq!(apid_for_ppid_v5(rc, cc, 0xfff, EE), None);
        assert_eq!(channel_offset_v5(7, EE, true), 0x80 * 7);
        assert_eq!(channel_offset_v5(7, EE, false), 0x1_0000 * 7);
    }
}
