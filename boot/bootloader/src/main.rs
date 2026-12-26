//! `qeaf-bootloader` — Rust stage-2 ARM64 bootloader loaded by ABL as an
//! Android boot image kernel.
//!
//! ABL already verified the boot image against the device's AVB / Secure Boot
//! policy. This loader:
//!   1. reads the FDT and `/chosen` initrd handed over by ABL (`x0`, `x1`),
//!   2. unpacks a `newc` cpio initramfs containing `kernel.bin`, optional
//!      `MANIFEST.SHA256` and `bootargs.txt`,
//!   3. verifies SHA-256 and the ARM64 Image header (`ARM\x64`),
//!   4. patches `/memory` in place if the OTA DTB has zero placeholder cells,
//!   5. copies the kernel to a safe RAM region, cleans D-cache to PoC, builds a
//!      `BootInfo`, and jumps with `x0` = DTB and `x1` = `BootInfo*`.
//!
//! It never writes to `xbl`, `abl`, `tz`, `modem`, `persist` or `userdata`.

#![cfg_attr(target_os = "none", no_std)]
#![cfg_attr(target_os = "none", no_main)]

#[cfg(target_os = "none")]
use core::panic::PanicInfo;

use qeaf_boot_protocol::{
    BootInfo, FB_FORMAT_XRGB8888, BOOT_FLAG_FROM_STAGE2, BOOT_FLAG_HAS_FRAMEBUFFER,
    BOOT_FLAG_HAS_INITRD, BOOT_REASON_COLD,
};
use qeaf_fdt::{Fdt, NodeRecord};

#[cfg(target_os = "none")]
const DEFAULT_CMDLINE: &[u8] =
    b"console=ttyMSM0,115200n8 earlycon=msm_geni_serial,0x880000 qeaf.kernel=1";
#[cfg(target_os = "none")]
const UART_TX_FIFO: usize = 0x0088_0000 + 0x700;
#[cfg(target_os = "none")]
const DEFAULT_RAM_BASE: u64 = 0x8000_0000;
#[cfg(target_os = "none")]
const DEFAULT_RAM_SIZE: u64 = 0x8000_0000;
const KERNEL_STAGE_OFFSET: u64 = 0x0400_0000; // +64 MiB, clear of ABL's load window

#[cfg(not(target_os = "none"))]
fn main() {}

#[cfg(target_arch = "aarch64")]
core::arch::global_asm!(
    r#"
    .section .head, "ax"
    .global _start
_head:
    b       _start

    .section .text.boot, "ax"
    .global _start
    .global jump_to_kernel
_start:
    /* Preserve ABL handoff: x0 = DTB, x1 = BootInfo* (or 0). */
    mov     x19, x0
    mov     x20, x1

    /* Zero .bss (8-byte aligned by linker.ld) before touching any statics. */
    adrp    x1, __bss_start
    add     x1, x1, :lo12:__bss_start
    adrp    x2, __bss_end
    add     x2, x2, :lo12:__bss_end
1:  cmp     x1, x2
    b.hs    2f
    str     xzr, [x1], #8
    b       1b
2:  adrp    x0, .Lstack_top
    add     x0, x0, :lo12:.Lstack_top
    mov     sp, x0

    mov     x0, x19
    mov     x1, x20
    bl      rust_main
3:  wfi
    b       3b

    /* x0 = kernel entry, x1 = dtb phys, x2 = BootInfo phys */
jump_to_kernel:
    msr     daifset, #0xf
    mov     x3, x0
    mov     x0, x1
    mov     x1, x2
    mrs     x2, sctlr_el1
    movz    x3, #5
    bic     x2, x2, x3              /* clear M (MMU) and C (D-cache) */
    msr     sctlr_el1, x2
    dsb     sy
    tlbi    vmalle1
    dsb     ish
    isb
    br      x3

    .section .bss.stack, "aw", @nobits
    .balign 4096
    .space 131072
.Lstack_top:
    "#
);

/// Linux arm64 Image header so ABL accepts this file as a boot.img kernel.
#[cfg(target_arch = "aarch64")]
#[link_section = ".head"]
#[used]
static IMG_HEAD: [u32; 16] = [
    0x1400_0010, // code0: b +0x40 -> _start
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0x644d_5241, // magic "ARM\x64" at offset 0x38
    0,           // res5 at 0x3c
];

#[cfg(target_arch = "aarch64")]
extern "C" {
    fn jump_to_kernel(entry: u64, dtb: u64, info: u64) -> !;
}

