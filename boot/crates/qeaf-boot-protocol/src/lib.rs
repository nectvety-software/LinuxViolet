//! QEAF bare-metal boot handoff ABI shared by UEFI, stage-2 bootloader and
//! `kernel-qeaf`.
//!
//! Calling convention at kernel entry (`_start`):
//! * `x0` = physical address of the Flattened Device Tree (DTB)
//! * `x1` = physical address of a `#[repr(C)] BootInfo` (identity mapped or
//!   mapped by caller with MMU off / 1:1)
//! * MMU is OFF, D-cache is OFF, I-cache may be ON, interrupts masked (DAIF).

#![cfg_attr(not(test), no_std)]

pub const BOOT_INFO_MAGIC: u32 = 0x5145_4146; // ASCII "QEAF"
pub const BOOT_INFO_VERSION: u32 = 1;
pub const CMDLINE_MAX: usize = 512;
pub const BOOTLOADER_NAME_MAX: usize = 32;

pub const BOOT_REASON_COLD: u32 = 0;
pub const BOOT_REASON_FASTBOOT: u32 = 2;
pub const BOOT_REASON_RECOVERY: u32 = 3;
pub const BOOT_REASON_UEFI: u32 = 4;

pub const BOOT_FLAG_HAS_FRAMEBUFFER: u32 = 1 << 0;
pub const BOOT_FLAG_HAS_INITRD: u32 = 1 << 1;
pub const BOOT_FLAG_FROM_UEFI: u32 = 1 << 2;
pub const BOOT_FLAG_FROM_STAGE2: u32 = 1 << 3;
pub const BOOT_FLAG_ENTER_FASTBOOT: u32 = 1 << 4;

/// Pixel format codes in `FramebufferInfo::format`.
/// `FB_FORMAT_XRGB8888` means a 32-bit little-endian word `0x00RRGGBB`
/// (byte 0 = Blue, byte 1 = Green, byte 2 = Red, byte 3 = X/unused).
pub const FB_FORMAT_XRGB8888: u32 = 0;
pub const FB_FORMAT_RGB565: u32 = 1;
/// UEFI GOP `PixelRedGreenBlueReserved8BitPerColor` (enum 0: byte 0 = R, 1 = G, 2 = B).
pub const FB_FORMAT_UEFI_RGBX8888: u32 = 3;
/// UEFI GOP `PixelBlueGreenRedReserved8BitPerColor` (enum 1: byte 0 = B, 1 = G, 2 = R).
pub const FB_FORMAT_UEFI_BGRX8888: u32 = 4;

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct FramebufferInfo {
    pub addr: u64,
    pub width: u32,
    pub height: u32,
    /// In pixels, not bytes.
    pub stride: u32,
    pub bpp: u32,
    pub format: u32,
    pub flags: u32,
    pub reserved: u32,
}

impl FramebufferInfo {
    pub const NONE: Self = Self {
        addr: 0, width: 0, height: 0, stride: 0, bpp: 0,
        format: FB_FORMAT_XRGB8888, flags: 0, reserved: 0,
    };

    pub const fn is_valid(&self) -> bool {
        self.addr != 0 && self.width > 0 && self.height > 0
            && self.stride >= self.width && (self.bpp == 32 || self.bpp == 16)
    }
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct BootInfo {
    pub magic: u32,
    pub version: u32,
    pub struct_size: u32,
    pub flags: u32,
    pub boot_reason: u32,
    pub reserved0: u32,
    pub kernel_addr: u64,
    pub kernel_size: u64,
    pub dtb_addr: u64,
    pub dtb_size: u64,
    pub initrd_addr: u64,
    pub initrd_size: u64,
    /// Optional unpacked initramfs cpio range left in RAM by the bootloader.
    pub cpio_addr: u64,
    pub cpio_size: u64,
    pub ram_base: u64,
    pub ram_size: u64,
    pub framebuffer: FramebufferInfo,
    pub cmdline: [u8; CMDLINE_MAX],
    pub bootloader_name: [u8; BOOTLOADER_NAME_MAX],
}

impl BootInfo {
    pub const fn new() -> Self {
        Self {
            magic: BOOT_INFO_MAGIC,
            version: BOOT_INFO_VERSION,
            struct_size: core::mem::size_of::<Self>() as u32,
            flags: 0,
            boot_reason: BOOT_REASON_COLD,
            reserved0: 0,
            kernel_addr: 0,
            kernel_size: 0,
            dtb_addr: 0,
            dtb_size: 0,
            initrd_addr: 0,
            initrd_size: 0,
            cpio_addr: 0,
            cpio_size: 0,
            ram_base: 0x8000_0000,
            ram_size: 0,
            framebuffer: FramebufferInfo::NONE,
            cmdline: [0u8; CMDLINE_MAX],
            bootloader_name: [0u8; BOOTLOADER_NAME_MAX],
        }
    }

