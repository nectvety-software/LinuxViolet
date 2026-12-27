//! AArch64 exception vectors for the UI/EL0 runtime.
//!
//! 16 slots of 128 B at 2048-byte alignment (slot 8 = 0x400 lower-EL AArch64
//! synchronous exception -> SVC #0 or EL0 fault). Full 800-byte frame:
//!   x0..x30 @ 0..248, sp_el0 @248, elr_el1 @256, spsr_el1 @264,
//!   q0..q31 @272..784, fpcr/fpsr @784..800 (all 16-byte aligned).

#![cfg(target_os = "none")]

use core::arch::global_asm;
use core::sync::atomic::{AtomicUsize, Ordering};
use qeaf_kernel::syscall::TrapFrame;

pub static SVC_HOOK: AtomicUsize = AtomicUsize::new(0);
pub static FATAL_HOOK: AtomicUsize = AtomicUsize::new(0);

global_asm!(
    r#"
    .section .text.ui_vectors, "ax"
    .balign 2048
    .global qeaf_ui_vectors
qeaf_ui_vectors:
    /* 0x000..0x180: Current EL using SP_EL0 */
    .balign 128
    b ui_vec_cur_sync
    .balign 128
    b ui_vec_eret
    .balign 128
    b ui_vec_eret
    .balign 128
    b ui_vec_cur_serr
    /* 0x200..0x380: Current EL using SP_ELx (kernel exceptions) */
    .balign 128
    b ui_vec_cur_sync
    .balign 128
    b ui_vec_eret
    .balign 128
    b ui_vec_eret
    .balign 128
    b ui_vec_cur_serr
    /* 0x400..0x580: Lower EL AArch64 */
    .balign 128
    b ui_vec_low64_sync
    .balign 128
    b ui_vec_eret
    .balign 128
    b ui_vec_eret
    .balign 128
    b ui_vec_low64_serr
    /* 0x600..0x780: Lower EL AArch32 */
    .balign 128
    b ui_vec_low32_sync
    .balign 128
    b ui_vec_eret
    .balign 128
    b ui_vec_eret
    .balign 128
    b ui_vec_low32_serr

    /* Common handlers placed in the 128-byte slot padding area after slot 15. */
ui_vec_eret:
    eret

ui_vec_cur_sync:
    mrs x0, esr_el1
    mrs x1, far_el1
    mrs x2, elr_el1
    mrs x3, spsr_el1
    mov x4, #1
    b   qeaf_ui_fatal_trap

ui_vec_cur_serr:
    mrs x0, esr_el1
    mrs x1, far_el1
    mrs x2, elr_el1
    mrs x3, spsr_el1
    mov x4, #4
    b   qeaf_ui_fatal_trap

ui_vec_low64_serr:
    mrs x0, esr_el1
    mrs x1, far_el1
    mrs x2, elr_el1
    mrs x3, spsr_el1
    mov x4, #5
    b   qeaf_ui_fatal_trap

ui_vec_low32_sync:
    mrs x0, esr_el1
    mrs x1, far_el1
    mrs x2, elr_el1
    mrs x3, spsr_el1
    mov x4, #3
    b   qeaf_ui_fatal_trap

ui_vec_low32_serr:
    mrs x0, esr_el1
    mrs x1, far_el1
    mrs x2, elr_el1
    mrs x3, spsr_el1
    mov x4, #6
    b   qeaf_ui_fatal_trap

ui_vec_low64_sync:
    sub     sp, sp, #800
    stp     x0, x1, [sp, #0]
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x9, [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x16, x17, [sp, #128]
    stp     x18, x19, [sp, #144]
    stp     x20, x21, [sp, #160]
    stp     x22, x23, [sp, #176]
    stp     x24, x25, [sp, #192]
    stp     x26, x27, [sp, #208]
    stp     x28, x29, [sp, #224]
    str     x30, [sp, #240]
    mrs     x9, sp_el0
    str     x9, [sp, #248]
    mrs     x9, elr_el1
    str     x9, [sp, #256]
    mrs     x9, spsr_el1
    str     x9, [sp, #264]

    stp     q0, q1, [sp, #272]
    stp     q2, q3, [sp, #304]
    stp     q4, q5, [sp, #336]
    stp     q6, q7, [sp, #368]
    stp     q8, q9, [sp, #400]
    stp     q10, q11, [sp, #432]
    stp     q12, q13, [sp, #464]
    stp     q14, q15, [sp, #496]
    stp     q16, q17, [sp, #528]
    stp     q18, q19, [sp, #560]
    stp     q20, q21, [sp, #592]
    stp     q22, q23, [sp, #624]
    stp     q24, q25, [sp, #656]
    stp     q26, q27, [sp, #688]
    stp     q28, q29, [sp, #720]
    stp     q30, q31, [sp, #752]
    mrs     x9, fpcr
    mrs     x10, fpsr
    str     x9, [sp, #784]
    str     x10, [sp, #792]

    mrs     x0, esr_el1
    lsr     x1, x0, #26
    and     x1, x1, #0x3f
    cmp     x1, #0x15
    b.ne    ui_vec_el0_fault

    mov     x0, sp
    bl      qeaf_ui_svc_trap
    b       ui_vec_restore

ui_vec_el0_fault:
    /* x0 already holds ESR_EL1 */
    mrs     x1, far_el1
    mrs     x2, elr_el1
    mrs     x3, spsr_el1
    mov     x4, #2
    bl      qeaf_ui_fatal_trap
    b       .

ui_vec_restore:
    ldr     x9, [sp, #248]
    msr     sp_el0, x9
    ldr     x9, [sp, #256]
    msr     elr_el1, x9
    ldr     x9, [sp, #264]
    msr     spsr_el1, x9

    ldr     x9, [sp, #784]
    ldr     x10, [sp, #792]
    msr     fpcr, x9
    msr     fpsr, x10
    ldp     q0, q1, [sp, #272]
    ldp     q2, q3, [sp, #304]
    ldp     q4, q5, [sp, #336]
    ldp     q6, q7, [sp, #368]
    ldp     q8, q9, [sp, #400]
    ldp     q10, q11, [sp, #432]
    ldp     q12, q13, [sp, #464]
    ldp     q14, q15, [sp, #496]
    ldp     q16, q17, [sp, #528]
    ldp     q18, q19, [sp, #560]
    ldp     q20, q21, [sp, #592]
    ldp     q22, q23, [sp, #624]
    ldp     q24, q25, [sp, #656]
    ldp     q26, q27, [sp, #688]
    ldp     q28, q29, [sp, #720]
    ldp     q30, q31, [sp, #752]

    ldp     x0, x1, [sp, #0]
    ldp     x2, x3, [sp, #16]
    ldp     x4, x5, [sp, #32]
    ldp     x6, x7, [sp, #48]
    ldp     x8, x9, [sp, #64]
    ldp     x10, x11, [sp, #80]
    ldp     x12, x13, [sp, #96]
    ldp     x14, x15, [sp, #112]
    ldp     x16, x17, [sp, #128]
    ldp     x18, x19, [sp, #144]
    ldp     x20, x21, [sp, #160]
    ldp     x22, x23, [sp, #176]
    ldp     x24, x25, [sp, #192]
    ldp     x26, x27, [sp, #208]
    ldp     x28, x29, [sp, #224]
    ldr     x30, [sp, #240]
    add     sp, sp, #800
    eret
    "#
);

extern "C" {
    pub static qeaf_ui_vectors: u8;
}

#[no_mangle]
pub extern "C" fn qeaf_ui_svc_trap(tf: *mut TrapFrame) {
    let f = SVC_HOOK.load(Ordering::Acquire);
    if f != 0 {
        let cb: extern "C" fn(*mut TrapFrame) = unsafe { core::mem::transmute(f) };
        cb(tf);
    }
}

#[no_mangle]
pub extern "C" fn qeaf_ui_fatal_trap(esr: u64, far: u64, elr: u64, spsr: u64, kind: u64) -> ! {
    let f = FATAL_HOOK.load(Ordering::Acquire);
    if f != 0 {
        let cb: extern "C" fn(u64, u64, u64, u64, u64) -> ! = unsafe { core::mem::transmute(f) };
        cb(esr, far, elr, spsr, kind);
    }
    loop { unsafe { core::arch::asm!("wfi", options(nostack, preserves_flags)); } }
}

pub fn enter_el0(entry: u64, sp: u64) -> ! {
    unsafe {
        core::arch::asm!(
            "msr sp_el0, {sp}",
            "msr elr_el1, {entry}",
            "msr spsr_el1, {spsr}",
            "isb",
            "eret",
            sp = in(reg) sp,
            entry = in(reg) entry,
            spsr = in(reg) 0x3c0u64,
            options(noreturn, nostack)
        );
    }
}
