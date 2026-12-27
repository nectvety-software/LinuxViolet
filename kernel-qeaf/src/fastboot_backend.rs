//! FlashBackend implementation backed by eMMC + GPT for QEAF fastboot.
//!
//! Every write goes through:
//! 1. `qeaf-fastboot` static allowlist (`boot`, `recovery`, `dtbo`, `vendor_boot`),
//! 2. GPT partition lookup with bounds check against partition capacity,
//! 3. `BlockDevice::write_blocks` with read-back verification.

use crate::block::{BlockDevice, Error as BlockError, BLOCK_SIZE};
use crate::fastboot::{FlashBackend, FlashError};
use crate::gpt::{self, GptHeader, Partition};

pub const MAX_PARTITIONS: usize = 128;
pub const GPT_ARRAY_BLOCKS: usize = MAX_PARTITIONS * gpt::ENTRY_SIZE / BLOCK_SIZE; // 32

pub struct GptMap {
    parts: [Partition; MAX_PARTITIONS],
    count: usize,
    valid: bool,
}

impl GptMap {
    pub const fn new() -> Self {
        Self {
            parts: [Partition { first_lba: 0, last_lba: 0, name: [0; 36] }; MAX_PARTITIONS],
            count: 0,
            valid: false,
        }
    }

    pub fn is_valid(&self) -> bool { self.valid }

    pub fn find(&self, name: &str) -> Option<&Partition> {
        if !self.valid { return None; }
        gpt::find_partition(&self.parts[..self.count], name)
    }

    /// Read LBA 1 header and the entry array from a block device, verify CRC32.
    pub fn load<B: BlockDevice>(&mut self, dev: &mut B) -> Result<(), BlockError> {
        let mut hdr_block = [0u8; BLOCK_SIZE];
        dev.read_blocks(gpt::HEADER_LBA, &mut hdr_block)?;
        let header = GptHeader::parse(&hdr_block).map_err(|_| BlockError::InvalidArgument)?;
        if header.partition_entry_lba == 0
            || header.partition_entry_lba.saturating_add(GPT_ARRAY_BLOCKS as u64) > dev.capacity_blocks()
        {
            return Err(BlockError::InvalidArgument);
        }
        let mut raw = [0u8; GPT_ARRAY_BLOCKS * BLOCK_SIZE];
        dev.read_blocks(header.partition_entry_lba, &mut raw)?;
        gpt::validate_entry_array_crc(&raw, &header).map_err(|_| BlockError::Io)?;
        self.count = header.num_partition_entries as usize;
        for i in 0..self.count {
            self.parts[i] = gpt::parse_entry(&raw[i * gpt::ENTRY_SIZE..(i + 1) * gpt::ENTRY_SIZE])
                .map_err(|_| BlockError::Io)?;
        }
        self.valid = true;
        Ok(())
    }
}

impl Default for GptMap {
    fn default() -> Self { Self::new() }
}

pub struct QeafFlashBackend<B: BlockDevice> {
    block: B,
    gpt: GptMap,
    serial: [u8; 16],
    serial_len: usize,
}

impl<B: BlockDevice> QeafFlashBackend<B> {
    pub fn new(block: B, serial: &[u8]) -> Self {
        let mut s = [0u8; 16];
        let n = serial.len().min(s.len());
        s[..n].copy_from_slice(&serial[..n]);
        Self { block, gpt: GptMap::new(), serial: s, serial_len: n }
    }

    pub fn attach(&mut self) -> Result<(), BlockError> {
        self.block.attach()?;
        self.gpt.load(&mut self.block)?;
        Ok(())
    }

    /// Absolute first LBA (whole-disk sector) of a named GPT partition.
    pub fn partition_first_lba(&self, name: &str) -> Option<u64> {
        self.gpt.find(name).map(|p| p.first_lba)
    }

    pub fn is_ready(&self) -> bool {
        self.gpt.is_valid()
    }

    pub fn capacity_blocks(&self) -> u64 {
        self.block.capacity_blocks()
    }

    pub fn block_device(&mut self) -> &mut B {
        &mut self.block
    }

