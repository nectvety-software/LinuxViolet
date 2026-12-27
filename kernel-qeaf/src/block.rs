//! Bare-metal eMMC block driver for SM6150 / violet (`sdhci@7c4000`).
//!
//! Ground truth (live device + OTA DTB + vendor kernel):
//! * `androidboot.bootdevice=7c4000.sdhci`, `androidboot.fstab_suffix=emmc`,
//!   `/dev/mmcblk0` with 122142720 x 512 B sectors.
//! * DTB `/soc/sdhci@7c4000`: `qcom,sdhci-msm-v5`, `reg = <0x7c4000 0x1000>`,
//!   `qcom,bus-width = <8>`, `qcom,nonremovable`, `qcom,clk-rates` up to 384 MHz.
//! * `gcc-sm6150.c`: `GCC_SDCC1_APPS_CBCR = 0x12004`,
//!   `GCC_SDCC1_AHB_CBCR = 0x12008`, `GCC_SDCC1_ICE_CORE_CBCR = 0x1200c`.
//! * Register offsets/bits from vendor `drivers/mmc/host/sdhci.h`.
//!
//! Strategy: ABL already initialized eMMC to load the boot image, so `attach()`
//! first verifies the card with CMD13 (SEND_STATUS). Only if the card does not
//! answer does it attempt a conservative enumeration fallback. Data transfer uses
//! PIO (no ADMA/SMMU dependency) with 512-byte blocks and read-back verification
//! on writes.

use crate::fastboot::FlashError;

pub const BLOCK_SIZE: usize = 512;
pub const GCC_BASE: usize = 0x0010_0000;
pub const GCC_SDCC1_APPS_CBCR: usize = 0x12004;
pub const GCC_SDCC1_AHB_CBCR: usize = 0x12008;
pub const GCC_SDCC1_ICE_CORE_CBCR: usize = 0x1200c;
pub const BRANCH_CLK_OFF: u32 = 1 << 31;

// Standard SDHCI register offsets (vendor sdhci.h).
pub const SDHCI_DMA_ADDRESS: usize = 0x00;
pub const SDHCI_BLOCK_SIZE: usize = 0x04;
pub const SDHCI_BLOCK_COUNT: usize = 0x06;
pub const SDHCI_ARGUMENT: usize = 0x08;
pub const SDHCI_TRANSFER_MODE: usize = 0x0c;
pub const SDHCI_COMMAND: usize = 0x0e;
pub const SDHCI_RESPONSE: usize = 0x10;
pub const SDHCI_BUFFER: usize = 0x20;
pub const SDHCI_PRESENT_STATE: usize = 0x24;
pub const SDHCI_HOST_CONTROL: usize = 0x28;
pub const SDHCI_POWER_CONTROL: usize = 0x29;
pub const SDHCI_CLOCK_CONTROL: usize = 0x2c;
pub const SDHCI_TIMEOUT_CONTROL: usize = 0x2e;
pub const SDHCI_SOFTWARE_RESET: usize = 0x2f;
pub const SDHCI_INT_STATUS: usize = 0x30;
pub const SDHCI_INT_ENABLE: usize = 0x34;
pub const SDHCI_SIGNAL_ENABLE: usize = 0x38;
pub const SDHCI_HOST_CONTROL2: usize = 0x3e;
pub const SDHCI_CAPABILITIES: usize = 0x40;

// PRESENT_STATE bits
pub const SDHCI_CMD_INHIBIT: u32 = 1 << 0;
pub const SDHCI_DATA_INHIBIT: u32 = 1 << 1;
pub const SDHCI_SPACE_AVAILABLE: u32 = 1 << 10;
pub const SDHCI_DATA_AVAILABLE: u32 = 1 << 11;
pub const SDHCI_CARD_PRESENT: u32 = 1 << 16;

// HOST_CONTROL bits
pub const SDHCI_CTRL_4BITBUS: u8 = 0x02;
pub const SDHCI_CTRL_HISPD: u8 = 0x04;
pub const SDHCI_CTRL_8BITBUS: u8 = 0x20;

// POWER_CONTROL bits
pub const SDHCI_POWER_ON: u8 = 0x01;
pub const SDHCI_POWER_180: u8 = 0x0a;

// CLOCK_CONTROL bits
pub const SDHCI_CLOCK_INT_EN: u16 = 0x0001;
pub const SDHCI_CLOCK_INT_STABLE: u16 = 0x0002;
pub const SDHCI_CLOCK_CARD_EN: u16 = 0x0004;
pub const SDHCI_DIVIDER_SHIFT: u16 = 8;

