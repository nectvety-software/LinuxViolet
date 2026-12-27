//! Target EL0 address space for `nova-shell` (SM6150 bare-metal):
//! * TTBR0 (T0SZ=25): EL1-only Normal WB identity map of DDR
//!   `[0x8000_0000, 0x1_0000_0000)` via 2 MiB L2 blocks (kernel code/data/BSS,
//!   heaps, pools, DTB, framebuffer, ramoops) + EL0 user mappings strictly
//!   below `0x8000_0000` (L1 indices 0 and 1) via 4 KiB pages.
//! * TTBR1 (T1SZ=25): physical MMIO `[0, 0x4000_0000)` mapped Device-nGnRE
//!   EL1-only (`AP=0`, PXN|UXN) at `KMMIO_VA = 0xffff_ffc0_0000_0000`.
//!
//! User 4 KiB physical pages come from `[0xc000_0000, 0xe000_0000)` (512 MiB).
//! Page tables come from `[0xe000_0000, 0xe100_0000)` (16 MiB, bump allocated).

#![cfg(target_os = "none")]

extern crate alloc;
use alloc::vec::Vec;

use qeaf_kernel::arch::{clean_dcache_range, ic_iallu, MMU_ACTIVE};
use qeaf_kernel::elf::{ElfError, ElfSink};
use qeaf_kernel::syscall::ProcessMem;
use qeaf_kernel::vm::{
    self, l1_index, PageTable, PtMem, MAIR_DEVICE_NGNRE, MAIR_EL1, MAIR_NORMAL_WB,
    PAGE_SIZE, TCR_EL1_SPLIT,
};

pub const USER_POOL_BASE: u64 = 0xc000_0000;
pub const USER_POOL_END: u64 = 0xe000_0000;
pub const PT_POOL_BASE: u64 = 0xe000_0000;
pub const PT_POOL_END: u64 = 0xe100_0000;

/// Highest EL0 user VA exclusive bound (stack top = 0x7f00_0000, 8 MiB stack below it).
pub const USER_VA_MAX: u64 = 0x7f00_0000;
pub const STACK_TOP: u64 = 0x7f00_0000;

static mut PT_NEXT: u64 = PT_POOL_BASE;

pub struct TargetPtMem;

impl TargetPtMem {
    pub fn new() -> Self { Self }
    pub fn used_end(&self) -> u64 { unsafe { PT_NEXT } }
}

impl PtMem for TargetPtMem {
    fn alloc_table(&mut self) -> Option<u64> {
        unsafe {
            let pa = PT_NEXT;
            if pa + PAGE_SIZE > PT_POOL_END { return None; }
            PT_NEXT = pa + PAGE_SIZE;
            core::ptr::write_bytes(pa as *mut u8, 0, PAGE_SIZE as usize);
            unsafe { clean_dcache_range(pa as usize, (pa + PAGE_SIZE) as usize); }
            Some(pa)
        }
    }
    fn read64(&self, pa: u64) -> u64 {
        unsafe { core::ptr::read_volatile(pa as *const u64) }
    }
    fn write64(&mut self, pa: u64, val: u64) {
        unsafe {
            core::ptr::write_volatile(pa as *mut u64, val);
            core::arch::asm!("dc cvac, {0}", in(reg) pa, options(nostack, preserves_flags));
        }
    }
}

pub struct TargetUserMem {
    pub pt: PageTable,
    pub pt_mem: TargetPtMem,
    next_page: u64,
    free_pages: Vec<u64>,
}

impl TargetUserMem {
    pub fn new(root_pa: u64) -> Self {
        Self {
            pt: PageTable::new(root_pa),
            pt_mem: TargetPtMem::new(),
            next_page: USER_POOL_BASE,
            free_pages: Vec::new(),
        }
    }

    fn alloc_page(&mut self) -> Option<u64> {
        let pa = match self.free_pages.pop() {
            Some(p) => p,
            None => {
                if self.next_page + PAGE_SIZE > USER_POOL_END { return None; }
                let p = self.next_page;
                self.next_page += PAGE_SIZE;
                p
            }
        };
        unsafe { core::ptr::write_bytes(pa as *mut u8, 0, PAGE_SIZE as usize) };
        unsafe { clean_dcache_range(pa as usize, (pa + PAGE_SIZE) as usize); }
        Some(pa)
    }