#[cfg(target_os = "none")]
static mut FDT_SLOTS: [NodeRecord; 4096] = [NodeRecord::EMPTY; 4096];
#[cfg(target_os = "none")]
static mut BOOT_INFO: BootInfo = BootInfo::new();

#[inline(always)]
#[cfg(target_arch = "aarch64")]
unsafe fn uart_puts(bytes: &[u8]) {
    for &b in bytes {
        core::ptr::write_volatile(UART_TX_FIFO as *mut u32, b as u32);
    }
}

#[inline(always)]
#[cfg(target_arch = "aarch64")]
unsafe fn be32_at(addr: usize, v: u32) {
    let b = v.to_be_bytes();
    for (i, byte) in b.iter().enumerate() {
        core::ptr::write_volatile((addr + i) as *mut u8, *byte);
    }
}

#[cfg(target_arch = "aarch64")]
unsafe fn clean_dcache_range(mut start: usize, end: usize) {
    start &= !63;
    while start < end {
        core::arch::asm!("dc cvac, {0}", in(reg) start, options(nostack, preserves_flags));
        start += 64;
    }
    core::arch::asm!("dsb sy", options(nostack, preserves_flags));
}

/// Patch `/memory@...` `reg` in place when ABL left the OTA DTB placeholder zeros.
#[cfg(target_arch = "aarch64")]
unsafe fn patch_dtb_memory(dtb: usize) -> bool {
    let slots = &mut *core::ptr::addr_of_mut!(FDT_SLOTS);
    let Ok(fdt) = Fdt::parse(core::slice::from_raw_parts(dtb as *const u8, 1024 * 1024), slots) else {
        return false;
    };
    if fdt.ram().map_or(false, |(_, size)| size > 0) {
        return true; // already patched by ABL
    }
    let Some(mem) = fdt.child_unit(0, "memory") else { return false };
    let Some(reg_off) = fdt.prop_value_offset(mem, "reg") else { return false };
    let ac = fdt.prop_u32(fdt.parent(mem).unwrap_or(0), "#address-cells").unwrap_or(2) as usize;
    let sc = fdt.prop_u32(fdt.parent(mem).unwrap_or(0), "#size-cells").unwrap_or(1) as usize;
    if ac != 2 || sc != 2 {
        return false;
    }
    be32_at(dtb + reg_off + 4, (DEFAULT_RAM_BASE >> 32) as u32);
    be32_at(dtb + reg_off + 8, DEFAULT_RAM_BASE as u32);
    be32_at(dtb + reg_off + 12, (DEFAULT_RAM_SIZE >> 32) as u32);
    be32_at(dtb + reg_off + 16, DEFAULT_RAM_SIZE as u32);
    true
}

/// Find a `kernel.bin` + `MANIFEST.SHA256` entry and verify digest.
pub fn verify_manifest(archive: &[u8], payload_name: &str, payload: &[u8]) -> Result<bool, &'static str> {
    let Some(manifest) = qeaf_cpio::find_file(archive, "MANIFEST.SHA256")
        .map_err(|_| "invalid cpio before MANIFEST.SHA256")?
    else {
        return Ok(false); // manifest optional
    };
    let text = core::str::from_utf8(manifest.data).map_err(|_| "manifest not UTF-8")?;
    for line in text.lines() {
        let line = line.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let mut parts = line.split_whitespace();
        let (Some(hex), Some(name)) = (parts.next(), parts.next()) else { continue };
        if name.trim_start_matches('*').trim_start_matches("./") != payload_name {
            continue;
        }
        let expected = qeaf_sha256::from_hex(hex.as_bytes()).ok_or("bad sha256 hex")?;
        let actual = qeaf_sha256::sha256(payload);
        return Ok(expected == actual);
    }
    Err("payload not listed in MANIFEST.SHA256")
}

/// Choose a 2 MiB-aligned staging destination that does not collide with initrd.
pub fn choose_kernel_destination(
    ram_base: u64, ram_size: u64, image_size: u64, initrd: Option<(u64, u64)>,
) -> Option<u64> {
    let align = 0x20_0000u64;
    let end = ram_base.checked_add(ram_size)?;
    let mut cand = (ram_base + KERNEL_STAGE_OFFSET + align - 1) & !(align - 1);
    if let Some((ir_start, ir_len)) = initrd {
        let ir_end = ir_start.saturating_add(ir_len);
        if cand < ir_end && cand.saturating_add(image_size) > ir_start {
            cand = (ir_end + align - 1) & !(align - 1);
        }
    }
    if cand < ram_base + 0x10_0000 {
        return None; // never stomp ABL's bootloader load window
    }
    if cand.checked_add(image_size)? <= end {
        Some(cand)
    } else {
        None
    }
}