// SOFTWARE_RESET bits
pub const SDHCI_RESET_ALL: u8 = 0x01;
pub const SDHCI_RESET_CMD: u8 = 0x02;
pub const SDHCI_RESET_DATA: u8 = 0x04;

// INT_STATUS bits
pub const SDHCI_INT_RESPONSE: u32 = 1 << 0;
pub const SDHCI_INT_DATA_END: u32 = 1 << 1;
pub const SDHCI_INT_ERROR: u32 = 1 << 15;
pub const SDHCI_INT_TIMEOUT: u32 = 1 << 16;
pub const SDHCI_INT_CRC: u32 = 1 << 17;
pub const SDHCI_INT_END_BIT: u32 = 1 << 18;
pub const SDHCI_INT_INDEX: u32 = 1 << 19;

// TRANSFER_MODE bits
pub const SDHCI_TRNS_BLK_CNT_EN: u16 = 0x02;
pub const SDHCI_TRNS_AUTO_CMD12: u16 = 0x04;
pub const SDHCI_TRNS_READ: u16 = 0x10;
pub const SDHCI_TRNS_MULTI: u16 = 0x20;

// COMMAND flags
pub const SDHCI_CMD_RESP_NONE: u16 = 0x00;
pub const SDHCI_CMD_RESP_LONG: u16 = 0x01;
pub const SDHCI_CMD_RESP_SHORT: u16 = 0x02;
pub const SDHCI_CMD_RESP_SHORT_BUSY: u16 = 0x03;
pub const SDHCI_CMD_CRC: u16 = 0x08;
pub const SDHCI_CMD_INDEX: u16 = 0x10;
pub const SDHCI_CMD_DATA: u16 = 0x20;

pub const SDHCI_MAKE_BLKSZ: u16 = 512; // DMA boundary 0, block length 512

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Error {
    NotReady,
    Timeout,
    CardError,
    InvalidArgument,
    Io,
}

impl Error {
    pub const fn as_str(&self) -> &'static str {
        match self {
            Error::NotReady => "eMMC not ready",
            Error::Timeout => "eMMC command timeout",
            Error::CardError => "eMMC card error",
            Error::InvalidArgument => "eMMC invalid argument",
            Error::Io => "eMMC I/O error",
        }
    }

    pub const fn to_flash_error(self) -> FlashError {
        match self {
            Error::Timeout | Error::CardError => FlashError::Io,
            Error::InvalidArgument => FlashError::OutOfRange,
            _ => FlashError::NotSupported,
        }
    }
}

pub trait Mmio {
    fn read8(&self, off: usize) -> u8;
    fn write8(&self, off: usize, val: u8);
    fn read16(&self, off: usize) -> u16;
    fn write16(&self, off: usize, val: u16);
    fn read32(&self, off: usize) -> u32;
    fn write32(&self, off: usize, val: u32);
    fn phys_read32(&self, addr: usize) -> u32;
    fn phys_write32(&self, addr: usize, val: u32);
    fn delay_us(&self, us: u64);
}

pub trait BlockDevice {
    fn capacity_blocks(&self) -> u64;
    fn read_blocks(&mut self, lba: u64, out: &mut [u8]) -> Result<(), Error>;
    fn write_blocks(&mut self, lba: u64, data: &[u8]) -> Result<(), Error>;
    /// Bring card/controller into ready state (default no-op for RAM disks).
    fn attach(&mut self) -> Result<(), Error> {
        Ok(())
    }
}

/// Physical MMIO backend used on AArch64 bare metal.
#[cfg(target_os = "none")]
pub struct HardwareMmio {
    pub base: usize,
}

#[cfg(target_os = "none")]
impl HardwareMmio {
    pub const fn new(base: usize) -> Self {
        Self { base }
    }
}

#[cfg(target_os = "none")]
impl Mmio for HardwareMmio {
    fn read8(&self, off: usize) -> u8 {
        unsafe { core::ptr::read_volatile((self.base + off) as *const u8) }
    }
    fn write8(&self, off: usize, val: u8) {
        unsafe { core::ptr::write_volatile((self.base + off) as *mut u8, val) }
    }
    fn read16(&self, off: usize) -> u16 {
        unsafe { core::ptr::read_volatile((self.base + off) as *const u16) }
    }
    fn write16(&self, off: usize, val: u16) {
        unsafe { core::ptr::write_volatile((self.base + off) as *mut u16, val) }
    }
    fn read32(&self, off: usize) -> u32 {
        unsafe { core::ptr::read_volatile((self.base + off) as *const u32) }
    }
    fn write32(&self, off: usize, val: u32) {
        unsafe { core::ptr::write_volatile((self.base + off) as *mut u32, val) }
    }
    fn phys_read32(&self, addr: usize) -> u32 {
        unsafe { crate::arch::r32(addr) }
    }
    fn phys_write32(&self, addr: usize, val: u32) {
        unsafe { crate::arch::w32(addr, val) }
    }
    fn delay_us(&self, us: u64) {
        crate::arch::delay_us(us);
    }
}

