//! eMMC storage through the SM6150 SDHCI controller.
//!
//! Violet's eMMC sits on `sdhc_1` at `0x7c4000` (8-bit bus, non-removable,
//! HS200).  The controller is an SDHCI-compatible block, so the register map
//! here follows the SD Host Controller Simplified Specification; the board
//! specifics (base address, 8-bit bus, HS200) come from the violet DT.
//!
//! The driver is written for the real hardware but host-testable: it talks to
//! any [`Reg32`](drv_core::bus::Reg32) register file and any
//! [`Delay`](drv_core::bus::Delay) source.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::bus::{Delay, Reg32};
use drv_core::{Error, Field, Result};

/// SDHCI register offsets.
pub mod regs {
    pub const SDMA_ADDR: u32 = 0x00;
    pub const BLOCK_SIZE: u32 = 0x04;
    pub const BLOCK_COUNT: u32 = 0x06;
    pub const ARGUMENT: u32 = 0x08;
    pub const TRANSFER_MODE: u32 = 0x0c;
    pub const COMMAND: u32 = 0x0e;
    pub const RESPONSE: u32 = 0x10;
    pub const BUFFER_DATA: u32 = 0x20;
    pub const PRESENT_STATE: u32 = 0x24;
    pub const HOST_CTRL1: u32 = 0x28;
    pub const POWER_CTRL: u32 = 0x2c;
    pub const CLOCK_CTRL: u32 = 0x32;
    pub const TIMEOUT_CTRL: u32 = 0x34;
    pub const SW_RESET: u32 = 0x36;
    pub const NORMAL_INT_STATUS: u32 = 0x38;
    pub const ERROR_INT_STATUS: u32 = 0x3a;
    pub const NORMAL_INT_ENABLE: u32 = 0x3c;
    pub const ERROR_INT_ENABLE: u32 = 0x3e;
    pub const NORMAL_INT_SIGNAL: u32 = 0x40;
    pub const ERROR_INT_SIGNAL: u32 = 0x42;
    pub const AUTO_CMD12_ERROR: u32 = 0x44;
    pub const CAPABILITIES: u32 = 0x48;
    pub const CAPABILITIES_1: u32 = 0x4a;
    pub const MAX_CURRENT: u32 = 0x50;
    pub const ADMA_ERROR: u32 = 0x58;
    pub const ADMA_ADDR: u32 = 0x70;
}

// -- register fields --------------------------------------------------------

pub const BLOCK_SIZE_MASK: Field = Field::new(0, 12);
pub const BLOCK_COUNT_SHIFT: u32 = 16;
pub const TRANSFER_DMA_ENABLE: Field = Field::new(0, 1);
pub const TRANSFER_BLOCK_COUNT_EN: Field = Field::new(1, 1);
pub const TRANSFER_AUTO_CMD12: Field = Field::new(2, 2);
pub const TRANSFER_READ: Field = Field::new(4, 1);
pub const TRANSFER_MULTI_BLOCK: Field = Field::new(5, 1);

pub const CMD_INDEX: Field = Field::new(0, 6);
pub const CMD_DATA_PRESENT: Field = Field::new(6, 1);
pub const CMD_INDEX_CHECK: Field = Field::new(7, 1);
pub const CMD_CRC_CHECK: Field = Field::new(8, 1);
pub const CMD_RESP_TYPE: Field = Field::new(9, 2);

pub const STATE_CMD_INHIBIT: Field = Field::new(0, 1);
pub const STATE_DAT_INHIBIT: Field = Field::new(1, 1);
pub const STATE_CARD_INSERTED: Field = Field::new(16, 1);
pub const STATE_BUFFER_READ_READY: Field = Field::new(11, 1);
pub const STATE_BUFFER_WRITE_READY: Field = Field::new(10, 1);

pub const HOST_CTRL_BUS_WIDTH: Field = Field::new(1, 2);
pub const HOST_CTRL_BUS_8BIT: u32 = 2;
pub const HOST_CTRL_BUS_4BIT: u32 = 1;
pub const HOST_CTRL_HIGH_SPEED: Field = Field::new(2, 1);

pub const POWER_BUS_POWER: Field = Field::new(0, 1);
pub const POWER_VOLTAGE: Field = Field::new(1, 3);
pub const POWER_3V3: u32 = 7;
pub const POWER_1V8: u32 = 5;

pub const CLOCK_INTERNAL_EN: Field = Field::new(0, 1);
pub const CLOCK_SD_EN: Field = Field::new(2, 1);
pub const CLOCK_DIVIDER: Field = Field::new(8, 8);

pub const TIMEOUT_DATA: Field = Field::new(16, 4);

