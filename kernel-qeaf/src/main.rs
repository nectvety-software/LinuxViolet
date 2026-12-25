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

#[no_mangle]
pub extern "C" fn rust_main() -> ! {
    uart_puts(b"\r\nkernel QEAF 0.1 - Rust no_std bring-up on SM6150\r\n");
    uart_puts(b"P0: Image header valid, stack up, UART alive.\r\n");
    uart_puts(b"Halted (P1 adds GIC, timer, PMIC reboot).\r\n");
    loop {
        unsafe { core::arch::asm!("wfi") };
    }
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    uart_puts(b"kernel QEAF panic\r\n");
    loop {
        unsafe { core::arch::asm!("wfi") };
    }
}
