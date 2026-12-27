//! ARMv8-A 4 KiB stage-1 page tables (L1 -> L2 -> L3) for TTBR0 user space and
//! TTBR1 / EL1-only kernel mappings.
//!
//! Host-testable: page-table memory is accessed through `PtMem`, so x86_64 unit
//! tests exercise the exact same descriptor and table-walk logic as bare metal.

pub const PAGE_SIZE: u64 = 4096;
pub const PAGE_MASK: u64 = PAGE_SIZE - 1;
pub const PA_MASK: u64 = 0x0000_ffff_ffff_f000;
pub const BLOCK_2M_MASK: u64 = !(0x20_0000 - 1) & 0xffff_ffff_ffff_ffff;
pub const PA_2M_MASK: u64 = 0x0000_ffff_ffe0_0000;

/// MAIR_EL1 attribute slot indices.
pub const MAIR_DEVICE_NGNRNE: u64 = 0;
pub const MAIR_DEVICE_NGNRE: u64 = 1;
pub const MAIR_NORMAL_WB: u64 = 2;
pub const MAIR_NORMAL_NC: u64 = 3;

/// MAIR_EL1 value: attr0=Device-nGnRnE(0x00), attr1=Device-nGnRE(0x04),
/// attr2=Normal WB WA(0xff), attr3=Normal NC(0x44).
pub const MAIR_EL1: u64 = 0x00 | (0x04 << 8) | (0xff << 16) | (0x44 << 24);

/// TCR_EL1 for split TTBR0 (low 512 GiB, `T0SZ=25`, 4 KiB) and TTBR1 (high
/// 512 GiB, `T1SZ=25`, 4 KiB via `TG1=0b10`), 40-bit IPS, inner-WB walk cache.
/// Note: `TG1` 4 KiB encoding is `0b10` (`2 << 30`), NOT `0` (reserved).
pub const TCR_EL1_SPLIT: u64 = (25)
    | (25 << 16)
    | (1 << 8) | (1 << 10) | (3 << 12)
    | (1 << 24) | (1 << 26) | (3 << 28)
    | (2 << 30)
    | (2 << 32)
    | (1 << 36); // AS=1 (16-bit ASIDs)

pub const DESC_VALID: u64 = 1 << 0;
/// Bit 1 = 1 for table/page descriptors, 0 for 2 MiB block descriptors.
pub const DESC_TABLE_BIT: u64 = 1 << 1;
pub const DESC_AF: u64 = 1 << 10;
pub const DESC_NG: u64 = 1 << 11;
pub const DESC_SH_INNER: u64 = 3 << 8;
pub const DESC_PXN: u64 = 1 << 53;
pub const DESC_UXN: u64 = 1 << 54;

/// AP[2:1] field values at bit 6:
/// 0b00: EL1 RW, EL0 none; 0b01: EL1 RW, EL0 RW;
/// 0b10: EL1 RO, EL0 none; 0b11: EL1 RO, EL0 RO.
pub const AP_EL1_RW: u64 = 0 << 6;
pub const AP_RW_ALL: u64 = 1 << 6;
pub const AP_RO_EL1: u64 = 2 << 6;
pub const AP_RO_ALL: u64 = 3 << 6;

/// Complete L3 page descriptor permissions (without PA).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct PageAttr(pub u64);

impl PageAttr {
    pub const fn descriptor(self) -> u64 {
        self.0 | DESC_VALID | DESC_TABLE_BIT
    }
}

pub const fn normal_page_attr(attr_idx: u64, ap: u64, pxn: bool, uxn: bool, ng: bool) -> PageAttr {
    let mut v = (attr_idx & 7) << 2 | DESC_AF | ap | DESC_SH_INNER;
    if pxn { v |= DESC_PXN; }
    if uxn { v |= DESC_UXN; }
    if ng { v |= DESC_NG; }
    PageAttr(v)
}

pub const fn device_page_attr(ap: u64, ng: bool) -> PageAttr {
    let mut v = (MAIR_DEVICE_NGNRE & 7) << 2 | DESC_AF | ap | DESC_PXN | DESC_UXN;
    if ng { v |= DESC_NG; }
    PageAttr(v)
}