/// Decode eMMC CSD (128-bit big-endian, R2 response words) into 512-byte blocks.
pub fn csd_capacity_blocks(csd: &[u32; 4]) -> Option<u64> {
    match (csd[0] >> 30) & 3 {
        0 => {
            let read_bl_len = ((csd[0] >> 16) & 0xf) as u32;
            let c_size = (((csd[0] & 0x3ff) as u64) << 2) | ((csd[1] >> 30) as u64 & 3);
            let c_size_mult = ((csd[1] >> 15) & 7) as u32;
            let bytes = (c_size + 1) << (c_size_mult + 2 + read_bl_len);
            Some(bytes / BLOCK_SIZE as u64)
        }
        // eMMC CSD structure 1/2: C_SIZE = bits [69:48], unit = 512 KiB.
        1 | 2 => {
            let c_size = (((csd[1] & 0x3f) as u64) << 16) | ((csd[2] >> 16) as u64 & 0xffff);
            Some((c_size + 1) * 1024)
        }
        _ => None,
    }
}

pub const fn sdhci_cmd(index: u8, flags: u16) -> u16 {
    ((index as u16 & 0x3f) << 8) | (flags & 0xff)
}

pub struct SdhciMsm<M: Mmio> {
    mmio: M,
    rca: u16,
    capacity: u64,
    ready: bool,
}

const MAX_POLL: u32 = 200_000; // ~200 ms at 1 us/delay

impl<M: Mmio> SdhciMsm<M> {
    pub const fn new(mmio: M) -> Self {
        Self { mmio, rca: 0, capacity: 0, ready: false }
    }

    pub fn is_ready(&self) -> bool {
        self.ready
    }

    /// Ensure GCC SDCC1 clocks are ungated (ABL normally leaves them on).
    fn enable_clocks(&self) -> Result<(), Error> {
        for cbcr in [
            GCC_BASE + GCC_SDCC1_AHB_CBCR,
            GCC_BASE + GCC_SDCC1_APPS_CBCR,
            GCC_BASE + GCC_SDCC1_ICE_CORE_CBCR,
        ] {
            self.mmio.phys_write32(cbcr, 1);
            let mut ok = false;
            for _ in 0..1024 {
                if self.mmio.phys_read32(cbcr) & BRANCH_CLK_OFF == 0 {
                    ok = true;
                    break;
                }
                self.mmio.delay_us(1);
            }
            if !ok {
                return Err(Error::NotReady);
            }
        }
        Ok(())
    }

    fn wait_inhibit(&self, data: bool) -> Result<(), Error> {
        for _ in 0..MAX_POLL {
            let state = self.mmio.read32(SDHCI_PRESENT_STATE);
            let busy = (state & SDHCI_CMD_INHIBIT) != 0
                || (data && (state & SDHCI_DATA_INHIBIT) != 0);
            if !busy {
                return Ok(());
            }
            self.mmio.delay_us(1);
        }
        Err(Error::Timeout)
    }

    fn clear_interrupts(&self) {
        self.mmio.write32(SDHCI_INT_STATUS, 0xffff_ffff);
    }