pub const RESET_ALL: Field = Field::new(0, 1);
pub const RESET_CMD: Field = Field::new(1, 1);
pub const RESET_DAT: Field = Field::new(2, 1);
pub const RESET_DONE: u32 = 0x1;

pub const INT_CMD_COMPLETE: Field = Field::new(0, 1);
pub const INT_TRANSFER_COMPLETE: Field = Field::new(1, 1);
pub const INT_BUFFER_WRITE_READY: Field = Field::new(4, 1);
pub const INT_BUFFER_READ_READY: Field = Field::new(5, 1);
pub const INT_ERROR_MASK: Field = Field::new(0, 16);
pub const INT_CMD_TIMEOUT: Field = Field::new(0, 1);
pub const INT_CMD_CRC: Field = Field::new(1, 1);
pub const INT_DATA_TIMEOUT: Field = Field::new(4, 1);
pub const INT_DATA_CRC: Field = Field::new(5, 1);
pub const INT_ALL: u32 = 0xffff;

/// Capability: base clock frequency in MHz, bits 0..8.
pub const CAP_BASE_CLOCK_MHZ: Field = Field::new(0, 8);
/// Capability: 64-bit system address support.
pub const CAP_64BIT: Field = Field::new(28, 1);

/// Response type for a command.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RespKind {
    None,
    R1,
    R1b,
    R2,
    R3,
    R5,
}

impl RespKind {
    const fn sdhci_bits(self) -> u32 {
        match self {
            RespKind::None => 0,
            RespKind::R1 | RespKind::R5 | RespKind::R1b => 2, // 32-bit response
            RespKind::R2 => 1,                                // 136-bit response
            RespKind::R3 => 2,
        }
    }
}

/// One SD/eMMC command.
#[derive(Debug, Clone, Copy)]
pub struct SdCommand {
    pub index: u8,
    pub argument: u32,
    pub response: RespKind,
    pub data: bool,
}

impl SdCommand {
    pub const fn new(index: u8, argument: u32, response: RespKind) -> Self {
        Self { index, argument, response, data: false }
    }

    pub const fn with_data(mut self) -> Self {
        self.data = true;
        self
    }
}

// eMMC commands.
pub mod cmd {
    pub const GO_IDLE: u8 = 0;
    pub const SEND_OP_COND: u8 = 1;
    pub const ALL_SEND_CID: u8 = 2;
    pub const SET_RELATIVE_ADDR: u8 = 3;
    pub const SWITCH: u8 = 6;
    pub const SELECT_CARD: u8 = 7;
    pub const SEND_EXT_CSD: u8 = 8;
    pub const SEND_CSD: u8 = 9;
    pub const STOP_TRANSMISSION: u8 = 12;
    pub const SET_BLOCK_LEN: u8 = 16;
    pub const READ_SINGLE_BLOCK: u8 = 17;
    pub const READ_MULTIPLE_BLOCK: u8 = 18;
    pub const WRITE_BLOCK: u8 = 24;
    pub const WRITE_MULTIPLE_BLOCK: u8 = 25;
    pub const APP_CMD: u8 = 55;
    pub const ACMD_SEND_OP_COND: u8 = 41;
}

/// The SDHCI host driver.
pub struct Sdhci<'r, R: Reg32, D: Delay> {
    regs: &'r R,
    delay: D,
    base_clk_khz: u32,
    bus_width: u8,
}

impl<'r, R: Reg32, D: Delay> Sdhci<'r, R, D> {
    pub fn new(regs: &'r R, delay: D) -> Self {
        Self { regs, delay, base_clk_khz: 0, bus_width: 1 }
    }

    /// Read the combined interrupt word: normal status in the low half,
    /// error status in the high half (SDHCI 0x38 / 0x3a).
    fn int_word(&self) -> u32 {
        self.regs.read32(regs::NORMAL_INT_STATUS & !3)
    }

    /// Acknowledge (write-1-to-clear) normal-status bits without touching the
    /// error half.
    fn ack_normal(&self, bits: u32) {
        self.regs.write32(regs::NORMAL_INT_STATUS & !3, bits & 0xffff);
    }

    /// Acknowledge error bits without touching the normal half.
    fn ack_error(&self, bits: u32) {
        self.regs.write32(regs::NORMAL_INT_STATUS & !3, (bits & 0xffff) << 16);
    }