    pub fn validate(&self) -> Result<(), BootInfoError> {
        if self.magic != BOOT_INFO_MAGIC {
            return Err(BootInfoError::BadMagic);
        }
        if self.version != BOOT_INFO_VERSION {
            return Err(BootInfoError::UnsupportedVersion(self.version));
        }
        if self.struct_size as usize != core::mem::size_of::<Self>() {
            return Err(BootInfoError::BadStructSize);
        }
        Ok(())
    }

    pub fn set_cmdline(&mut self, cmdline: &[u8]) -> bool {
        let n = cmdline.len().min(CMDLINE_MAX - 1);
        self.cmdline = [0u8; CMDLINE_MAX];
        self.cmdline[..n].copy_from_slice(&cmdline[..n]);
        true
    }

    pub fn cmdline_str(&self) -> Option<&str> {
        let end = self.cmdline.iter().position(|&b| b == 0).unwrap_or(CMDLINE_MAX);
        core::str::from_utf8(&self.cmdline[..end]).ok()
    }

    pub fn set_bootloader_name(&mut self, name: &[u8]) {
        let n = name.len().min(BOOTLOADER_NAME_MAX - 1);
        self.bootloader_name = [0u8; BOOTLOADER_NAME_MAX];
        self.bootloader_name[..n].copy_from_slice(&name[..n]);
    }

    pub fn bootloader_str(&self) -> &str {
        let end = self.bootloader_name.iter().position(|&b| b == 0)
            .unwrap_or(BOOTLOADER_NAME_MAX);
        core::str::from_utf8(&self.bootloader_name[..end]).unwrap_or("qeaf")
    }
}

impl Default for BootInfo {
    fn default() -> Self {
        Self::new()
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum BootInfoError {
    BadMagic,
    UnsupportedVersion(u32),
    BadStructSize,
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn layout_and_validation() {
        let mut b = BootInfo::new();
        assert_eq!(b.validate(), Ok(()));
        assert_eq!(b.struct_size as usize, core::mem::size_of::<BootInfo>());
        b.set_cmdline(b"qeaf.kernel=1 console=ttyMSM0");
        assert_eq!(b.cmdline_str(), Some("qeaf.kernel=1 console=ttyMSM0"));
        b.set_bootloader_name(b"qeaf-bootloader");
        assert_eq!(b.bootloader_str(), "qeaf-bootloader");
        let mut bad = b;
        bad.magic = 0;
        assert_eq!(bad.validate(), Err(BootInfoError::BadMagic));
        let mut bad2 = b;
        bad2.version = 99;
        assert_eq!(bad2.validate(), Err(BootInfoError::UnsupportedVersion(99)));
    }

    #[test]
    fn cmdline_is_bounded_and_nul_terminated() {
        let mut b = BootInfo::new();
        b.set_cmdline(&[b'x'; CMDLINE_MAX + 50]);
        assert_eq!(b.cmdline[CMDLINE_MAX - 1], 0);
        assert_eq!(b.cmdline_str().unwrap().len(), CMDLINE_MAX - 1);
    }
}
