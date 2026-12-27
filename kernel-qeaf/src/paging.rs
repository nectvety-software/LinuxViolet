//! AArch64 4 KiB granule, 39-bit VA / 40-bit PA identity mapping descriptors.

/// MAIR_EL1 attribute encodings:
/// index 0 = Device-nGnRnE, 1 = Device-nGnRE, 2 = Normal WB WA, 3 = Normal NC.
pub const MAIR_DEVICE_NGNRNE: u64 = 0x00;
pub const MAIR_DEVICE_NGNRE: u64 = 0x04;
pub const MAIR_NORMAL_WB: u64 = 0xff;
pub const MAIR_NORMAL_NC: u64 = 0x44;
pub const MAIR_EL1_VALUE: u64 =
    MAIR_DEVICE_NGNRNE | (MAIR_DEVICE_NGNRE << 8) | (MAIR_NORMAL_WB << 16) | (MAIR_NORMAL_NC << 24);

pub const ATTR_DEVICE_NGNRNE: u64 = 0;
pub const ATTR_DEVICE_NGNRE: u64 = 1;
pub const ATTR_NORMAL_WB: u64 = 2;
pub const ATTR_NORMAL_NC: u64 = 3;

pub const DESC_VALID: u64 = 1 << 0;
pub const DESC_TABLE_OR_BLOCK: u64 = 1 << 1;
pub const DESC_AF: u64 = 1 << 10;
pub const DESC_SH_INNER: u64 = 3 << 8;
pub const DESC_AP_RW_EL1: u64 = 0 << 6;
// ARMv8 stage-1 AP[2:1] in bits[7:6]: 00=EL1 RW/EL0 none, 01=EL1 RW/EL0 RW,
// 10=EL1 RO/EL0 none, 11=EL1 RO/EL0 RW (NOT RW for EL1!).
pub const DESC_AP_RW_ALL: u64 = 1 << 6;
pub const DESC_PXN: u64 = 1 << 53;
pub const DESC_UXN: u64 = 1 << 54;

/// T0SZ=25 (39-bit VA), TG0=4K (bits[15:14]=0), SH0=Inner,
/// IRGN0/ORGN0=WB, T1SZ=0, IPS=40-bit PA (bits[34:32]=2), AS=0.
pub const TCR_EL1_VALUE: u64 =
    25 | (1 << 8) | (1 << 10) | (3 << 12) | (0 << 14) | (2 << 32);

#[inline]
pub const fn l1_index(va: u64) -> usize {
    ((va >> 30) & 0x1ff) as usize
}

#[inline]
pub const fn l2_index(va: u64) -> usize {
    ((va >> 21) & 0x1ff) as usize
}

#[inline]
pub const fn l3_index(va: u64) -> usize {
    ((va >> 12) & 0x1ff) as usize
}

/// L1/L2 table descriptor pointing to a 4 KiB aligned next-level table.
#[inline]
pub const fn table_descriptor(next_table_pa: u64) -> u64 {
    (next_table_pa & 0x0000_ffff_ffff_f000) | DESC_VALID | DESC_TABLE_OR_BLOCK
}

/// 2 MiB block (L2) or 4 KiB page (L3) descriptor.
#[inline]
pub const fn block_descriptor(pa: u64, attr_idx: u64, el0_access: bool, executable: bool) -> u64 {
    // L1/L2 block descriptor MUST have bits[1:0] = 0b01 (DESC_VALID only).
    // Setting DESC_TABLE_OR_BLOCK (0b11) makes the MMU treat `pa` as an L3 page
    // table base and fetch garbage PTEs from RAM contents — hang at MMU enable.
    let mut d = (pa & 0x0000_ffff_ffff_f000)
        | DESC_VALID
        | DESC_AF
        | ((attr_idx & 0x7) << 2);
    if attr_idx >= ATTR_NORMAL_WB {
        d |= DESC_SH_INNER;
    }
    if el0_access {
        d |= DESC_AP_RW_ALL;
    } else {
        d |= DESC_AP_RW_EL1;
    }
    if !executable {
        d |= DESC_PXN | DESC_UXN;
    }
    d
}

/// Classify a 2 MiB identity block by physical address.
#[inline]
pub const fn attributes_for_range(
    pa: u64, ram_base: u64, ram_end: u64, nc_start: u64, nc_end: u64,
) -> (u64, bool, bool) {
    if pa >= nc_start && pa < nc_end {
        (ATTR_NORMAL_NC, false, false) // framebuffer / splash / ramoops
    } else if pa >= ram_base && pa < ram_end {
        (ATTR_NORMAL_WB, true, true) // normal RAM, executable
    } else {
        (ATTR_DEVICE_NGNRE, false, false) // MMIO below ram_base and reserved holes
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn descriptors_and_indices() {
        assert_eq!(l1_index(0x8000_0000), 2);
        assert_eq!(l2_index(0x8000_0000), 0);
        assert_eq!(l3_index(0x8008_1234), 129);
        assert_eq!(table_descriptor(0x8800_1234), 0x8800_1003);
        assert_eq!(table_descriptor(0x8800_1234) & 3, 0b11);
        let dev = block_descriptor(0x17a0_0000, ATTR_DEVICE_NGNRE, false, false);
        assert_eq!(dev & 0x1c, 1 << 2);
        assert_ne!(dev & DESC_PXN, 0);
        assert_ne!(dev & DESC_UXN, 0);
        let ram = block_descriptor(0x8000_0000, ATTR_NORMAL_WB, true, true);
        assert_eq!(ram & 0x1c, ATTR_NORMAL_WB << 2);
        assert_eq!(ram & (DESC_PXN | DESC_UXN), 0);
        assert_eq!(ram & (3 << 6), 1 << 6, "AP[2:1] must be 0b01 (EL1 RW), not 0b11 (EL1 RO)");
        assert_eq!(dev & (3 << 6), 0, "AP[2:1] must be 0b00 (EL1 RW)");
        assert_eq!(ram & 3, 0b01, "L2 block descriptor bits[1:0] must be 0b01, not table 0b11");
        assert_eq!(dev & 3, 0b01);
        assert_eq!(block_descriptor(0x8000_0000, ATTR_NORMAL_WB, true, true) & DESC_SH_INNER, DESC_SH_INNER);
        assert_eq!(dev & DESC_SH_INNER, 0, "Device memory must not carry Inner-shareable SH bits");
    }

    #[test]
    fn range_classification() {
        assert_eq!(attributes_for_range(0x0010_0000, 0x8000_0000, 0x8800_0000, 0x9c00_0000, 0xa200_0000),
                   (ATTR_DEVICE_NGNRE, false, false));
        assert_eq!(attributes_for_range(0x8100_0000, 0x8000_0000, 0x8800_0000, 0x9c00_0000, 0xa200_0000),
                   (ATTR_NORMAL_WB, true, true));
        assert_eq!(attributes_for_range(0x9c00_0000, 0x8000_0000, 0x8800_0000, 0x9c00_0000, 0xa200_0000),
                   (ATTR_NORMAL_NC, false, false));
    }
}