    /// Send an SD/eMMC command and return the 4 response words (R1/R2/R3/R6).
    fn command(&self, index: u8, arg: u32, resp: u16, data: bool) -> Result<[u32; 4], Error> {
        self.wait_inhibit(data)?;
        self.clear_interrupts();
        self.mmio.write32(SDHCI_ARGUMENT, arg);
        // SDHCI 3.0 spec 2.1.14: CRC and Index check enable bits are ONLY set
        // for R1/R1b/R6/R7 (short responses with CRC/index). Setting them for
        // CMD0 (no response), CMD2/CMD9 (R2 long) or CMD1/CMD41 (R3 OCR) breaks
        // the controller's response acceptance.
        let mut cmd_flags = resp | if data { SDHCI_CMD_DATA } else { 0 };
        if (resp == SDHCI_CMD_RESP_SHORT || resp == SDHCI_CMD_RESP_SHORT_BUSY)
            && index != 1 && index != 41
        {
            // R1/R1b/R6 carry CRC+index; CMD1 (R3 OCR) and CMD41 do not.
            cmd_flags |= SDHCI_CMD_CRC | SDHCI_CMD_INDEX;
        }
        self.mmio.write16(SDHCI_COMMAND, sdhci_cmd(index, cmd_flags));
        for _ in 0..MAX_POLL {
            let status = self.mmio.read32(SDHCI_INT_STATUS);
            if status & (SDHCI_INT_ERROR | SDHCI_INT_TIMEOUT | SDHCI_INT_CRC
                | SDHCI_INT_END_BIT | SDHCI_INT_INDEX) != 0
            {
                self.clear_interrupts();
                self.mmio.write8(SDHCI_SOFTWARE_RESET, SDHCI_RESET_CMD | SDHCI_RESET_DATA);
                for _ in 0..10_000 {
                    if self.mmio.read8(SDHCI_SOFTWARE_RESET) & (SDHCI_RESET_CMD | SDHCI_RESET_DATA) == 0 {
                        break;
                    }
                    self.mmio.delay_us(1);
                }
                return Err(Error::CardError);
            }
            if status & SDHCI_INT_RESPONSE != 0 {
                let mut r = [0u32; 4];
                for (i, word) in r.iter_mut().enumerate() {
                    *word = self.mmio.read32(SDHCI_RESPONSE + i * 4);
                }
                return Ok(r);
            }
            self.mmio.delay_us(1);
        }
        Err(Error::Timeout)
    }

    fn wait_data_end(&self) -> Result<(), Error> {
        for _ in 0..MAX_POLL {
            let st = self.mmio.read32(SDHCI_INT_STATUS);
            if st & SDHCI_INT_ERROR != 0 {
                return Err(Error::CardError);
            }
            if st & SDHCI_INT_DATA_END != 0 {
                return Ok(());
            }
            self.mmio.delay_us(1);
        }
        Err(Error::Timeout)
    }

    fn pio_read_block(&self, out: &mut [u8]) -> Result<(), Error> {
        if out.len() < BLOCK_SIZE {
            return Err(Error::InvalidArgument);
        }
        for i in 0..(BLOCK_SIZE / 4) {
            let mut ready = false;
            for _ in 0..MAX_POLL {
                let st = self.mmio.read32(SDHCI_INT_STATUS);
                if st & SDHCI_INT_ERROR != 0 { return Err(Error::CardError); }
                if self.mmio.read32(SDHCI_PRESENT_STATE) & SDHCI_DATA_AVAILABLE != 0 { ready = true; break; }
                self.mmio.delay_us(1);
            }
            if !ready { return Err(Error::Timeout); }
            let w = self.mmio.read32(SDHCI_BUFFER);
            out[i * 4..i * 4 + 4].copy_from_slice(&w.to_le_bytes());
        }
        self.wait_data_end()
    }

    fn pio_write_block(&self, data: &[u8]) -> Result<(), Error> {
        if data.len() < BLOCK_SIZE {
            return Err(Error::InvalidArgument);
        }
        for i in 0..(BLOCK_SIZE / 4) {
            let mut ready = false;
            for _ in 0..MAX_POLL {
                let st = self.mmio.read32(SDHCI_INT_STATUS);
                if st & SDHCI_INT_ERROR != 0 { return Err(Error::CardError); }
                if self.mmio.read32(SDHCI_PRESENT_STATE) & SDHCI_SPACE_AVAILABLE != 0 { ready = true; break; }
                self.mmio.delay_us(1);
            }
            if !ready { return Err(Error::Timeout); }
            let mut b = [0u8; 4];
            b.copy_from_slice(&data[i * 4..i * 4 + 4]);
            self.mmio.write32(SDHCI_BUFFER, u32::from_le_bytes(b));
        }
        self.wait_data_end()
    }

    /// Single-block CMD17/CMD24 PIO transfers (avoids multi-block AUTO_CMD12 hazards).
    fn read_blocks_internal(&mut self, lba: u64, blocks: usize, out: &mut [u8]) -> Result<(), Error> {
        if !self.ready || blocks == 0 || out.len() < blocks * BLOCK_SIZE
            || lba.saturating_add(blocks as u64) > self.capacity
        {
            return Err(Error::InvalidArgument);
        }
        self.mmio.write16(SDHCI_BLOCK_SIZE, SDHCI_MAKE_BLKSZ);
        self.mmio.write16(SDHCI_BLOCK_COUNT, 1);
        for b in 0..blocks {
            self.wait_inhibit(true)?;
            self.clear_interrupts();
            self.mmio.write32(SDHCI_ARGUMENT, (lba + b as u64) as u32);
            self.mmio.write16(SDHCI_TRANSFER_MODE, SDHCI_TRNS_BLK_CNT_EN | SDHCI_TRNS_READ);
            self.mmio.write16(
                SDHCI_COMMAND,
                sdhci_cmd(17, SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX | SDHCI_CMD_DATA),
            );
            self.pio_read_block(&mut out[b * BLOCK_SIZE..(b + 1) * BLOCK_SIZE])?;
        }
        Ok(())
    }