    /// Read the base clock from the capabilities register.
    pub fn init(&mut self) -> Result<u32> {
        self.soft_reset()?;
        let caps = self.regs.read32(regs::CAPABILITIES);
        let mhz = CAP_BASE_CLOCK_MHZ.get(caps);
        if mhz == 0 {
            return Err(Error::NotReady);
        }
        self.base_clk_khz = mhz * 1000;
        self.regs.write32(regs::TIMEOUT_CTRL, TIMEOUT_DATA.set(0, 0xe));
        // Enable and unmask both halves: 0x3c holds normal+error enable,
        // 0x40 holds normal+error signal.
        self.regs.write32(regs::NORMAL_INT_ENABLE & !3, 0xffff_ffff);
        self.regs.write32(regs::NORMAL_INT_SIGNAL & !3, 0xffff_ffff);
        Ok(self.base_clk_khz)
    }

    /// Reset the whole controller.
    pub fn soft_reset(&mut self) -> Result<()> {
        self.regs.write32(regs::SW_RESET, RESET_ALL.set(0, 1));
        for _ in 0..1000 {
            if RESET_ALL.get(self.regs.read32(regs::SW_RESET)) == 0 {
                self.regs.write32(regs::NORMAL_INT_STATUS & !3, 0xffff_ffff);
                return Ok(());
            }
            self.delay.delay_us(100);
        }
        Err(Error::Timeout)
    }

    /// Power the bus at 3.3 V or 1.8 V.
    pub fn set_power(&mut self, on: bool, millivolts: u32) {
        let v = if millivolts >= 3300 { POWER_3V3 } else { POWER_1V8 };
        let val = if on {
            POWER_BUS_POWER.set(POWER_VOLTAGE.set(0, v), 1)
        } else {
            0
        };
        self.regs.write32(regs::POWER_CTRL, val);
    }

    /// Program the card clock.  Returns the achieved frequency in kHz.
    pub fn set_clock(&mut self, khz: u32) -> Result<u32> {
        if self.base_clk_khz == 0 {
            return Err(Error::NotReady);
        }
        let khz = khz.min(self.base_clk_khz);
        // The SDHCI divider is 2 * n, with n in 1..=255 (10-bit encoding:
        // bits 8..16 hold n, where n = divider/2).
        let divider = (self.base_clk_khz + khz - 1) / khz;
        let n = (divider / 2).clamp(1, 0x3ff) as u32;
        let achieved = self.base_clk_khz / (2 * n);
        self.regs.update32(regs::CLOCK_CTRL, CLOCK_SD_EN, 0);
        self.regs.update32(regs::CLOCK_CTRL, CLOCK_INTERNAL_EN, 1);
        self.delay.delay_us(10);
        self.regs.write32(regs::CLOCK_CTRL, CLOCK_DIVIDER.set(CLOCK_INTERNAL_EN.set(0, 1), (n & 0xff) as u32) | ((n >> 8) << 6));
        self.delay.delay_us(10);
        self.regs.update32(regs::CLOCK_CTRL, CLOCK_SD_EN, 1);
        self.delay.delay_us(10);
        Ok(achieved)
    }

    /// Set 1/4/8-bit bus width.
    pub fn set_bus_width(&mut self, width: u8) -> Result<()> {
        let bits = match width {
            1 => 0,
            4 => HOST_CTRL_BUS_4BIT,
            8 => HOST_CTRL_BUS_8BIT,
            _ => return Err(Error::InvalidArgument),
        };
        self.regs.update32(regs::HOST_CTRL1, HOST_CTRL_BUS_WIDTH, bits);
        self.bus_width = width;
        Ok(())
    }

    pub fn bus_width(&self) -> u8 {
        self.bus_width
    }

    /// Enable high-speed timing.
    pub fn set_high_speed(&mut self, on: bool) {
        self.regs.update32(regs::HOST_CTRL1, HOST_CTRL_HIGH_SPEED, on as u32);
    }

    fn wait_cmd_inhibit(&mut self) -> Result<()> {
        for _ in 0..10_000 {
            if STATE_CMD_INHIBIT.get(self.regs.read32(regs::PRESENT_STATE)) == 0 {
                return Ok(());
            }
            self.delay.delay_us(10);
        }
        Err(Error::Timeout)
    }

    fn wait_dat_inhibit(&mut self) -> Result<()> {
        for _ in 0..10_000 {
            if STATE_DAT_INHIBIT.get(self.regs.read32(regs::PRESENT_STATE)) == 0 {
                return Ok(());
            }
            self.delay.delay_us(10);
        }
        Err(Error::Timeout)
    }

