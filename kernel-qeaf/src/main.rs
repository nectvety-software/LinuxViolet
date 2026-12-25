//! kernel QEAF — phase 0: a Rust `no_std` ARM64 image that the existing ABL
//! boot chain can load in place of the Linux Image, with the Linux arm64
//! Image header so `boot.img` stays a normal Android v2 boot image.
//!
//! It does exactly one thing today: bring up a stack, write a banner to the
//! SM6150 GENI console UART (`qupv3_se0_2uart`, 0x880000) and spin. That is
//! enough to prove the boot chain jumps into code we built ourselves.
#![no_std]
#![no_main]

use core::arch::global_asm;
use core::panic::PanicInfo;

const UART_BASE: usize = 0x0088_0000;
const SE_GENI_TX_FIFO: usize = UART_BASE + 0x700;

/// Linux arm64 Image header, 64 bytes exactly (Documentation/arm64/booting.rst):
///   code0: `b _start` (0x40, straight after this header)
///   image_size is patched by build.sh; flags == 0 means LE, 4 KiB pages and
///   "load the image anywhere"; magic "ARM\x64" at offset 0x38.
#[link_section = ".head"]
#[used]
static IMG_HEAD: [u32; 16] = [
    0x1400_0010, // code0: b +0x40
    0x0000_0000, // code1
    0x0000_0000, // text_offset (low)
    0x0000_0000, // text_offset (high)
    0x0000_0000, // image_size (low, patched by build.sh)
    0x0000_0000, // image_size (high)
    0x0000_0000, // flags (low)
    0x0000_0000, // flags (high)
    0x0000_0000, // res2
    0x0000_0000,
    0x0000_0000, // res3
    0x0000_0000,
    0x0000_0000, // res4
    0x0000_0000,
    0x644d_5241, // magic "ARM\x64"
    0x0000_0000, // res5 (PE header offset, unused)
];

global_asm!(
    r#"
    .section .text.boot, "ax"
    .global _start
_start:
    adrp    x0, .Lstack_top
    add     x0, x0, :lo12:.Lstack_top
    mov     sp, x0
    bl      rust_main
1:  wfi
    b       1b

    .section .bss.stack, "aw", @nobits
    .balign 4096
    .space 65536
.Lstack_top:
    "#
);

#[inline(always)]
unsafe fn uart_tx(byte: u8) {
    core::ptr::write_volatile(SE_GENI_TX_FIFO as *mut u32, byte as u32);
}

fn uart_puts(bytes: &[u8]) {
    for &b in bytes {
        unsafe { uart_tx(b) };
    }
}

/// ARM generic timer counter (`CNTPCT_EL0`) and its frequency (`CNTFRQ_EL0`).
fn arch_counter() -> u64 {
    let v: u64;
    unsafe { core::arch::asm!("mrs {0}, cntpct_el0", out(reg) v) };
    v
}

fn arch_counter_freq() -> u64 {
    let v: u64;
    unsafe { core::arch::asm!("mrs {0}, cntfrq_el0", out(reg) v) };
    v
}