pub fn arm64_image_size(image: &[u8]) -> Option<usize> {
    if image.len() < 64 || &image[0x38..0x3c] != b"ARM\x64" {
        return None;
    }
    let sz = u64::from_le_bytes(image[0x10..0x18].try_into().ok()?) as usize;
    if sz < image.len() { return None; }
    Some(sz)
}

#[cfg(target_os = "none")]
#[no_mangle]
pub extern "C" fn rust_main(dtb_phys: usize, _prev_info: usize) -> ! {
    unsafe {
        uart_puts(b"\r\nqeaf-bootloader 0.1 (Rust no_std, no Linux)\r\n");
        if dtb_phys == 0 {
            uart_puts(b"FAIL: ABL did not pass a DTB in x0\r\n");
            loop { core::arch::asm!("wfi"); }
        }
        let dtb_len = u32::from_be_bytes(core::slice::from_raw_parts(dtb_phys as *const u8, 8)[4..8].try_into().unwrap()) as usize;
        let dtb_slice = core::slice::from_raw_parts(dtb_phys as *const u8, dtb_len);
        let (ram_base, ram_size) = {
            let slots = &mut *core::ptr::addr_of_mut!(FDT_SLOTS);
            match Fdt::parse(dtb_slice, slots) {
                Ok(fdt) => fdt.ram().unwrap_or((DEFAULT_RAM_BASE, DEFAULT_RAM_SIZE)),
                Err(_) => (DEFAULT_RAM_BASE, DEFAULT_RAM_SIZE),
            }
        };
        uart_puts(b"DTB ok, RAM base/size read\r\n");
        if ram_size == 0 || !patch_dtb_memory(dtb_phys) {
            uart_puts(b"WARN: /memory patch skipped\r\n");
        }
        let slots = &mut *core::ptr::addr_of_mut!(FDT_SLOTS);
        let (initrd_start, initrd_len, splash) = match Fdt::parse(dtb_slice, slots) {
            Ok(fdt) => {
                let (start, len) = fdt.initrd_range().unwrap_or((0, 0));
                let splash = fdt.cont_splash_base();
                (start, len, splash)
            }
            Err(_) => (0, 0, None),
        };
        if initrd_len == 0 {
            uart_puts(b"FAIL: no /chosen linux,initrd-start/end (initramfs missing)\r\n");
            loop { core::arch::asm!("wfi"); }
        }
        let cpio = core::slice::from_raw_parts(initrd_start as *const u8, initrd_len as usize);
        let Some(kernel) = qeaf_cpio::find_file(cpio, "kernel.bin")
            .map_err(|_| ()).ok().flatten()
        else {
            uart_puts(b"FAIL: kernel.bin not found in initramfs\r\n");
            loop { core::arch::asm!("wfi"); }
        };
        let Some(image_size) = arm64_image_size(kernel.data) else {
            uart_puts(b"FAIL: kernel.bin is not an ARM64 Image\r\n");
            loop { core::arch::asm!("wfi"); }
        };
        match verify_manifest(cpio, "kernel.bin", kernel.data) {
            Ok(true) => uart_puts(b"SHA256 kernel.bin: OK\r\n"),
            Ok(false) => {
                uart_puts(b"FAIL: kernel.bin SHA256 mismatch\r\n");
                loop { core::arch::asm!("wfi"); }
            }
            Err(_) => {
                uart_puts(b"FAIL: MANIFEST.SHA256 malformed\r\n");
                loop { core::arch::asm!("wfi"); }
            }
        }
        let dst = match choose_kernel_destination(ram_base, ram_size, image_size as u64, Some((initrd_start, initrd_len as u64))) {
            Some(d) => d as usize,
            None => {
                uart_puts(b"FAIL: no safe RAM window for kernel\r\n");
                loop { core::arch::asm!("wfi"); }
            }
        };
        core::ptr::copy_nonoverlapping(kernel.data.as_ptr(), dst as *mut u8, kernel.data.len());
        core::ptr::write_bytes((dst + kernel.data.len()) as *mut u8, 0, image_size - kernel.data.len());
        clean_dcache_range(dst, dst + image_size);
        clean_dcache_range(dtb_phys, dtb_phys + dtb_len);

        let info = &mut *core::ptr::addr_of_mut!(BOOT_INFO);
        *info = BootInfo::new();
        info.flags = BOOT_FLAG_FROM_STAGE2 | BOOT_FLAG_HAS_INITRD;
        info.boot_reason = BOOT_REASON_COLD;
        info.kernel_addr = dst as u64;
        info.kernel_size = image_size as u64;
        info.dtb_addr = dtb_phys as u64;
        info.dtb_size = dtb_len as u64;
        info.initrd_addr = initrd_start;
        info.initrd_size = initrd_len as u64;
        info.cpio_addr = initrd_start;
        info.cpio_size = initrd_len as u64;
        info.ram_base = ram_base;
        info.ram_size = ram_size;
        if let Some((fb_base, _fb_size)) = splash {
            info.framebuffer.addr = fb_base;
            info.framebuffer.width = 1080;
            info.framebuffer.height = 2340;
            info.framebuffer.stride = 1080;
            info.framebuffer.bpp = 32;
            info.framebuffer.format = FB_FORMAT_XRGB8888;
            info.flags |= BOOT_FLAG_HAS_FRAMEBUFFER;
        }
        if let Some(args) = qeaf_cpio::find_file(cpio, "bootargs.txt").ok().flatten() {
            let n = args.data.len().min(info.cmdline.len() - 1);
            info.cmdline[..n].copy_from_slice(&args.data[..n]);
        } else {
            info.set_cmdline(DEFAULT_CMDLINE);
        }
        info.set_bootloader_name(b"qeaf-bootloader");
        uart_puts(b"Jump to kernel-qeaf: x0=DTB x1=BootInfo\r\n");
        jump_to_kernel(dst as u64, dtb_phys as u64, core::ptr::addr_of_mut!(*info) as u64);
    }
}