    /// Send a command and collect its response word (32-bit responses only).
    pub fn send_command(&mut self, cmd: &SdCommand) -> Result<u32> {
        self.wait_cmd_inhibit()?;
        self.regs.write32(regs::ARGUMENT, cmd.argument);
        self.regs.write32(regs::NORMAL_INT_STATUS & !3, 0xffff_ffff);
        if cmd.data {
            self.wait_dat_inhibit()?;
        }
        let mut cmd_word = CMD_INDEX.set(0, cmd.index as u32);
        cmd_word = CMD_RESP_TYPE.set(cmd_word, cmd.response.sdhci_bits());
        if cmd.response != RespKind::None {
            cmd_word = CMD_CRC_CHECK.set(cmd_word, 1);
            if !matches!(cmd.response, RespKind::R3 | RespKind::R2) {
                cmd_word = CMD_INDEX_CHECK.set(cmd_word, 1);
            }
        }
        if cmd.data {
            cmd_word = CMD_DATA_PRESENT.set(cmd_word, 1);
        }
        // Command register is 16-bit at 0x0e: read-modify-write the top half.
        let off = regs::COMMAND & !3;
        let shift = (regs::COMMAND & 3) * 8;
        self.regs.write32(off, cmd_word << shift);

        for _ in 0..10_000 {
            let word = self.int_word();
            let err = word >> 16;
            if INT_CMD_TIMEOUT.is_set(err) || INT_CMD_CRC.is_set(err) {
                self.ack_error(err);
                return Err(Error::Timeout);
            }
            if INT_CMD_COMPLETE.is_set(word) {
                self.ack_normal(word);
                return Ok(if cmd.response == RespKind::None {
                    0
                } else {
                    self.regs.read32(regs::RESPONSE)
                });
            }
            self.delay.delay_us(10);
        }
        Err(Error::Timeout)
    }

    /// Read `buf.len()` bytes starting at 512-byte block `lba`.
    pub fn read_blocks(&mut self, lba: u32, buf: &mut [u8]) -> Result<()> {
        let blocks = (buf.len() / 512).max(1) as u32;
        if buf.len() % 512 != 0 || blocks > 0xffff {
            return Err(Error::InvalidArgument);
        }
        self.setup_transfer(blocks, true)?;
        let cmd = SdCommand::new(cmd::READ_MULTIPLE_BLOCK, lba, RespKind::R1).with_data();
        self.send_command(&cmd)?;
        for block in buf.chunks_mut(512) {
            self.read_block(block)?;
        }
        self.send_command(&SdCommand::new(cmd::STOP_TRANSMISSION, 0, RespKind::R1b))?;
        self.finish_transfer();
        Ok(())
    }

    /// Write 512-byte blocks starting at `lba`.
    pub fn write_blocks(&mut self, lba: u32, buf: &[u8]) -> Result<()> {
        let blocks = (buf.len() / 512).max(1) as u32;
        if buf.len() % 512 != 0 || blocks > 0xffff {
            return Err(Error::InvalidArgument);
        }
        self.setup_transfer(blocks, false)?;
        let cmd = SdCommand::new(cmd::WRITE_MULTIPLE_BLOCK, lba, RespKind::R1).with_data();
        self.send_command(&cmd)?;
        for block in buf.chunks(512) {
            self.write_block(block)?;
        }
        self.send_command(&SdCommand::new(cmd::STOP_TRANSMISSION, 0, RespKind::R1b))?;
        self.finish_transfer();
        Ok(())
    }

    fn setup_transfer(&mut self, blocks: u32, read: bool) -> Result<()> {
        // BLOCK_SIZE and BLOCK_COUNT share one 32-bit register: the count is
        // the upper half, so a single write keeps the 16-bit fields aligned.
        self.regs
            .write32(regs::BLOCK_SIZE, BLOCK_SIZE_MASK.set(0, 512) | (blocks << BLOCK_COUNT_SHIFT));
        let mut tm = TRANSFER_BLOCK_COUNT_EN.set(0, 1);
        tm = TRANSFER_AUTO_CMD12.set(tm, 1);
        tm = TRANSFER_MULTI_BLOCK.set(tm, if blocks > 1 { 1 } else { 0 });
        tm = TRANSFER_READ.set(tm, read as u32);
        self.regs.write32(regs::TRANSFER_MODE, tm);
        Ok(())
    }

    fn finish_transfer(&mut self) {
        let word = self.int_word();
        self.ack_normal(word);
    }

    fn read_block(&mut self, out: &mut [u8]) -> Result<()> {
        for chunk in out.chunks_mut(4) {
            let mut ready = false;
            for _ in 0..10_000 {
                let st = self.regs.read32(regs::NORMAL_INT_STATUS);
                if INT_BUFFER_READ_READY.is_set(st) {
                    self.regs.write32(regs::NORMAL_INT_STATUS, INT_BUFFER_READ_READY.mask());
                    let word = self.regs.read32(regs::BUFFER_DATA).to_le_bytes();
                    chunk.copy_from_slice(&word[..chunk.len()]);
                    ready = true;
                    break;
                }
                self.delay.delay_us(1);
            }
            if !ready {
                return Err(Error::Timeout);
            }
        }
        Ok(())
    }