    fn resolve(&self, part: &str) -> Result<Partition, FlashError> {
        self.gpt.find(part).copied().ok_or(FlashError::OutOfRange)
    }
}

impl<B: BlockDevice> crate::usb_gadget::StorageAttach for QeafFlashBackend<B> {
    fn attach(&mut self) -> bool {
        self.attach().is_ok()
    }
}

impl<B: BlockDevice> FlashBackend for QeafFlashBackend<B> {
    fn getvar(&self, name: &str, out: &mut [u8]) -> Option<usize> {
        let put = |s: &[u8], out: &mut [u8]| -> usize {
            let n = s.len().min(out.len());
            out[..n].copy_from_slice(&s[..n]);
            n
        };
        match name {
            "serialno" => Some(put(&self.serial[..self.serial_len], out)),
            "slot-count" => Some(put(b"2", out)),
            "is-userspace" => Some(put(b"no", out)),
            "storage" => Some(put(b"emmc:7c4000.sdhci", out)),
            "partition-type:boot" => Some(put(b"raw", out)),
            "partition-size:boot" => self.gpt.find("boot").map(|p| {
                let mut buf = [0u8; 20];
                let n = fmt_hex(p.blocks() * BLOCK_SIZE as u64, &mut buf);
                put(&buf[..n], out)
            }),
            _ => None,
        }
    }

    fn can_flash(&self, part: &str) -> bool {
        self.gpt.is_valid() && self.gpt.find(part).is_some()
    }

    fn flash(&mut self, part: &str, data: &[u8]) -> Result<(), FlashError> {
        let p = self.resolve(part)?;
        if data.is_empty() || data.len() as u64 > p.blocks() * BLOCK_SIZE as u64 {
            return Err(FlashError::OutOfRange);
        }
        let mut tail = [0u8; BLOCK_SIZE];
        let full = data.len() / BLOCK_SIZE * BLOCK_SIZE;
        self.block.write_blocks(p.first_lba, &data[..full]).map_err(BlockError::to_flash_error)?;
        if data.len() > full {
            let rem = data.len() - full;
            tail[..rem].copy_from_slice(&data[full..]);
            self.block.write_blocks(p.first_lba + (full / BLOCK_SIZE) as u64, &tail)
                .map_err(BlockError::to_flash_error)?;
        }
        Ok(())
    }

    fn erase(&mut self, part: &str) -> Result<(), FlashError> {
        let p = self.resolve(part)?;
        const CHUNK: usize = 16 * BLOCK_SIZE;
        let zeros = [0u8; CHUNK];
        let mut remaining = p.blocks() * BLOCK_SIZE as u64;
        let mut lba = p.first_lba;
        while remaining > 0 {
            let n = ((remaining as usize).min(CHUNK) + BLOCK_SIZE - 1) / BLOCK_SIZE;
            self.block.write_blocks(lba, &zeros[..n * BLOCK_SIZE])
                .map_err(BlockError::to_flash_error)?;
            remaining -= n as u64 * BLOCK_SIZE as u64;
            lba += n as u64;
        }
        Ok(())
    }
}