    fn flush_mmu(&mut self, icache: bool) {
        unsafe {
            core::arch::asm!("dsb sy", "tlbi vmalle1", "dsb sy", "isb", options(nostack, preserves_flags));
        }
        if icache {
            unsafe { ic_iallu(); }
        }
    }

    fn phys_page(&self, va: u64, write_el0: bool) -> Option<u64> {
        if va >= 0x8000_0000 { return None; }
        let (pa, desc) = self.pt.translate(&self.pt_mem, va)?;
        if desc & vm::DESC_VALID == 0 { return None; }
        // AP[2:1] at bits[7:6]: 00 EL1 RW/no EL0; 01 EL1 RW/EL0 RW; 10 EL1 RO/no EL0; 11 EL1 RO/EL0 RO.
        let ap = (desc >> 6) & 3;
        if ap == 0 || ap == 2 { return None; } // not EL0-accessible
        if write_el0 && ap != 1 { return None; } // not EL0-writable
        Some(pa)
    }

    /// Kernel loader copy bypassing EL0 write permission (for RX / RELRO segments),
    /// via identity-mapped physical page addresses. Cleans D-cache to PoC.
    fn copy_to_phys(&mut self, va: u64, data: &[u8]) -> Result<(), ElfError> {
        let mut done = 0usize;
        while done < data.len() {
            let cur = va + done as u64;
            let page_off = (cur & 4095) as usize;
            let n = (PAGE_SIZE as usize - page_off).min(data.len() - done);
            let l1e = self.pt_mem.read64(self.pt.root_pa + (l1_index(cur) as u64) * 8);
            if l1e & vm::DESC_VALID == 0 { return Err(ElfError::WriteFailed); }
            let l2_pa = l1e & vm::PA_MASK;
            let l2e = self.pt_mem.read64(l2_pa + ((cur >> 21) & 0x1ff) * 8);
            if l2e & vm::DESC_VALID == 0 { return Err(ElfError::WriteFailed); }
            let l3_pa = if l2e & vm::DESC_TABLE_BIT == 0 { 0 } else { l2e & vm::PA_MASK };
            let pa = if l3_pa == 0 {
                (l2e & vm::PA_2M_MASK) | (cur & 0x1f_ffff)
            } else {
                let l3e = self.pt_mem.read64(l3_pa + ((cur >> 12) & 0x1ff) * 8);
                if l3e & vm::DESC_VALID == 0 { return Err(ElfError::WriteFailed); }
                (l3e & vm::PA_MASK) | (cur & 4095)
            };
            unsafe {
                core::ptr::copy_nonoverlapping(
                    data.as_ptr().add(done),
                    (pa as *mut u8),
                    n,
                );
            }
            unsafe { clean_dcache_range(pa as usize, (pa + n as u64) as usize); }
            done += n;
        }
        Ok(())
    }

    fn zero_phys(&mut self, va: u64, mut len: u64) -> Result<(), ElfError> {
        let z = [0u8; 256];
        let mut cur = va;
        while len > 0 {
            let n = (len as usize).min(z.len());
            self.copy_to_phys(cur, &z[..n])?;
            cur += n as u64;
            len -= n as u64;
        }
        Ok(())
    }
}

impl ElfSink for TargetUserMem {
    fn map_pages(&mut self, va_page: u64, len: u64, prot: u32) -> Result<(), ElfError> {
        ProcessMem::map_user(self, va_page, len, prot).map_err(|_| ElfError::MapFailed)
    }
    fn write_bytes(&mut self, va: u64, data: &[u8]) -> Result<(), ElfError> {
        self.copy_to_phys(va, data)
    }
    fn zero_bytes(&mut self, va: u64, len: u64) -> Result<(), ElfError> {
        self.zero_phys(va, len)
    }
    fn protect_pages(&mut self, va_page: u64, len: u64, prot: u32) -> Result<(), ElfError> {
        ProcessMem::protect_user(self, va_page, len, prot).map_err(|_| ElfError::MapFailed)
    }
}