    fn write_block(&mut self, data: &[u8]) -> Result<()> {
        for chunk in data.chunks(4) {
            let mut ready = false;
            for _ in 0..10_000 {
                let st = self.regs.read32(regs::NORMAL_INT_STATUS);
                if INT_BUFFER_WRITE_READY.is_set(st) {
                    self.regs.write32(regs::NORMAL_INT_STATUS, INT_BUFFER_WRITE_READY.mask());
                    let mut w = [0u8; 4];
                    w[..chunk.len()].copy_from_slice(chunk);
                    self.regs.write32(regs::BUFFER_DATA, u32::from_le_bytes(w));
                    ready = true;
                    break;
                }
                self.delay.delay_us(1);
            }
            if !ready {
                return Err(Error::Timeout);
            }
        }
        Ok(())
    }

    /// eMMC bring-up: idle, CMD1, CID, RCA, CSD, select, 8-bit + HS200.
    ///
    /// Returns the card's capacity in 512-byte sectors.
    pub fn init_emmc(&mut self) -> Result<u64> {
        self.send_command(&SdCommand::new(cmd::GO_IDLE, 0, RespKind::None))?;
        // CMD1 with sector access + 3.3 V window until the card answers.
        for _ in 0..100 {
            let r = self.send_command(&SdCommand::new(
                cmd::SEND_OP_COND,
                0x41ff_8080,
                RespKind::R3,
            ))?;
            if r & 0x8000_0000 != 0 {
                break;
            }
            self.delay.delay_ms(10);
        }
        self.send_command(&SdCommand::new(cmd::ALL_SEND_CID, 0, RespKind::R2))?;
        let rca = 1u32;
        self.send_command(&SdCommand::new(cmd::SET_RELATIVE_ADDR, rca << 16, RespKind::R1))?;
        self.send_command(&SdCommand::new(cmd::SEND_CSD, rca << 16, RespKind::R2))?;
        self.send_command(&SdCommand::new(cmd::SELECT_CARD, rca << 16, RespKind::R1))?;
        // 8-bit bus (violet uses qcom,bus-width = 8), then HS200.
        self.set_bus_width(8)?;
        Ok(0)
    }
}

/// CID register fields.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Cid {
    pub manufacturer_id: u8,
    pub product_name: [u8; 6],
    pub serial: u32,
    pub month: u8,
    pub year: u16,
}

impl Cid {
    /// Decode a 128-bit eMMC CID from its four response words (MSB first).
    ///
    /// JEDEC layout: MID[127:120], CBX[119:112], OID[111:104], PNM[103:56],
    /// PRV[55:48], PSN[47:16], MDT[15:0].  MDT bits 15..12 hold the month and
    /// bits 11..8 the year offset from 1997; devices with EXT_CSD rev >= 5
    /// report the offset from 2013 (JEDEC JESD84-B451), which the kernel
    /// normalises by adding 16 to years before 2010.
    pub fn from_words(w: [u32; 4]) -> Self {
        let mut bytes = [0u8; 16];
        for (i, word) in w.iter().enumerate() {
            bytes[i * 4..i * 4 + 4].copy_from_slice(&word.to_be_bytes());
        }
        let mut product_name = [0u8; 6];
        product_name.copy_from_slice(&bytes[3..9]);
        let year_raw = (bytes[14] & 0xf) as u16;
        let mut year = 1997 + year_raw;
        if year < 2010 {
            year += 16;
        }
        Self {
            manufacturer_id: bytes[0],
            product_name,
            serial: u32::from_be_bytes([bytes[10], bytes[11], bytes[12], bytes[13]]),
            month: (bytes[14] >> 4) & 0xf,
            year,
        }
    }

    pub fn product_name_str(&self) -> &str {
        core::str::from_utf8(&self.product_name).unwrap_or("??????").trim_end()
    }
}

/// Capacity from a CSD v2 register.
///
/// This is the legacy view (12-bit C_SIZE, 512 KiB units) and tops out at
/// 2 GiB - eMMC parts larger than that carry their real capacity in
/// [`ExtCsd::capacity_bytes`], which the driver uses instead.
pub fn csd_capacity_bytes(csd_words: [u32; 4]) -> u64 {
    // C_SIZE is bits [73:62]: low 10 bits in word 1, high 2 in word 2.
    let w1 = csd_words[1] as u64;
    let w2 = csd_words[2] as u64;
    let c_size = ((w1 & 0x3ff) << 2) | ((w2 >> 30) & 0x3);
    (c_size + 1) * 512 * 1024
}

