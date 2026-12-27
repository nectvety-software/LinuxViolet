//! AArch64 primitives for `kernel-qeaf` (SM6150 / violet).
//! UART `0x880000` TX FIFO `+0x700` and PSCI `SYSTEM_RESET` were proven on the
//! device in P0/P1; the vector table and MMU are new in P2.

#![cfg(target_os = "none")]

use core::arch::global_asm;

pub const UART_BASE: usize = 0x0088_0000;
pub const SE_GENI_TX_FIFO: usize = UART_BASE + 0x700;

/// Kernel MMIO window in TTBR1 (`T1SZ=25` -> high 512 GiB). Physical MMIO
/// `[0, 0x4000_0000)` is mapped at `KMMIO_VA + pa` as Device-nGnRE EL1-only,
/// while TTBR0 holds only EL0 user pages (`< 2 GiB`) and EL1 DDR identity map
/// (`>= 0x8000_0000`) with zero low-MMIO user exposure.
pub const KMMIO_VA: usize = 0xffff_ffc0_0000_0000;

pub static MMU_ACTIVE: core::sync::atomic::AtomicBool =
    core::sync::atomic::AtomicBool::new(false);

#[inline(always)]
pub fn mmio_addr(pa: usize) -> usize {
    if pa < 0x8000_0000 && MMU_ACTIVE.load(core::sync::atomic::Ordering::Relaxed) {
        KMMIO_VA + pa
    } else {
        pa
    }
}

#[inline(always)]
pub unsafe fn r32(addr: usize) -> u32 {
    core::ptr::read_volatile(mmio_addr(addr) as *const u32)
}

#[inline(always)]
pub unsafe fn w32(addr: usize, v: u32) {
    core::ptr::write_volatile(mmio_addr(addr) as *mut u32, v);
}

#[inline(always)]
pub unsafe fn uart_puts(bytes: &[u8]) {
    // Raw QUP UART FIFO writes without verifying the QUPv3 clock can stall
    // the AHB interconnect when the serial clock is gated. Disabled until
    // QUP clocks are explicitly brought up; early_screen is used instead.
    let _ = bytes;
}

pub fn hex_byte(v: u8) -> u8 {
    const H: &[u8; 16] = b"0123456789abcdef";
    H[(v & 0xf) as usize]
}

pub fn uart_hex32(v: u32) {
    let mut s = [0u8; 10];
    s[0] = b'0';
    s[1] = b'x';
    for i in 0..8 {
        s[2 + i] = hex_byte((v >> (28 - i * 4)) as u8);
    }
    unsafe { uart_puts(&s); }
}

pub fn uart_hex64(v: u64) {
    let mut s = [0u8; 18];
    s[0] = b'0';
    s[1] = b'x';
    for i in 0..16 {
        s[2 + i] = hex_byte((v >> (60 - i * 4)) as u8);
    }
    unsafe { uart_puts(&s); }
}

#[inline(always)]
pub unsafe fn dsb_sy() {
    core::arch::asm!("dsb sy", options(nostack, preserves_flags));
}

#[inline(always)]
pub unsafe fn isb() {
    core::arch::asm!("isb", options(nostack, preserves_flags));
}

#[inline(always)]
pub unsafe fn dc_cvac(addr: usize) {
    core::arch::asm!("dc cvac, {0}", in(reg) addr, options(nostack, preserves_flags));
}

#[inline(always)]
pub unsafe fn clean_dcache_range(start: usize, end: usize) {
    let mut a = start & !63;
    while a < end {
        dc_cvac(a);
        a += 64;
    }
    dsb_sy();
}

#[inline(always)]
pub unsafe fn dc_ivac(addr: usize) {
    core::arch::asm!("dc ivac, {0}", in(reg) addr, options(nostack, preserves_flags));
}

#[inline(always)]
pub unsafe fn invalidate_dcache_range(start: usize, end: usize) {
    let mut a = start & !63;
    while a < end {
        dc_ivac(a);
        a += 64;
    }
    dsb_sy();
}

#[inline(always)]
pub unsafe fn ic_iallu() {
    core::arch::asm!("ic iallu", options(nostack, preserves_flags));
}

#[inline(always)]
pub unsafe fn set_vbar_el1(ptr: usize) {
    core::arch::asm!("msr vbar_el1, {0}", in(reg) ptr, options(nostack, preserves_flags));
}

#[inline]
pub fn arch_counter() -> u64 {
    let v: u64;
    unsafe { core::arch::asm!("mrs {0}, cntpct_el0", out(reg) v) };
    v
}

#[inline]
pub fn arch_counter_freq() -> u64 {
    let v: u64;
    unsafe { core::arch::asm!("mrs {0}, cntfrq_el0", out(reg) v) };
    v
}

/// Polled elapsed-time delay using `CNTPCT_EL0` (timer interrupt masked).
pub fn delay_us(us: u64) {
    let freq = arch_counter_freq();
    if freq == 0 {
        for _ in 0..(us * 8) {
            unsafe { core::arch::asm!("nop", options(nostack, preserves_flags)) };
        }
        return;
    }
    let ticks = ((freq as u128 * us as u128) / 1_000_000) as u64;
    let start = arch_counter();
    while arch_counter().wrapping_sub(start) < ticks {
        unsafe { core::arch::asm!("nop", options(nostack, preserves_flags)) };
    }
}

pub fn delay_ms(ms: u64) {
    delay_us(ms.saturating_mul(1000));
}

/// PSCI 0.2+ SYSTEM_RESET over SMC (`method = "smc"` in violet DTB).
pub fn psci_system_reset() -> i64 {
    let mut ret: i64;
    unsafe {
        core::arch::asm!(
            "smc #0",
            inout("x0") 0x8400_0009u64 => ret,
            inout("x1") 0u64 => _,
            inout("x2") 0u64 => _,
            inout("x3") 0u64 => _,
            options(nostack)
        );
    }
    ret
}

global_asm!(
    r#"
    .section .text.vectors, "ax"
    .balign 2048
    .global qeaf_vectors
qeaf_vectors:
    .rept 16
    b       qeaf_exception_common
    .fill   31, 4, 0
    .endr

qeaf_exception_common:
    /* Immediate proof-of-exception marker: bright red pixel at (0,0), no stack. */
    movz    x9, #0x0000, lsl #16
    movk    x9, #0x9c00, lsl #16
    movz    x10, #0x0010
    str     w10, [x9]
    mrs     x0, esr_el1
    mrs     x1, far_el1
    mrs     x2, elr_el1
    mrs     x3, spsel
    bl      rust_exception
1:  wfi
    b       1b
    "#
);

extern "C" {
    pub static qeaf_vectors: u8;
}

#[no_mangle]
pub extern "C" fn rust_exception(esr: u64, far: u64, elr: u64, spsel: u64) -> ! {
    unsafe {
        crate::early_screen::paint_exception(esr, far, elr, spsel);
        uart_puts(b"\r\nQEAF EXCEPTION esr=");
        uart_hex64(esr);
        uart_puts(b" far=");
        uart_hex64(far);
        uart_puts(b" elr=");
        uart_hex64(elr);
        uart_puts(b" spsel=");
        uart_hex64(spsel);
        uart_puts(b"\r\n");
        crate::crash_reboot::write_crash_and_reboot(
            crate::crash_reboot::CRASH_KIND_EXCEPTION, 0, esr, far, elr,
        )
    }
}