impl ProcessMem for TargetUserMem {
    fn read_user(&self, va: u64, dst: &mut [u8]) -> bool {
        let mut done = 0usize;
        while done < dst.len() {
            let cur = va + done as u64;
            let off = (cur & 4095) as usize;
            let n = (4096 - off).min(dst.len() - done);
            let pa = match self.phys_page(cur, false) { Some(p) => p, None => return false };
            unsafe {
                core::ptr::copy_nonoverlapping((pa as *const u8), dst.as_mut_ptr().add(done), n);
            }
            done += n;
        }
        true
    }

    fn write_user(&mut self, va: u64, src: &[u8]) -> bool {
        let mut done = 0usize;
        while done < src.len() {
            let cur = va + done as u64;
            let off = (cur & 4095) as usize;
            let n = (4096 - off).min(src.len() - done);
            let pa = match self.phys_page(cur, true) { Some(p) => p, None => return false };
            unsafe {
                core::ptr::copy_nonoverlapping(src.as_ptr().add(done), (pa as *mut u8), n);
            }
            unsafe { clean_dcache_range(pa as usize, (pa + n as u64) as usize); }
            done += n;
        }
        true
    }

    fn map_user(&mut self, va: u64, len: u64, prot: u32) -> Result<(), i32> {
        if len == 0 || va & 4095 != 0 || va < 0x0010_0000 || va + len > USER_VA_MAX {
            return Err(22); // EINVAL
        }
        let pages = len / PAGE_SIZE;
        let attr = vm::user_prot(MAIR_NORMAL_WB, prot);
        for i in 0..pages {
            let v = va + i * PAGE_SIZE;
            if self.pt.translate(&self.pt_mem, v).is_some() {
                continue; // already mapped (e.g. adjacent PT_LOAD sharing a page)
            }
            let pa = self.alloc_page().ok_or(12i32)?; // ENOMEM
            if self.pt.map_4k(&mut self.pt_mem, v, pa, attr).is_err() {
                return Err(12);
            }
        }
        self.flush_mmu(true);
        Ok(())
    }

    fn map_user_phys(&mut self, va: u64, len: u64, prot: u32, pa: u64) -> Result<(), i32> {
        if len == 0 || va & 4095 != 0 || pa & 4095 != 0 || va < 0x0010_0000 || va + len > USER_VA_MAX {
            return Err(22);
        }
        // Framebuffer uses Normal WB (fast CPU blending) matching EL1 identity map
        // so there is no cache-attribute aliasing; D-cache cleaned in poll_devices.
        let attr = vm::user_prot(MAIR_NORMAL_WB, prot | 2);
        for i in 0..(len / PAGE_SIZE) {
            let _ = self.pt.unmap_4k(&mut self.pt_mem, va + i * PAGE_SIZE);
            self.pt.map_4k(&mut self.pt_mem, va + i * PAGE_SIZE, pa + i * PAGE_SIZE, attr)
                .map_err(|_| 12i32)?;
        }
        self.flush_mmu(true);
        Ok(())
    }

    fn unmap_user(&mut self, va: u64, len: u64) -> Result<(), i32> {
        if len == 0 || va & 4095 != 0 || va >= 0x8000_0000 { return Ok(()); }
        for i in 0..(len / PAGE_SIZE) {
            let v = va + i * PAGE_SIZE;
            if let Ok(old_pa) = self.pt.unmap_4k(&mut self.pt_mem, v) {
                if old_pa >= USER_POOL_BASE && old_pa < USER_POOL_END {
                    self.free_pages.push(old_pa);
                }
            }
        }
        self.flush_mmu(false);
        Ok(())
    }

    fn protect_user(&mut self, va: u64, len: u64, prot: u32) -> Result<(), i32> {
        if len == 0 || va & 4095 != 0 || va >= 0x8000_0000 { return Err(22); }
        let attr = vm::user_prot(MAIR_NORMAL_WB, prot);
        for i in 0..(len / PAGE_SIZE) {
            let v = va + i * PAGE_SIZE;
            if let Some((pa, _)) = self.pt.translate(&self.pt_mem, v) {
                let pbase = pa & !4095;
                unsafe { clean_dcache_range(pbase as usize, (pbase + PAGE_SIZE) as usize); }
                self.pt.protect_4k(&mut self.pt_mem, v, attr).map_err(|_| 22i32)?;
            }
        }
        self.flush_mmu(true);
        Ok(())
    }