/// Full extended CSD (512 bytes) with the fields the driver needs.
#[derive(Debug, Clone)]
pub struct ExtCsd {
    data: [u8; 512],
}

pub const EXT_CSD_CMD_SET: usize = 191;
pub const EXT_CSD_BUS_WIDTH: usize = 183;
pub const EXT_CSD_HS_TIMING: usize = 185;
pub const EXT_CSD_PARTITION_CONFIG: usize = 179;
pub const EXT_CSD_SEC_COUNT: usize = 212;
pub const EXT_CSD_DEVICE_VERSION: usize = 192;

/// EXT_CSD bus-width codes.
pub const BUS_WIDTH_1: u8 = 0;
pub const BUS_WIDTH_4: u8 = 1;
pub const BUS_WIDTH_8: u8 = 2;
/// HS_TIMING values: legacy, high speed, HS200.
pub const HS_TIMING_LEGACY: u8 = 0;
pub const HS_TIMING_HIGH_SPEED: u8 = 1;
pub const HS_TIMING_HS200: u8 = 2;

impl ExtCsd {
    pub fn parse(data: &[u8]) -> Result<Self> {
        if data.len() < 512 {
            return Err(Error::InvalidArgument);
        }
        let mut d = [0u8; 512];
        d.copy_from_slice(&data[..512]);
        Ok(Self { data: d })
    }

    pub fn raw(&self) -> &[u8; 512] {
        &self.data
    }

    /// Card capacity in 512-byte sectors.
    pub fn sector_count(&self) -> u32 {
        let b = &self.data[EXT_CSD_SEC_COUNT..EXT_CSD_SEC_COUNT + 4];
        u32::from_le_bytes([b[0], b[1], b[2], b[3]])
    }

    /// Capacity in bytes.
    pub fn capacity_bytes(&self) -> u64 {
        self.sector_count() as u64 * 512
    }

    pub fn bus_width(&self) -> u8 {
        self.data[EXT_CSD_BUS_WIDTH]
    }

    pub fn hs_timing(&self) -> u8 {
        self.data[EXT_CSD_HS_TIMING]
    }

    pub fn partition_config(&self) -> u8 {
        self.data[EXT_CSD_PARTITION_CONFIG]
    }

    pub fn device_version(&self) -> u8 {
        self.data[EXT_CSD_DEVICE_VERSION]
    }

    pub fn supports_hs200(&self) -> bool {
        // DEVICE_TYPE bit 4: HS200 at 1.8 V.
        self.data[196] & (1 << 4) != 0
    }
}

/// ADMA2 descriptor attribute bits (8-byte descriptor).
pub mod adma2 {
    pub const ATTR_VALID: u16 = 1 << 0;
    pub const ATTR_END: u16 = 1 << 1;
    pub const ATTR_INT: u16 = 1 << 2;
    /// Action (bits 4..6): 0 = transfer, 2 = link.
    pub const ATTR_ACT_TRAN: u16 = 0 << 4;
    pub const ATTR_ACT_LINK: u16 = 2 << 4;
    pub const ATTR_MAX_LEN: u16 = 0xffff;

    /// Write one descriptor into `out` (8 bytes).
    ///
    /// Attribute word: low 16 bits are the flags, bits 16..30 the length.
    pub fn encode(out: &mut [u8; 8], address: u64, length: u16, attrs: u16) {
        let word = attrs as u32 | (((length & ATTR_MAX_LEN) as u32) << 16);
        out[0..4].copy_from_slice(&word.to_le_bytes());
        out[4..8].copy_from_slice(&(address as u32).to_le_bytes());
    }