/// PSCI 0.2+ SYSTEM_RESET over SMC (the device tree declares the conduit as
/// `method = "smc"`). Returns only if firmware refused the call.
fn psci_system_reset() -> i64 {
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

/// Minimal GICv3 distributor enable (SM6150: GICD at 0x17a00000). Enough for
/// later phases to route the architected timer PPI; no interrupt is unmasked
/// yet, so this only proves the MMIO mapping works without faulting.
fn gicv3_init() {
    const GICD_CTLR: usize = 0x17a0_0000;
    unsafe {
        let ctlr = core::ptr::read_volatile(GICD_CTLR as *const u32);
        core::ptr::write_volatile(GICD_CTLR as *mut u32, ctlr | 0x2); // EnableGrp1NS
    }
}

/* ---------- boot splash framebuffer (ABL continuous splash) ----------
 * The bootloader leaves the boot logo scanning out of the reserved
 * `cont_splash_region` at 0x9c0_0000 (15 MiB, sm6150.dtsi). Painting into it
 * gives kernel QEAF its first visible output before it owns the DPU. */
const SPLASH: usize = 0x9c00_0000;
const SCR_W: usize = 1080;
const SCR_H: usize = 2340;

const GLYPHS: [[u8; 7]; 6] = [
    [0b01110, 0b10001, 0b10001, 0b10101, 0b10010, 0b01101, 0b00000], // Q
    [0b11111, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000, 0b00000], // E
    [0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b00000], // A
    [0b11111, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000, 0b00000], // F
    [0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b00000], // P
    [0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b01110, 0b00000], // 1
];

fn splash_pixel(x: usize, y: usize, rgb: u32) {
    if x >= SCR_W || y >= SCR_H {
        return;
    }
    unsafe {
        core::ptr::write_volatile((SPLASH as *mut u32).add(y * SCR_W + x), 0xff00_0000 | rgb);
    }
}

fn splash_fill(x: usize, y: usize, w: usize, h: usize, rgb: u32) {
    for py in y..(y + h).min(SCR_H) {
        for px in x..(x + w).min(SCR_W) {
            splash_pixel(px, py, rgb);
        }
    }
}

fn splash_text(text: &[u8], x0: usize, y0: usize, scale: usize, rgb: u32) {
    let mut cx = x0;
    for &ch in text {
        if ch == b' ' {
            cx += 4 * scale;
            continue;
        }
        let idx = match ch {
            b'Q' => 0,
            b'E' => 1,
            b'A' => 2,
            b'F' => 3,
            b'P' => 4,
            b'1' => 5,
            _ => continue,
        };
        for (row, bits) in GLYPHS[idx].iter().enumerate() {
            for col in 0..5 {
                if bits & (0x10 >> col) != 0 {
                    splash_fill(cx + col * scale, y0 + row * scale, scale, scale, rgb);
                }
            }
        }
        cx += 6 * scale;
    }
}

/// P1.5: show a boot card on the panel the bootloader left scanning out.
fn splash_show() {
    splash_fill(0, 0, SCR_W, SCR_H, 0x0010_1418);
    splash_fill(0, SCR_H * 3 / 4, SCR_W, SCR_H / 4, 0x0f3f_6f);
    splash_text(b"QEAF 1", 120, 900, 24, 0x00f0_60a0);
    splash_text(b"EAF", 120, 1300, 14, 0x00ff_ffff);
}

#[no_mangle]
pub extern "C" fn rust_main() -> ! {
    uart_puts(b"\r\nkernel QEAF 0.1 - Rust no_std bring-up on SM6150\r\n");
    uart_puts(b"P0: Image header valid, stack up, UART alive.\r\n");

    gicv3_init();
    splash_show();
    uart_puts(b"P1.5: splash painted into 0x9c000000\r\n");
    let freq = arch_counter_freq();
    let start = arch_counter();
    let deadline = start.saturating_add(freq.saturating_mul(20));
    uart_puts(b"P1: GICv3 enabled, waiting 20 s on the arch timer\r\n");
    while arch_counter() < deadline {
        unsafe { core::arch::asm!("nop") };
    }
    uart_puts(b"P1: PSCI SYSTEM_RESET (smc 0x84000009)\r\n");
    let rc = psci_system_reset();
    uart_puts(b"P1: PSCI reset returned, retrying\r\n");
    let _ = rc;
    loop {
        let _ = psci_system_reset();
        let t = arch_counter();
        while arch_counter() < t.saturating_add(freq.saturating_mul(20)) {
            unsafe { core::arch::asm!("nop") };
        }
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    uart_puts(b"kernel QEAF panic\r\n");
    loop {
        unsafe { core::arch::asm!("wfi") };
    }
}
