//! Identity MMU setup: 4 GiB 1:1 map with 4 KiB pages, 2 MiB L2 blocks.
//! * `[0, ram_base)` → Device-nGnRE, PXN/UXN (GIC, GCC, SPMI, UART, USB)
//! * `[ram_base, ram_end)` → Normal WB WA, executable
//! * framebuffer + splash + ramoops → Normal NC, PXN/UXN

#![cfg(target_os = "none")]

use crate::arch::{clean_dcache_range, dsb_sy, ic_iallu, isb, uart_hex64, uart_puts};
use qeaf_kernel::paging::{
    attributes_for_range, block_descriptor, table_descriptor, MAIR_EL1_VALUE, TCR_EL1_VALUE,
};

#[repr(C, align(4096))]
struct PageTables {
    l1: [u64; 512],
    l2: [[u64; 512]; 4], // 4 x 1 GiB = 4 GiB identity window
}

static mut PT: PageTables = PageTables { l1: [0; 512], l2: [[0; 512]; 4] };

const BLOCK_2M: usize = 0x20_0000;
const RAMOOPS_BASE: u64 = 0xa160_0000;
const RAMOOPS_END: u64 = 0xa1e0_0000;

pub fn init(ram_base: u64, ram_size: u64, fb_base: u64, fb_size: u64) {
    unsafe {
        let pt_phys = core::ptr::addr_of_mut!(PT) as usize;
        // Guard against a malformed FDT memory/splash node turning the kernel's
        // own executable region into Device/PXN memory (which hangs at MMU on).
        let ram_base = if ram_base >= 0x8000_0000 { ram_base } else { 0x8000_0000 };
        let ram_size = if ram_size >= 0x1000_0000 { ram_size } else { 0x8000_0000 };
        let ram_end = ram_base.saturating_add(ram_size).min(0x1_0000_0000);
        let fb_base = if fb_base >= 0x8000_0000 && fb_size > 0 { fb_base } else { 0x9c00_0000 };
        let fb_nc_start = fb_base & !(BLOCK_2M as u64 - 1);
        let fb_nc_end = (fb_base.saturating_add(fb_size) + BLOCK_2M as u64 - 1) & !(BLOCK_2M as u64 - 1);
        let nc_start = fb_nc_start.min(RAMOOPS_BASE);
        let nc_end = fb_nc_end.max(RAMOOPS_END);

        for l1 in 0..4usize {
            let l2_base = pt_phys + core::mem::offset_of!(PageTables, l2) + l1 * 4096;
            PT.l1[l1] = table_descriptor(l2_base as u64);
            for j in 0..512usize {
                let pa = ((l1 * 512 + j) as u64) * BLOCK_2M as u64;
                let (attr, el0, exec) = attributes_for_range(pa, ram_base, ram_end, nc_start, nc_end);
                PT.l2[l1][j] = block_descriptor(pa, attr, el0, exec);
            }
        }
        clean_dcache_range(pt_phys, pt_phys + core::mem::size_of::<PageTables>());
        crate::early_screen::stage(41, b"page tables built");

        core::arch::asm!(
            "msr mair_el1, {0}",
            "msr tcr_el1, {1}",
            "msr ttbr0_el1, {2}",
            "dsb sy",
            "tlbi vmalle1",
            "dsb ish",
            "isb",
            in(reg) MAIR_EL1_VALUE,
            in(reg) TCR_EL1_VALUE,
            in(reg) pt_phys as u64,
            options(nostack, preserves_flags)
        );
        crate::early_screen::stage(42, b"MAIR/TCR/TTBR set");

        core::arch::asm!(
            "mrs {0}, sctlr_el1",
            "bic {0}, {0}, #0x2",       // A: disable alignment check
            "bic {0}, {0}, #0x80000",   // WXN: allow executing writable RAM
            "orr {0}, {0}, #0x1",       // M: MMU enable
            "orr {0}, {0}, #0x4",       // C: D-cache enable
            "orr {0}, {0}, #0x1000",    // I: I-cache enable
            "msr sctlr_el1, {0}",
            "isb",
            out(reg) _,
            options(nostack, preserves_flags)
        );
        ic_iallu();
        dsb_sy();
        crate::early_screen::stage(43, b"SCTLR M/C/I enabled");
        uart_puts(b"MMU: 4GiB identity map on (Device-nGnRE / Normal WB / Normal NC)\r\n");
        uart_puts(b"RAM ");
        uart_hex64(ram_base);
        uart_puts(b"..");
        uart_hex64(ram_end);
        uart_puts(b"\r\n");
    }
}