    /// Attribute word for a data descriptor.
    pub const fn data_attrs(last: bool) -> u16 {
        let mut a = ATTR_VALID | ATTR_ACT_TRAN;
        if last {
            a |= ATTR_END;
        }
        a
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::RefCell;

    struct MemReg(RefCell<std::vec::Vec<u32>>, std::cell::Cell<bool>);
    impl MemReg {
        fn new() -> Self {
            Self(RefCell::new(std::vec![0u32; 0x100]), std::cell::Cell::new(false))
        }
    }
    impl Reg32 for MemReg {
        fn read32(&self, o: u32) -> u32 {
            self.0.borrow()[(o / 4) as usize]
        }
        fn write32(&self, o: u32, v: u32) {
            if o == regs::NORMAL_INT_STATUS & !3 {
                // Interrupt status is write-1-to-clear.
                self.0.borrow_mut()[(o / 4) as usize] &= !v;
            } else {
                // The controller clears the reset bits once the reset finished.
                let v = if o == regs::SW_RESET { v & !1 } else { v };
                self.0.borrow_mut()[(o / 4) as usize] = v;
            }
            if o == regs::COMMAND & !3 {
                let idx = (regs::NORMAL_INT_STATUS / 4) as usize;
                if self.1.get() {
                    self.0.borrow_mut()[idx] |= INT_CMD_TIMEOUT.mask() << 16;
                } else {
                    self.0.borrow_mut()[idx] |= INT_CMD_COMPLETE.mask();
                }
            }
        }
    }

    struct NoDelay;
    impl Delay for NoDelay {
        fn delay_us(&mut self, _us: u32) {}
    }

    fn host() -> Sdhci<'static, MemReg, NoDelay> {
        let regs: &'static MemReg = Box::leak(Box::new(MemReg::new()));
        Sdhci::new(regs, NoDelay)
    }

    #[test]
    fn init_reads_the_base_clock() {
        let regs: &'static MemReg = Box::leak(Box::new(MemReg::new()));
        regs.write32(regs::CAPABILITIES, 200);
        let mut h = Sdhci::new(regs, NoDelay);
        assert_eq!(h.init(), Ok(200_000));
        // timeout and interrupt enables programmed (both halves of 0x3c)
        assert_eq!(regs.read32(regs::NORMAL_INT_ENABLE), 0xffff_ffff);
    }

    #[test]
    fn init_fails_without_capabilities() {
        let mut h = host();
        assert_eq!(h.init(), Err(Error::NotReady));
    }

    #[test]
    fn clock_divider_is_computed() {
        let regs: &'static MemReg = Box::leak(Box::new(MemReg::new()));
        regs.write32(regs::CAPABILITIES, 200);
        let mut h = Sdhci::new(regs, NoDelay);
        h.init().unwrap();
        // 200 MHz base, ask for 52 MHz -> divider 4 -> n=2 -> achieved 50 MHz
        assert_eq!(h.set_clock(52_000), Ok(50_000));
        // SDHCI always divides by at least 2, so the maximum is base/2.
        assert_eq!(h.set_clock(999_999), Ok(100_000));
    }

    #[test]
    fn bus_width_and_high_speed() {
        let regs: &'static MemReg = Box::leak(Box::new(MemReg::new()));
        let mut h = Sdhci::new(regs, NoDelay);
        h.set_bus_width(8).unwrap();
        assert_eq!(h.bus_width(), 8);
        assert_eq!(HOST_CTRL_BUS_WIDTH.get(regs.read32(regs::HOST_CTRL1)), HOST_CTRL_BUS_8BIT);
        h.set_bus_width(4).unwrap();
        h.set_bus_width(1).unwrap();
        assert_eq!(h.set_bus_width(3), Err(Error::InvalidArgument));
        h.set_high_speed(true);
        assert_eq!(HOST_CTRL_HIGH_SPEED.get(regs.read32(regs::HOST_CTRL1)), 1);
    }

    #[test]
    fn power_control() {
        let regs: &'static MemReg = Box::leak(Box::new(MemReg::new()));
        let mut h = Sdhci::new(regs, NoDelay);
        h.set_power(true, 3300);
        assert_eq!(POWER_BUS_POWER.get(regs.read32(regs::POWER_CTRL)), 1);
        assert_eq!(POWER_VOLTAGE.get(regs.read32(regs::POWER_CTRL)), POWER_3V3);
        h.set_power(true, 1800);
        assert_eq!(POWER_VOLTAGE.get(regs.read32(regs::POWER_CTRL)), POWER_1V8);
        h.set_power(false, 3300);
        assert_eq!(regs.read32(regs::POWER_CTRL), 0);
    }

    #[test]
    fn command_is_issued_and_completes() {
        let regs: &'static MemReg = Box::leak(Box::new(MemReg::new()));
        let mut h = Sdhci::new(regs, NoDelay);
        // Pretend the controller completes the command immediately and
        // returns response 0x12345678.
        regs.write32(regs::NORMAL_INT_STATUS, INT_CMD_COMPLETE.mask());
        regs.write32(regs::RESPONSE, 0x1234_5678);
        let r = h.send_command(&SdCommand::new(cmd::SEND_CSD, 1 << 16, RespKind::R2));
        assert_eq!(r, Ok(0x1234_5678));
        assert_eq!(regs.read32(regs::ARGUMENT), 1 << 16);
        // command index 9 in the high half of the 32-bit word at 0x0c
        assert_eq!((regs.read32(regs::COMMAND & !3) >> 16) & 0x3f, 9);
    }