fn fmt_hex(v: u64, out: &mut [u8; 20]) -> usize {
    const H: &[u8; 16] = b"0123456789abcdef";
    let mut n = 0;
    for shift in (0..64).step_by(4).rev() {
        if v >> shift != 0 || n > 0 {
            out[n] = H[((v >> shift) & 0xf) as usize];
            n += 1;
        }
    }
    if n == 0 { out[0] = b'0'; n = 1; }
    n
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::block::BLOCK_SIZE;
    use crate::fastboot::{Action, Fastboot, ResponseBuf};
    use std::vec::Vec;

    struct MemDisk {
        data: Vec<u8>,
    }
    impl MemDisk {
        fn new(blocks: usize) -> Self {
            Self { data: vec![0u8; blocks * BLOCK_SIZE] }
        }
        fn write_gpt(&mut self) {
            let boot_start = 0x100;
            let boot_blocks = 0x200;
            let mut table = [0u8; 2 * gpt::ENTRY_SIZE];
            // entry 0: "boot"
            table[32..40].copy_from_slice(&(boot_start as u64).to_le_bytes());
            table[40..48].copy_from_slice(&((boot_start + boot_blocks - 1) as u64).to_le_bytes());
            for (i, c) in "boot".bytes().enumerate() {
                table[56 + i * 2] = c;
            }
            // entry 1: "recovery"
            table[gpt::ENTRY_SIZE + 32..gpt::ENTRY_SIZE + 40]
                .copy_from_slice(&(0x400u64).to_le_bytes());
            table[gpt::ENTRY_SIZE + 40..gpt::ENTRY_SIZE + 48]
                .copy_from_slice(&(0x4ffu64).to_le_bytes());
            for (i, c) in "recovery".bytes().enumerate() {
                table[gpt::ENTRY_SIZE + 56 + i * 2] = c;
            }
            let crc = gpt::crc32(&table);
            let mut hdr = [0u8; BLOCK_SIZE];
            hdr[0..8].copy_from_slice(gpt::GPT_MAGIC);
            hdr[72..80].copy_from_slice(&2u64.to_le_bytes());
            hdr[80..84].copy_from_slice(&2u32.to_le_bytes());
            hdr[84..88].copy_from_slice(&(gpt::ENTRY_SIZE as u32).to_le_bytes());
            hdr[88..92].copy_from_slice(&crc.to_le_bytes());
            self.data[BLOCK_SIZE..2 * BLOCK_SIZE].copy_from_slice(&hdr);
            self.data[2 * BLOCK_SIZE..2 * BLOCK_SIZE + table.len()].copy_from_slice(&table);
        }
    }
    impl BlockDevice for MemDisk {
        fn capacity_blocks(&self) -> u64 { (self.data.len() / BLOCK_SIZE) as u64 }
        fn read_blocks(&mut self, lba: u64, out: &mut [u8]) -> Result<(), BlockError> {
            let s = lba as usize * BLOCK_SIZE;
            let e = s + out.len();
            if e > self.data.len() { return Err(BlockError::InvalidArgument); }
            out.copy_from_slice(&self.data[s..e]);
            Ok(())
        }
        fn write_blocks(&mut self, lba: u64, data: &[u8]) -> Result<(), BlockError> {
            let s = lba as usize * BLOCK_SIZE;
            let e = s + data.len();
            if e > self.data.len() { return Err(BlockError::InvalidArgument); }
            self.data[s..e].copy_from_slice(data);
            Ok(())
        }
    }

    #[test]
    fn gpt_flash_and_verify_roundtrip() {
        let mut disk = MemDisk::new(0x1000);
        disk.write_gpt();
        let mut backend = QeafFlashBackend::new(disk, b"ca1af25d");
        backend.attach().unwrap();
        assert!(backend.can_flash("boot"));
        assert!(backend.can_flash("recovery"));
        assert!(!backend.can_flash("xbl"));

        let mut fb = Fastboot::new();
        let mut dl = [0u8; 1024];
        let mut resp = ResponseBuf::new();
        let mut image = vec![0u8; 600];
        for (i, b) in image.iter_mut().enumerate() { *b = (i % 97) as u8; }
        fb.handle_packet(b"download:00000258", &mut dl, &mut backend, &mut resp);
        assert_eq!(resp.get(0).unwrap(), b"DATA00000258");
        assert_eq!(fb.handle_packet(&image, &mut dl, &mut backend, &mut resp), Action::None);
        assert_eq!(resp.get(0).unwrap(), b"OKAY");
        fb.handle_packet(b"flash:boot", &mut dl, &mut backend, &mut resp);
        assert_eq!(resp.get(0).unwrap(), b"OKAY");
        let first_lba = backend.gpt.find("boot").unwrap().first_lba as usize;
        assert_eq!(&backend.block_device().data[first_lba * BLOCK_SIZE..][..600], &image[..]);
    }

    #[test]
    fn flash_out_of_range_is_rejected() {
        let mut disk = MemDisk::new(0x1000);
        disk.write_gpt();
        let mut backend = QeafFlashBackend::new(disk, b"ca1af25d");
        backend.attach().unwrap();
        let big = vec![0x5au8; 0x201 * BLOCK_SIZE];
        assert_eq!(backend.flash("boot", &big), Err(FlashError::OutOfRange));
    }
}