    fn write_blocks_internal(&mut self, lba: u64, blocks: usize, data: &[u8]) -> Result<(), Error> {
        if !self.ready || blocks == 0 || data.len() < blocks * BLOCK_SIZE
            || lba.saturating_add(blocks as u64) > self.capacity
        {
            return Err(Error::InvalidArgument);
        }
        self.mmio.write16(SDHCI_BLOCK_SIZE, SDHCI_MAKE_BLKSZ);
        self.mmio.write16(SDHCI_BLOCK_COUNT, 1);
        for b in 0..blocks {
            self.wait_inhibit(true)?;
            self.clear_interrupts();
            self.mmio.write32(SDHCI_ARGUMENT, (lba + b as u64) as u32);
            self.mmio.write16(SDHCI_TRANSFER_MODE, SDHCI_TRNS_BLK_CNT_EN);
            self.mmio.write16(
                SDHCI_COMMAND,
                sdhci_cmd(24, SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX | SDHCI_CMD_DATA),
            );
            self.pio_write_block(&data[b * BLOCK_SIZE..(b + 1) * BLOCK_SIZE])?;
        }
        Ok(())
    }

    /// Attach to the eMMC already initialized by ABL, or run fallback enumeration.
    pub fn attach(&mut self) -> Result<(), Error> {
        self.enable_clocks()?;
        if self.mmio.read32(SDHCI_CAPABILITIES) == 0 {
            return Err(Error::NotReady);
        }
        self.mmio.write8(SDHCI_TIMEOUT_CONTROL, 0x0e);
        // ABL leaves eMMC in tran state with a non-zero RCA (typically 1 or 2).
        // CMD13 arg must be RCA<<16; arg 0 only works if RCA happened to be 0.
        // Also verify card is in tran state (R1 CURRENT_STATE bits[13:9] == 4)
        // or readystate (bit 8 READY_FOR_DATA set).
        for cand in [1u16, 2, 3, 0] {
            if let Ok(r) = self.command(13, (cand as u32) << 16, SDHCI_CMD_RESP_SHORT, false) {
                let cur_state = (r[0] >> 9) & 0x1f;
                if cur_state == 4 || (r[0] & (1 << 8)) != 0 {
                    self.rca = cand;
                    let rca_arg = (cand as u32) << 16;
                    if let Ok(csd) = self.command(9, rca_arg, SDHCI_CMD_RESP_LONG, false) {
                        if let Some(cap) = csd_capacity_blocks(&csd) {
                            self.capacity = cap;
                        }
                    }
                    if self.capacity > 0 {
                        self.ready = true;
                        // Ensure 512-byte block length (ABL normally sets 512).
                        let _ = self.command(16, BLOCK_SIZE as u32, SDHCI_CMD_RESP_SHORT, false);
                        self.mmio.write16(SDHCI_BLOCK_SIZE, SDHCI_MAKE_BLKSZ);
                        return Ok(());
                    }
                }
            }
        }
        self.enumerate_fallback()
    }