#[cfg(target_os = "none")]
#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    unsafe { uart_puts(b"qeaf-bootloader PANIC\r\n") };
    loop { unsafe { core::arch::asm!("wfi"); } }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn manifest_verification() {
        let k = b"ARM\x64 kernel payload bytes";
        let hex = qeaf_sha256::to_hex(&qeaf_sha256::sha256(k));
        let mut manifest = Vec::new();
        manifest.extend_from_slice(format!("{}  kernel.bin\n", String::from_utf8_lossy(&hex)).as_bytes());
        // Minimal cpio containing MANIFEST.SHA256 only (used to verify parser path)
        let mut archive = Vec::new();
        let name = b"MANIFEST.SHA256\0";
        let name_pad = (4 - (110 + name.len()) % 4) % 4;
        let data_pad = (4 - manifest.len() % 4) % 4;
        let hex8 = |v: usize| format!("{:08X}", v);
        archive.extend_from_slice(b"070701");
        archive.extend_from_slice(b"00000001"); // ino
        archive.extend_from_slice(b"00000000"); // uid
        archive.extend_from_slice(b"00000000"); // gid
        archive.extend_from_slice(b"00000001"); // nlink
        archive.extend_from_slice(b"000001A4"); // mode 0644
        archive.extend_from_slice(b"00000000"); // mtime
        archive.extend_from_slice(hex8(manifest.len()).as_bytes());
        for _ in 0..4 { archive.extend_from_slice(b"00000000"); }
        archive.extend_from_slice(hex8(name.len()).as_bytes());
        archive.extend_from_slice(b"00000000");
        archive.extend_from_slice(name);
        archive.resize(archive.len() + name_pad, 0);
        archive.extend_from_slice(&manifest);
        archive.resize(archive.len() + data_pad, 0);
        assert_eq!(verify_manifest(&archive, "kernel.bin", k), Ok(true));
        assert_eq!(verify_manifest(&archive, "kernel.bin", b"tampered"), Ok(false));
    }

    #[test]
    fn destination_avoids_initrd_and_abl_window() {
        let d = choose_kernel_destination(0x8000_0000, 0x8000_0000, 0x100_0000, None).unwrap();
        assert!(d >= 0x8000_0000 + 0x400_0000);
        assert_eq!(d % 0x20_0000, 0);
        let d2 = choose_kernel_destination(0x8000_0000, 0x8000_0000, 0x100_0000, Some((d, 0x100_0000))).unwrap();
        assert!(d2 >= d + 0x100_0000);
        assert!(choose_kernel_destination(0x8000_0000, 0x100_0000, 0x100_0000, None).is_none());
    }

    #[test]
    fn arm64_header_validation() {
        let mut img = vec![0u8; 64];
        assert_eq!(arm64_image_size(&img), None);
        img[0x38..0x3c].copy_from_slice(b"ARM\x64");
        img[0x10..0x18].copy_from_slice(&100usize.to_le_bytes());
        assert_eq!(arm64_image_size(&img), Some(100));
        img[0x10..0x18].copy_from_slice(&10usize.to_le_bytes());
        assert_eq!(arm64_image_size(&img), None);
    }
}
