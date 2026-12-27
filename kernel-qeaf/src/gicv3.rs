//! GICv3 init for SM6150 (GICD `0x17a00000`, GICR `0x17a60000`, stride `0x20000`).
//! Interrupts remain masked in DAIF until drivers register handlers; this only
//! brings the distributor, redistributor and CPU interface out of reset.

#![cfg(target_os = "none")]

use crate::arch::{delay_us, r32, uart_hex32, uart_puts, w32};

const GICD_BASE: usize = 0x17a0_0000;
const GICR_BASE: usize = 0x17a6_0000;
const GICD_CTLR: usize = 0x0000;
const GICD_TYPER: usize = 0x0004;
const GICR_WAKER: usize = 0x0018;
const GICD_CTLR_ENABLE_GRP1NS: u32 = 1 << 1;
const GICD_CTLR_ARE_NS: u32 = 1 << 4;
const GICR_WAKER_PROCESSOR_SLEEP: u32 = 1 << 1;
const GICR_WAKER_CHILDREN_ASLEEP: u32 = 1 << 2;

pub fn init() {
    unsafe {
        // Enable affinity routing and non-secure Group 1 distributor.
        let ctlr = r32(GICD_BASE + GICD_CTLR);
        w32(GICD_BASE + GICD_CTLR, ctlr | GICD_CTLR_ENABLE_GRP1NS | GICD_CTLR_ARE_NS);

        // Wake this CPU's redistributor.
        let waker = r32(GICR_BASE + GICR_WAKER);
        w32(GICR_BASE + GICR_WAKER, waker & !GICR_WAKER_PROCESSOR_SLEEP);
        for _ in 0..1000 {
            if r32(GICR_BASE + GICR_WAKER) & GICR_WAKER_CHILDREN_ASLEEP == 0 {
                break;
            }
            delay_us(10);
        }

        // System register CPU interface: SRE, PMR=0xff, enable Group 1.
        core::arch::asm!(
            "mrs {0}, icc_sre_el1",
            "orr {0}, {0}, #1",
            "msr icc_sre_el1, {0}",
            "isb",
            "mov {0}, #0xff",
            "msr icc_pmr_el1, {0}",
            "mov {0}, #1",
            "msr icc_igrpen1_el1, {0}",
            "isb",
            out(reg) _,
            options(nostack, preserves_flags)
        );
        uart_puts(b"GICv3: distributor+wake+ICC ready, typer=");
        uart_hex32(r32(GICD_BASE + GICD_TYPER));
        uart_puts(b"\r\n");
    }
}