    fn is_free(&self, va: u64, len: u64) -> bool {
        if len == 0 || va < 0x0010_0000 || va + len > USER_VA_MAX { return false; }
        let start = va & !4095;
        let end = (va + len + 4095) & !4095;
        let mut v = start;
        while v < end {
            if self.pt.translate(&self.pt_mem, v).is_some() { return false; }
            v += PAGE_SIZE;
        }
        true
    }

    fn populate_user(&mut self, va: u64, src: &[u8]) -> bool {
        if va >= 0x8000_0000 || self.copy_to_phys(va, src).is_err() { return false; }
        true
    }
}

/// Build TTBR0 (DDR identity EL1-only + empty user L1[0..2]) and TTBR1 (MMIO
/// Device-nGnRE EL1-only at `KMMIO_VA`), then enable MMU + D/I cache + FP/SIMD.
pub fn init_mmu(load_base: usize) -> Result<(PageTable, u64), &'static str> {
    if load_base < 0x8000_0000 || load_base as u64 >= USER_POOL_BASE {
        return Err("load_base outside expected low DDR window");
    }
    let mut pt_mem = TargetPtMem::new();
    let root0 = pt_mem.alloc_table().ok_or("pt pool alloc root0 failed")?;
    let root1 = pt_mem.alloc_table().ok_or("pt pool alloc root1 failed")?;
    let mut ttbr0 = PageTable::new(root0);
    let mut ttbr1 = PageTable::new(root1);

    // 2 GiB DDR identity map: [0x8000_0000, 0x1_0000_0000), Normal WB, EL1 RW.
    for pa in (0x8000_0000u64..0x1_0000_0000u64).step_by(0x20_0000) {
        ttbr0.map_block_2m(&mut pt_mem, pa, pa, MAIR_NORMAL_WB, false)
            .map_err(|_| "map DDR identity block failed")?;
    }
    // 1 GiB MMIO window in TTBR1 at KMMIO_VA, Device-nGnRE, EL1 RW, PXN|UXN.
    for pa in (0u64..0x4000_0000u64).step_by(0x20_0000) {
        ttbr1.map_block_2m(&mut pt_mem, qeaf_kernel::arch::KMMIO_VA as u64 + pa, pa, MAIR_DEVICE_NGNRE, true)
            .map_err(|_| "map KMMIO block failed")?;
    }
    unsafe { clean_dcache_range(PT_POOL_BASE as usize, pt_mem.used_end() as usize); }
    unsafe { core::arch::asm!("dsb sy", options(nostack, preserves_flags)); }

    let sctlr_mask_clear: u64 = (1 << 1) | (1 << 19) | (1 << 22) | (1 << 45); // A, WXN, PAN, UAO
    let sctlr_mask_set: u64 = 1 | (1 << 2) | (1 << 12); // M, C, I
    unsafe {
        core::arch::asm!(
            "msr daifset, #0xf",
            "msr spsel, #1",
            "msr mair_el1, {mair}",
            "msr tcr_el1, {tcr}",
            "msr ttbr0_el1, {t0}",
            "msr ttbr1_el1, {t1}",
            "dsb sy",
            "tlbi vmalle1",
            "dsb sy",
            "isb",
            "mrs {tmp}, cpacr_el1",
            "orr {tmp}, {tmp}, #(3 << 20)",
            "msr cpacr_el1, {tmp}",
            "isb",
            "mrs {tmp}, sctlr_el1",
            "bic {tmp}, {tmp}, {sclr}",
            "orr {tmp}, {tmp}, {sset}",
            "msr sctlr_el1, {tmp}",
            "isb",
            mair = in(reg) MAIR_EL1,
            tcr = in(reg) TCR_EL1_SPLIT,
            t0 = in(reg) root0,
            t1 = in(reg) root1,
            tmp = out(reg) _,
            sclr = in(reg) sctlr_mask_clear,
            sset = in(reg) sctlr_mask_set,
            options(nostack, preserves_flags)
        );
        MMU_ACTIVE.store(true, core::sync::atomic::Ordering::Release);
        core::arch::asm!("dsb sy", "isb", options(nostack, preserves_flags));
        ic_iallu();
    }
    Ok((ttbr0, root1))
}