    /// Conservative enumeration fallback (only reached if ABL card state is unusable).
    fn enumerate_fallback(&mut self) -> Result<(), Error> {
        self.mmio.write8(SDHCI_SOFTWARE_RESET, SDHCI_RESET_ALL);
        for _ in 0..MAX_POLL {
            if self.mmio.read8(SDHCI_SOFTWARE_RESET) & SDHCI_RESET_ALL == 0 {
                break;
            }
            self.mmio.delay_us(1);
        }
        let base_mhz = ((self.mmio.read32(SDHCI_CAPABILITIES) >> 8) & 0xff) as u64;
        if base_mhz == 0 {
            return Err(Error::NotReady);
        }
        // Target 20 MHz default-speed SDCLK using SDHCI 10-bit divider
        // (bits[15:8] = low 8 bits, bits[7:6] = upper 2 bits).
        let div = ((base_mhz * 1000 + 19_999) / 20_000).clamp(1, 1023) as u16;
        let clk = SDHCI_CLOCK_INT_EN
            | (((div & 0xff) << 8) as u16)
            | (((div >> 8) & 3) << 6) as u16;
        self.mmio.write16(SDHCI_CLOCK_CONTROL, clk);
        for _ in 0..MAX_POLL {
            if self.mmio.read16(SDHCI_CLOCK_CONTROL) & SDHCI_CLOCK_INT_STABLE != 0 {
                break;
            }
            self.mmio.delay_us(1);
        }
        self.mmio.write16(SDHCI_CLOCK_CONTROL, clk | SDHCI_CLOCK_CARD_EN);
        self.mmio.write8(SDHCI_HOST_CONTROL, 0); // 1-bit bus for safe PIO bring-up
        self.mmio.write8(SDHCI_POWER_CONTROL, SDHCI_POWER_180 | SDHCI_POWER_ON);
        self.mmio.write8(SDHCI_TIMEOUT_CONTROL, 0x0e);
        self.mmio.delay_us(1000);

        self.command(0, 0, SDHCI_CMD_RESP_NONE, false)?; // GO_IDLE_STATE
        self.mmio.delay_us(1000);
        let mut ocr = 0u32;
        for _ in 0..30 {
            let r = self.command(1, 0x40ff_8000, SDHCI_CMD_RESP_SHORT, false)?;
            ocr = r[0];
            if ocr & (1 << 31) != 0 {
                break;
            }
            self.mmio.delay_us(2000);
        }
        if ocr & (1 << 31) == 0 {
            return Err(Error::NotReady);
        }
        self.command(2, 0, SDHCI_CMD_RESP_LONG, false)?; // ALL_SEND_CID
        let r3 = self.command(3, 0, SDHCI_CMD_RESP_SHORT, false)?; // SEND_RELATIVE_ADDR
        self.rca = (r3[0] >> 16) as u16;
        if self.rca == 0 {
            self.rca = 1;
        }
        let rca_arg = (self.rca as u32) << 16;
        let csd = self.command(9, rca_arg, SDHCI_CMD_RESP_LONG, false)?;
        self.capacity = csd_capacity_blocks(&csd).ok_or(Error::CardError)?;
        self.command(7, rca_arg, SDHCI_CMD_RESP_SHORT_BUSY, false)?; // SELECT_CARD
        self.command(16, BLOCK_SIZE as u32, SDHCI_CMD_RESP_SHORT, false)?; // SET_BLOCKLEN
        // Stay on 1-bit bus: switching eMMC bus width requires EXT_CSD byte 183
        // via CMD6 SWITCH (access=3), never SD ACMD6, and mismatched width breaks I/O.
        self.mmio.write16(SDHCI_BLOCK_SIZE, SDHCI_MAKE_BLKSZ);
        self.ready = true;
        Ok(())
    }
}

impl<M: Mmio> BlockDevice for SdhciMsm<M> {
    fn capacity_blocks(&self) -> u64 {
        self.capacity
    }

    fn attach(&mut self) -> Result<(), Error> {
        SdhciMsm::attach(self)
    }

    fn read_blocks(&mut self, lba: u64, out: &mut [u8]) -> Result<(), Error> {
        if out.len() % BLOCK_SIZE != 0 {
            return Err(Error::InvalidArgument);
        }
        self.read_blocks_internal(lba, out.len() / BLOCK_SIZE, out)
    }