pub fn kernel_text() -> PageAttr {
    PageAttr((MAIR_NORMAL_WB << 2) | DESC_AF | AP_RO_EL1 | DESC_SH_INNER | DESC_UXN)
}
pub fn kernel_ro() -> PageAttr {
    PageAttr((MAIR_NORMAL_WB << 2) | DESC_AF | AP_RO_EL1 | DESC_SH_INNER | DESC_PXN | DESC_UXN)
}
pub fn kernel_rw() -> PageAttr {
    normal_page_attr(MAIR_NORMAL_WB, AP_EL1_RW, true, true, false)
}
pub fn kernel_dev() -> PageAttr {
    device_page_attr(AP_EL1_RW, false)
}
pub fn kernel_fb_nc() -> PageAttr {
    normal_page_attr(MAIR_NORMAL_NC, AP_EL1_RW, true, true, false)
}
pub fn user_rx() -> PageAttr {
    // EL1 RO / EL0 RO, EL1 cannot execute user code (PXN=1), EL0 can (UXN=0).
    normal_page_attr(MAIR_NORMAL_WB, AP_RO_ALL, true, false, true)
}
pub fn user_ro() -> PageAttr {
    normal_page_attr(MAIR_NORMAL_WB, AP_RO_ALL, true, true, true)
}
pub fn user_rw() -> PageAttr {
    normal_page_attr(MAIR_NORMAL_WB, AP_RW_ALL, true, true, true)
}
pub fn user_dev_rw() -> PageAttr {
    // Device memory for fbdev mmap, or Normal NC: caller picks attr_idx.
    device_page_attr(AP_RW_ALL, true)
}
pub fn user_fb_rw() -> PageAttr {
    normal_page_attr(MAIR_NORMAL_NC, AP_RW_ALL, true, true, true)
}
pub fn user_prot(attr_idx: u64, prot: u32) -> PageAttr {
    // prot uses Linux PROT_READ=1, PROT_WRITE=2, PROT_EXEC=4.
    let w = prot & 2 != 0;
    let x = prot & 4 != 0;
    let r = prot & 1 != 0 || w; // ARMv8 W implies readable at EL0
    let ap = if r && w { AP_RW_ALL } else if r { AP_RO_ALL } else { AP_EL1_RW };
    let pxn = true; // EL1 never executes user pages
    let uxn = !x;
    if attr_idx == MAIR_DEVICE_NGNRE || attr_idx == MAIR_NORMAL_NC {
        let mut v = (attr_idx << 2) | DESC_AF | ap | DESC_PXN | DESC_UXN | DESC_NG;
        if attr_idx == MAIR_NORMAL_NC {
            v |= DESC_SH_INNER;
        }
        return PageAttr(v);
    }
    normal_page_attr(attr_idx, ap, pxn, uxn, true)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum VmError {
    OutOfTables,
    BlockConflict,
    NotMapped,
}

/// Physical page-table storage interface (identity-mapped kernel VA on target).
pub trait PtMem {
    /// Allocate a zeroed 4 KiB-aligned table, returning its physical base.
    fn alloc_table(&mut self) -> Option<u64>;
    fn read64(&self, pa: u64) -> u64;
    fn write64(&mut self, pa: u64, val: u64);
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct PageTable {
    pub root_pa: u64,
}

#[inline]
pub const fn l1_index(va: u64) -> usize { ((va >> 30) & 0x1ff) as usize }
#[inline]
pub const fn l2_index(va: u64) -> usize { ((va >> 21) & 0x1ff) as usize }
#[inline]
pub const fn l3_index(va: u64) -> usize { ((va >> 12) & 0x1ff) as usize }

#[inline]
pub const fn table_desc(next_pa: u64) -> u64 {
    (next_pa & PA_MASK) | DESC_VALID | DESC_TABLE_BIT
}

impl PageTable {
    pub const fn new(root_pa: u64) -> Self { Self { root_pa } }

    fn next_level<M: PtMem>(&self, mem: &mut M, table_pa: u64, idx: usize) -> Result<u64, VmError> {
        let slot = table_pa + (idx as u64) * 8;
        let e = mem.read64(slot);
        if e & DESC_VALID != 0 {
            if e & DESC_TABLE_BIT == 0 {
                return Err(VmError::BlockConflict);
            }
            return Ok(e & PA_MASK);
        }
        let np = mem.alloc_table().ok_or(VmError::OutOfTables)?;
        mem.write64(slot, table_desc(np));
        Ok(np)
    }

    pub fn map_4k<M: PtMem>(&mut self, mem: &mut M, va: u64, pa: u64, attr: PageAttr) -> Result<(), VmError> {
        let l2_pa = Self::next_level(self, mem, self.root_pa, l1_index(va))?;
        let l3_pa = Self::next_level(self, mem, l2_pa, l2_index(va))?;
        let slot = l3_pa + (l3_index(va) as u64) * 8;
        mem.write64(slot, (pa & PA_MASK) | attr.descriptor());
        Ok(())
    }

    pub fn map_range_4k<M: PtMem>(
        &mut self, mem: &mut M, va: u64, pa: u64, len: u64, attr: PageAttr,
    ) -> Result<(), VmError> {
        let pages = (len + PAGE_MASK) >> 12;
        for i in 0..pages {
            self.map_4k(mem, va + i * PAGE_SIZE, pa + i * PAGE_SIZE, attr)?;
        }
        Ok(())
    }

    /// Map a 2 MiB L2 block (`va` and `pa` must be 2 MiB aligned).
    pub fn map_block_2m<M: PtMem>(
        &mut self, mem: &mut M, va: u64, pa: u64, attr_idx: u64, pxn_uxn: bool,
    ) -> Result<(), VmError> {
        if va & (0x1f_ffff) != 0 || pa & (0x1f_ffff) != 0 {
            return Err(VmError::BlockConflict);
        }
        let l2_pa = Self::next_level(self, mem, self.root_pa, l1_index(va))?;
        // L2 block descriptor bits[1:0] = 0b01 (DESC_VALID only) + Access Flag
        // bit 10 (without AF, hardware faults with Access Flag Fault unless HA).
        let mut d = (pa & PA_2M_MASK) | DESC_VALID | DESC_AF; // bits[1:0] = 01
        d |= (attr_idx & 7) << 2;
        if attr_idx >= MAIR_NORMAL_WB { d |= DESC_SH_INNER; }
        if pxn_uxn { d |= DESC_PXN | DESC_UXN; }
        mem.write64(l2_pa + (l2_index(va) as u64) * 8, d);
        Ok(())
    }

    pub fn translate<M: PtMem>(&self, mem: &M, va: u64) -> Option<(u64, u64)> {
        let l1e = mem.read64(self.root_pa + (l1_index(va) as u64) * 8);
        if l1e & DESC_VALID == 0 { return None; }
        let l2_pa = l1e & PA_MASK;
        let l2e = mem.read64(l2_pa + (l2_index(va) as u64) * 8);
        if l2e & DESC_VALID == 0 { return None; }
        if l2e & DESC_TABLE_BIT == 0 {
            let base = l2e & PA_2M_MASK;
            return Some((base | (va & 0x1f_ffff), l2e));
        }
        let l3_pa = l2e & PA_MASK;
        let l3e = mem.read64(l3_pa + (l3_index(va) as u64) * 8);
        if l3e & DESC_VALID == 0 { return None; }
        Some(((l3e & PA_MASK) | (va & PAGE_MASK), l3e))
    }

    pub fn protect_4k<M: PtMem>(&mut self, mem: &mut M, va: u64, attr: PageAttr) -> Result<(), VmError> {
        let l1e = mem.read64(self.root_pa + (l1_index(va) as u64) * 8);
        if l1e & DESC_VALID == 0 { return Err(VmError::NotMapped); }
        let l2_pa = l1e & PA_MASK;
        let l2e = mem.read64(l2_pa + (l2_index(va) as u64) * 8);
        if l2e & DESC_VALID == 0 || l2e & DESC_TABLE_BIT == 0 { return Err(VmError::NotMapped); }
        let slot = (l2e & PA_MASK) + (l3_index(va) as u64) * 8;
        let old = mem.read64(slot);
        if old & DESC_VALID == 0 { return Err(VmError::NotMapped); }
        mem.write64(slot, (old & PA_MASK) | attr.descriptor());
        Ok(())
    }

    pub fn unmap_4k<M: PtMem>(&mut self, mem: &mut M, va: u64) -> Result<u64, VmError> {
        let l1e = mem.read64(self.root_pa + (l1_index(va) as u64) * 8);
        if l1e & DESC_VALID == 0 { return Err(VmError::NotMapped); }
        let l2_pa = l1e & PA_MASK;
        let l2e = mem.read64(l2_pa + (l2_index(va) as u64) * 8);
        if l2e & DESC_VALID == 0 || l2e & DESC_TABLE_BIT == 0 { return Err(VmError::NotMapped); }
        let slot = (l2e & PA_MASK) + (l3_index(va) as u64) * 8;
        let old = mem.read64(slot);
        if old & DESC_VALID == 0 { return Err(VmError::NotMapped); }
        mem.write64(slot, 0);
        Ok(old & PA_MASK)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;

    struct MockPt {
        next: u64,
        mem: BTreeMap<u64, u64>,
    }
    impl MockPt {
        fn new() -> Self { Self { next: 0x9000_0000, mem: BTreeMap::new() } }
    }
    impl PtMem for MockPt {
        fn alloc_table(&mut self) -> Option<u64> {
            let p = self.next;
            self.next += 4096;
            Some(p)
        }
        fn read64(&self, pa: u64) -> u64 {
            self.mem.get(&pa).copied().unwrap_or(0)
        }
        fn write64(&mut self, pa: u64, val: u64) {
            self.mem.insert(pa, val);
        }
    }

    #[test]
    fn user_and_kernel_pages_walk_and_permissions() {
        let mut mem = MockPt::new();
        let mut pt = PageTable::new(0x8000_0000);
        let root_entries = pt.root_pa;
        assert_eq!(root_entries & 0xfff, 0);

        pt.map_4k(&mut mem, 0x400000, 0x8100_0000, user_rx()).unwrap();
        pt.map_4k(&mut mem, 0x401000, 0x8100_1000, user_rw()).unwrap();
        pt.map_4k(&mut mem, 0x0100_0000, 0x8200_0000, user_dev_rw()).unwrap();

        let (pa0, f0) = pt.translate(&mem, 0x400123).unwrap();
        assert_eq!(pa0, 0x8100_0123);
        assert_eq!(f0 & AP_RO_ALL, AP_RO_ALL);
        assert_eq!(f0 & DESC_UXN, 0, "user_rx must allow EL0 execute");
        assert_ne!(f0 & DESC_PXN, 0);

        let (_, f1) = pt.translate(&mem, 0x401000).unwrap();
        assert_eq!(f1 & DESC_UXN, DESC_UXN);
        assert_eq!(f1 & (3 << 6), AP_RW_ALL);

        pt.protect_4k(&mut mem, 0x401000, user_ro()).unwrap();
        let (_, f2) = pt.translate(&mem, 0x401000).unwrap();
        assert_eq!(f2 & (3 << 6), AP_RO_ALL);
        let freed = pt.unmap_4k(&mut mem, 0x401000).unwrap();
        assert_eq!(freed, 0x8100_1000);
        assert!(pt.translate(&mem, 0x401000).is_none());
    }


    #[test]
    fn mmio_2m_blocks_and_tcr_invariants() {
        assert_eq!(TCR_EL1_SPLIT & 0x3f, 25);
        assert_eq!((TCR_EL1_SPLIT >> 16) & 0x3f, 25);
        assert_eq!((TCR_EL1_SPLIT >> 14) & 3, 0, "TG0 = 4KiB");
        assert_eq!((TCR_EL1_SPLIT >> 30) & 3, 2, "TG1 = 4KiB is 0b10");
        assert_eq!((TCR_EL1_SPLIT >> 32) & 7, 2, "IPS = 40-bit");

        let mut mem = MockPt::new();
        let mut pt = PageTable::new(0x8000_0000);
        pt.map_block_2m(&mut mem, 0x0340_0000, 0x0340_0000, MAIR_DEVICE_NGNRE, true).unwrap();
        let (pa, d) = pt.translate(&mem, 0x0350_4004).unwrap();
        assert_eq!(pa, 0x0350_4004);
        assert_eq!(d & 3, 1, "L2 block descriptor low bits must be 01");
        assert_ne!(d & DESC_PXN, 0);
    }
}
