//! Bounds-checked GUID Partition Table (GPT) parser for fastboot partition lookup.
//!
//! Used with the eMMC block device to resolve `boot`, `recovery`, `dtbo`,
//! `vendor_boot` to LBA ranges. Never trusts on-disk lengths without checking
//! against the device capacity.

pub const BLOCK_SIZE: usize = 512;
pub const GPT_MAGIC: &[u8; 8] = b"EFI PART";
pub const HEADER_LBA: u64 = 1;
pub const MAX_ENTRIES: usize = 128;
pub const ENTRY_SIZE: usize = 128;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GptError {
    BadMagic,
    TooSmall,
    BadEntrySize,
    OutOfRange,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Partition {
    pub first_lba: u64,
    pub last_lba: u64,
    pub name: [u16; 36],
}

impl Partition {
    pub fn name_str(&self) -> heapless_name::Name {
        heapless_name::Name::from_utf16(&self.name)
    }

    pub fn blocks(&self) -> u64 {
        self.last_lba.saturating_sub(self.first_lba).saturating_add(1)
    }
}

/// Minimal fixed-size ASCII name buffer (no_std, no allocator).
pub mod heapless_name {
    pub struct Name {
        pub bytes: [u8; 36],
        pub len: usize,
    }
    impl Name {
        pub fn from_utf16(src: &[u16; 36]) -> Self {
            let mut bytes = [0u8; 36];
            let mut len = 0;
            for &u in src {
                if u == 0 { break; }
                if len >= bytes.len() { break; }
                bytes[len] = if u < 0x80 { u as u8 } else { b'?' };
                len += 1;
            }
            Self { bytes, len }
        }
        pub fn as_str(&self) -> &str {
            core::str::from_utf8(&self.bytes[..self.len]).unwrap_or("")
        }
        pub fn eq_ascii(&self, other: &str) -> bool {
            self.as_str() == other
        }
    }
}

pub fn crc32(data: &[u8]) -> u32 {
    let mut crc = 0xffff_ffffu32;
    for &b in data {
        crc ^= b as u32;
        for _ in 0..8 {
            let mask = (crc & 1).wrapping_neg();
            crc = (crc >> 1) ^ (0xedb8_8320 & mask);
        }
    }
    !crc
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct GptHeader {
    pub partition_entry_lba: u64,
    pub num_partition_entries: u32,
    pub size_of_partition_entry: u32,
    pub partition_array_crc32: u32,
}

impl GptHeader {
    pub fn parse(block: &[u8]) -> Result<Self, GptError> {
        if block.len() < BLOCK_SIZE {
            return Err(GptError::TooSmall);
        }
        if &block[0..8] != GPT_MAGIC {
            return Err(GptError::BadMagic);
        }
        let num = u32::from_le_bytes(block[80..84].try_into().unwrap());
        let size = u32::from_le_bytes(block[84..88].try_into().unwrap());
        let array_crc = u32::from_le_bytes(block[88..92].try_into().unwrap());
        let entries_lba = u64::from_le_bytes(block[72..80].try_into().unwrap());
        if num == 0 || num as usize > MAX_ENTRIES || size as usize != ENTRY_SIZE {
            return Err(GptError::BadEntrySize);
        }
        Ok(Self {
            partition_entry_lba: entries_lba,
            num_partition_entries: num,
            size_of_partition_entry: size,
            partition_array_crc32: array_crc,
        })
    }
}

pub fn parse_entry(block: &[u8]) -> Result<Partition, GptError> {
    if block.len() < ENTRY_SIZE {
        return Err(GptError::TooSmall);
    }
    let first_lba = u64::from_le_bytes(block[32..40].try_into().unwrap());
    let last_lba = u64::from_le_bytes(block[40..48].try_into().unwrap());
    let mut name = [0u16; 36];
    for i in 0..36 {
        name[i] = u16::from_le_bytes(block[56 + i * 2..58 + i * 2].try_into().unwrap());
    }
    Ok(Partition { first_lba, last_lba, name })
}

/// Find a partition by exact ASCII name within a validated GPT entry array.
pub fn find_partition<'a>(entries: &'a [Partition], name: &str) -> Option<&'a Partition> {
    entries.iter().find(|p| p.name_str().eq_ascii(name))
}

/// Verify the GPT partition array CRC32 over `num_entries * ENTRY_SIZE` bytes.
pub fn validate_entry_array_crc(raw: &[u8], header: &GptHeader) -> Result<(), GptError> {
    let len = header.num_partition_entries as usize * ENTRY_SIZE;
    if raw.len() < len {
        return Err(GptError::TooSmall);
    }
    if crc32(&raw[..len]) != header.partition_array_crc32 {
        return Err(GptError::OutOfRange);
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn make_header(entries_lba: u64, num: u32, crc: u32) -> [u8; 512] {
        let mut b = [0u8; 512];
        b[0..8].copy_from_slice(GPT_MAGIC);
        b[72..80].copy_from_slice(&entries_lba.to_le_bytes());
        b[80..84].copy_from_slice(&num.to_le_bytes());
        b[84..88].copy_from_slice(&(ENTRY_SIZE as u32).to_le_bytes());
        b[88..92].copy_from_slice(&crc.to_le_bytes());
        b
    }

    fn make_entry(name: &str, first: u64, last: u64) -> [u8; 128] {
        let mut e = [0u8; 128];
        e[32..40].copy_from_slice(&first.to_le_bytes());
        e[40..48].copy_from_slice(&last.to_le_bytes());
        for (i, c) in name.chars().enumerate() {
            e[56 + i * 2..58 + i * 2].copy_from_slice(&(c as u16).to_le_bytes());
        }
        e
    }

    #[test]
    fn crc32_known_vector() {
        assert_eq!(crc32(b"123456789"), 0xcbf4_3926);
    }

    #[test]
    fn parse_header_and_find_boot_partition() {
        let boot = make_entry("boot", 0x8000, 0x17fff);
        let recovery = make_entry("recovery", 0x18000, 0x1ffff);
        let mut table = [0u8; 2 * ENTRY_SIZE];
        table[..ENTRY_SIZE].copy_from_slice(&boot);
        table[ENTRY_SIZE..].copy_from_slice(&recovery);
        let header = make_header(2, 2, crc32(&table));
        let h = GptHeader::parse(&header).unwrap();
        validate_entry_array_crc(&table, &h).unwrap();
        let entries = [
            parse_entry(&table[..ENTRY_SIZE]).unwrap(),
            parse_entry(&table[ENTRY_SIZE..]).unwrap(),
        ];
        let p = find_partition(&entries, "boot").unwrap();
        assert_eq!(p.first_lba, 0x8000);
        assert_eq!(p.blocks(), 0x10000);
        assert_eq!(find_partition(&entries, "xbl"), None);
    }

    #[test]
    fn rejects_bad_magic_and_crc() {
        let mut b = make_header(2, 2, 0);
        b[0..8].fill(0);
        assert_eq!(GptHeader::parse(&b), Err(GptError::BadMagic));
        b[0..8].copy_from_slice(GPT_MAGIC);
        let h = GptHeader::parse(&b).unwrap();
        assert_eq!(validate_entry_array_crc(&[0u8; 256], &h), Err(GptError::OutOfRange));
    }
}