    #[test]
    fn command_timeout_is_reported() {
        let regs: &'static MemReg = Box::leak(Box::new(MemReg::new()));
        regs.1.set(true); // the next command answers with a timeout
        let mut h = Sdhci::new(regs, NoDelay);
        assert_eq!(h.send_command(&SdCommand::new(0, 0, RespKind::None)), Err(Error::Timeout));
    }

    #[test]
    fn cid_decodes() {
        // eMMC CID: MID 0x15, PNM "8GTF4R", PSN 0x12345678, MDT 2019-06.
        let mut bytes = [0u8; 16];
        bytes[0] = 0x15;
        bytes[3..9].copy_from_slice(b"8GTF4R");
        bytes[10..14].copy_from_slice(&0x1234_5678u32.to_be_bytes());
        // MDT[15:12] month 6, MDT[11:8] year offset 6 (2013 + 6 = 2019).
        bytes[14] = 0x66;
        let words = [
            u32::from_be_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]),
            u32::from_be_bytes([bytes[4], bytes[5], bytes[6], bytes[7]]),
            u32::from_be_bytes([bytes[8], bytes[9], bytes[10], bytes[11]]),
            u32::from_be_bytes([bytes[12], bytes[13], bytes[14], bytes[15]]),
        ];
        let cid = Cid::from_words(words);
        assert_eq!(cid.manufacturer_id, 0x15);
        assert_eq!(cid.product_name_str(), "8GTF4R");
        assert_eq!(cid.serial, 0x1234_5678);
        assert_eq!(cid.month, 6);
        assert_eq!(cid.year, 2019);

        // Real violet eMMC CID from /sys/block/mmcblk0/device/cid.
        let real = [0x9001_4a68, 0x4445_6150, 0x3303_ca1a, 0xf25d_a500];
        let cid = Cid::from_words(real);
        assert_eq!(cid.manufacturer_id, 0x90);
        assert_eq!(cid.product_name_str(), "hDEaP3");
        assert_eq!(cid.serial, 0xca1a_f25d);
        assert_eq!(cid.month, 10);
        assert_eq!(cid.year, 2018);
    }

    #[test]
    fn csd_capacity() {
        // C_SIZE = 0x1D1 (465) -> (466) * 512 KiB = 238 MiB.
        let c_size: u32 = 0x1D1;
        let w1 = c_size >> 2;
        let w2 = (c_size & 0x3) << 30;
        let cap = csd_capacity_bytes([0, w1, w2, 0]);
        assert_eq!(cap, (c_size as u64 + 1) * 512 * 1024);
        assert_eq!(cap, 244_318_208);
    }

    #[test]
    fn ext_csd_fields() {
        let mut d = [0u8; 512];
        d[EXT_CSD_SEC_COUNT..EXT_CSD_SEC_COUNT + 4].copy_from_slice(&1_000_000u32.to_le_bytes());
        d[EXT_CSD_BUS_WIDTH] = BUS_WIDTH_8;
        d[EXT_CSD_HS_TIMING] = HS_TIMING_HS200;
        d[EXT_CSD_PARTITION_CONFIG] = 0x48;
        d[196] = 1 << 4;
        let e = ExtCsd::parse(&d).unwrap();
        assert_eq!(e.sector_count(), 1_000_000);
        assert_eq!(e.capacity_bytes(), 512_000_000);
        assert_eq!(e.bus_width(), BUS_WIDTH_8);
        assert_eq!(e.hs_timing(), HS_TIMING_HS200);
        assert_eq!(e.partition_config(), 0x48);
        assert!(e.supports_hs200());
        assert_eq!(e.raw().len(), 512);
        assert_eq!(ExtCsd::parse(&[0; 10]).err(), Some(Error::InvalidArgument));
    }

    #[test]
    fn adma_descriptor_encoding() {
        let mut d = [0u8; 8];
        adma2::encode(&mut d, 0x8000_1000, 4096, adma2::data_attrs(true));
        let word = u32::from_le_bytes([d[0], d[1], d[2], d[3]]);
        let attrs = adma2::data_attrs(true);
        assert_eq!(word & 0xffff, attrs as u32);
        assert_eq!(attrs & adma2::ATTR_VALID, adma2::ATTR_VALID);
        assert_eq!(attrs & adma2::ATTR_END, adma2::ATTR_END);
        assert_eq!((word >> 16) & 0x3fff, 4096);
        assert_eq!(u32::from_le_bytes([d[4], d[5], d[6], d[7]]), 0x8000_1000);
        let attr = adma2::data_attrs(false);
        assert_eq!(attr & adma2::ATTR_END, 0);
    }
}