    fn write_blocks(&mut self, lba: u64, data: &[u8]) -> Result<(), Error> {
        if data.len() % BLOCK_SIZE != 0 {
            return Err(Error::InvalidArgument);
        }
        const CHUNK_BLOCKS: usize = 16; // 8 KiB stack verification window
        let blocks = data.len() / BLOCK_SIZE;
        for start in (0..blocks).step_by(CHUNK_BLOCKS) {
            let n = (blocks - start).min(CHUNK_BLOCKS);
            let lo = start * BLOCK_SIZE;
            let hi = lo + n * BLOCK_SIZE;
            self.write_blocks_internal(lba + start as u64, n, &data[lo..hi])?;
            let mut check = [0u8; CHUNK_BLOCKS * BLOCK_SIZE];
            self.read_blocks_internal(lba + start as u64, n, &mut check[..n * BLOCK_SIZE])?;
            if &check[..n * BLOCK_SIZE] != &data[lo..hi] {
                return Err(Error::Io);
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::vec::Vec;

    #[test]
    fn csd_v2_capacity_matches_violet_emmc() {
        // 122142720 blocks => C_SIZE = 119279 = 0x1d24f.
        let c_size: u32 = 119_279;
        let csd = [0x4000_0000, c_size >> 16, (c_size & 0xffff) << 16, 0];
        assert_eq!(csd_capacity_blocks(&csd), Some(122_142_720));
    }

    #[test]
    fn csd_v1_capacity() {
        // READ_BL_LEN=9 (512 B), C_SIZE=4092 (10 low bits + 2 high bits), C_SIZE_MULT=4.
        let csd = [(9 << 16) | 0x3ff, (4 << 15), 0, 0];
        assert_eq!(csd_capacity_blocks(&csd), Some(261_952));
    }

    #[test]
    fn command_encoding() {
        assert_eq!(sdhci_cmd(0, SDHCI_CMD_RESP_NONE), 0x0000);
        assert_eq!(sdhci_cmd(13, SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX), 0x0d1a);
        assert_eq!(
            sdhci_cmd(17, SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX | SDHCI_CMD_DATA),
            0x113a
        );
    }

    use std::cell::RefCell;

    struct FakeMmio {
        regs: RefCell<Vec<u32>>,
        storage: RefCell<Vec<u8>>,
        fifo: RefCell<Vec<u8>>,
        write_fifo: RefCell<Vec<u8>>,
        lba: std::cell::Cell<u32>,
        block_count: std::cell::Cell<usize>,
    }
    impl FakeMmio {
        fn new() -> Self {
            let mut regs = vec![0u32; 0x100];
            regs[SDHCI_CAPABILITIES / 4] = 0x0040_0080;
            Self {
                regs: RefCell::new(regs),
                storage: RefCell::new(vec![0u8; 16 * BLOCK_SIZE]),
                fifo: RefCell::new(Vec::new()),
                write_fifo: RefCell::new(Vec::new()),
                lba: std::cell::Cell::new(0),
                block_count: std::cell::Cell::new(0),
            }
        }
        fn set_int(&self, bits: u32) {
            self.regs.borrow_mut()[SDHCI_INT_STATUS / 4] |= bits;
        }
    }
    impl Mmio for FakeMmio {
        fn read8(&self, off: usize) -> u8 { self.regs.borrow()[off / 4] as u8 }
        fn write8(&self, off: usize, val: u8) {
            self.regs.borrow_mut()[off / 4] = val as u32;
            if off == SDHCI_SOFTWARE_RESET { self.regs.borrow_mut()[SDHCI_SOFTWARE_RESET / 4] = 0; }
        }
        fn read16(&self, off: usize) -> u16 {
            let shift = if off & 2 != 0 { 16 } else { 0 };
            ((self.regs.borrow()[off / 4] >> shift) & 0xffff) as u16
        }
        fn write16(&self, off: usize, val: u16) {
            let shift = if off & 2 != 0 { 16 } else { 0 };
            let mut r = self.regs.borrow_mut();
            r[off / 4] = (r[off / 4] & !(0xffffu32 << shift)) | ((val as u32) << shift);
            drop(r);
            if off == SDHCI_COMMAND {
                let idx = (val >> 8) & 0x3f;
                match idx {
                    13 => {
                        // R1: CURRENT_STATE = tran (4 << 9), READY_FOR_DATA = 1.
                        self.regs.borrow_mut()[SDHCI_RESPONSE / 4] = 0x0000_0900;
                        self.set_int(SDHCI_INT_RESPONSE);
                    }
                    9 => {
                        // CSD v2 with C_SIZE = 0 => 1024 blocks capacity.
                        self.regs.borrow_mut()[SDHCI_RESPONSE / 4] = 0x4000_0000;
                        self.regs.borrow_mut()[SDHCI_RESPONSE / 4 + 1] = 0;
                        self.regs.borrow_mut()[SDHCI_RESPONSE / 4 + 2] = 0;
                        self.regs.borrow_mut()[SDHCI_RESPONSE / 4 + 3] = 0;
                        self.set_int(SDHCI_INT_RESPONSE);
                    }
                    17 | 24 => {
                        let lba = self.regs.borrow()[SDHCI_ARGUMENT / 4];
                        // BLOCK_COUNT is high halfword of the 32-bit word at 0x04.
                        let blocks = ((self.regs.borrow()[SDHCI_BLOCK_COUNT / 4] >> 16) & 0xffff) as usize;
                        self.lba.set(lba);
                        self.block_count.set(blocks);
                        let n = blocks * BLOCK_SIZE;
                        let start = lba as usize * BLOCK_SIZE;
                        let end = start + n;
                        self.fifo.borrow_mut().clear();
                        self.write_fifo.borrow_mut().clear();
                        if idx == 17 {
                            *self.fifo.borrow_mut() = self.storage.borrow()[start..end].to_vec();
                            self.regs.borrow_mut()[SDHCI_PRESENT_STATE / 4] |= SDHCI_DATA_AVAILABLE;
                        } else {
                            self.regs.borrow_mut()[SDHCI_PRESENT_STATE / 4] |= SDHCI_SPACE_AVAILABLE;
                        }
                        self.regs.borrow_mut()[SDHCI_RESPONSE / 4] = 0;
                        self.set_int(SDHCI_INT_RESPONSE);
                    }
                    _ => self.set_int(SDHCI_INT_RESPONSE),
                }
            }
        }
        fn read32(&self, off: usize) -> u32 {
            if off == SDHCI_BUFFER {
                let mut fifo = self.fifo.borrow_mut();
                let mut w = [0u8; 4];
                if fifo.len() >= 4 {
                    w.copy_from_slice(&fifo.drain(..4).collect::<Vec<u8>>());
                }
                if fifo.is_empty() {
                    self.regs.borrow_mut()[SDHCI_PRESENT_STATE / 4] &= !SDHCI_DATA_AVAILABLE;
                    self.set_int(SDHCI_INT_DATA_END);
                }
                return u32::from_le_bytes(w);
            }
            self.regs.borrow()[off / 4]
        }
        fn write32(&self, off: usize, val: u32) {
            let mut r = self.regs.borrow_mut();
            if off == SDHCI_INT_STATUS {
                r[SDHCI_INT_STATUS / 4] &= !val;
                return;
            }
            if off == SDHCI_BUFFER {
                let n = self.block_count.get() * BLOCK_SIZE;
                let mut wf = self.write_fifo.borrow_mut();
                wf.extend_from_slice(&val.to_le_bytes());
                if wf.len() >= n {
                    let start = self.lba.get() as usize * BLOCK_SIZE;
                    self.storage.borrow_mut()[start..start + n].copy_from_slice(&wf[..n]);
                    r[SDHCI_PRESENT_STATE / 4] &= !SDHCI_SPACE_AVAILABLE;
                    r[SDHCI_INT_STATUS / 4] |= SDHCI_INT_DATA_END;
                }
                return;
            }
            r[off / 4] = val;
        }
        fn phys_read32(&self, _: usize) -> u32 { 0 }
        fn phys_write32(&self, _: usize, _: u32) {}
        fn delay_us(&self, _: u64) {}
    }

    #[test]
    fn attach_read_write_blocks_with_readback() {
        let mut dev = SdhciMsm::new(FakeMmio::new());
        dev.attach().unwrap();
        assert_eq!(dev.capacity_blocks(), 1024);
        let mut pattern = [0u8; 3 * BLOCK_SIZE];
        for (i, b) in pattern.iter_mut().enumerate() { *b = (i % 251) as u8; }
        dev.write_blocks(4, &pattern).unwrap();
        let mut out = [0u8; 3 * BLOCK_SIZE];
        dev.read_blocks(4, &mut out).unwrap();
        assert_eq!(out, pattern);
        assert_eq!(dev.read_blocks(1020, &mut [0u8; BLOCK_SIZE * 8]), Err(Error::InvalidArgument));
    }

    #[test]
    fn command_flags_respect_r1_vs_r2_vs_r3() {
        let mmio = FakeMmio::new();
        let mut dev = SdhciMsm::new(mmio);
        dev.enable_clocks().unwrap();
        dev.command(0, 0, SDHCI_CMD_RESP_NONE, false).unwrap();
        let cmd0 = dev.mmio.read16(SDHCI_COMMAND);
        assert_eq!(cmd0 & (SDHCI_CMD_CRC | SDHCI_CMD_INDEX), 0);
        dev.command(1, 0x40ff_8000, SDHCI_CMD_RESP_SHORT, false).unwrap();
        let cmd1 = dev.mmio.read16(SDHCI_COMMAND);
        assert_eq!(cmd1 & (SDHCI_CMD_CRC | SDHCI_CMD_INDEX), 0);
        dev.command(2, 0, SDHCI_CMD_RESP_LONG, false).unwrap();
        let cmd2 = dev.mmio.read16(SDHCI_COMMAND);
        assert_eq!(cmd2 & (SDHCI_CMD_CRC | SDHCI_CMD_INDEX), 0);
        dev.command(13, 0x10000, SDHCI_CMD_RESP_SHORT, false).unwrap();
        let cmd13 = dev.mmio.read16(SDHCI_COMMAND);
        assert_ne!(cmd13 & (SDHCI_CMD_CRC | SDHCI_CMD_INDEX), 0);
    }
}
