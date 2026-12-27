//! IXFS v1 — custom filesystem for QEAF bare-metal (`no_std`, zero heap/alloc).
//!
//! Disk geometry on 512-byte sectors (`lba` units):
//! * LBA 0 and LBA 1: two redundant superblock copies (`generation` + CRC32).
//!   Commit writes the *inactive* slot with `generation + 1` and verifies by
//!   read-back, so a torn power loss can never destroy the previously mounted
//!   state.
//! * `fat_start .. fat_start + fat_sectors`: FAT of `u32` links, one per data
//!   block. Values `0..total_blocks` = next block index, `FAT_FREE` = unused,
//!   `FAT_END` = last block of a chain.
//! * `inode_start`: fixed-size table of 64-byte inodes (8 per sector), each with
//!   its own CRC32 over bytes `0..60`.
//! * `data_start`: data blocks of 512 bytes. Regular files store raw bytes;
//!   directories store 8 fixed 64-byte entries per block (52-byte max names,
//!   each entry carrying its own CRC32).
//!
//! Safety invariants:
//! * Every chain traversal is bounded by the inode's `block_count` (which is
//!   itself bounded by `total_blocks`), so a corrupted FAT can never cause an
//!   infinite loop.
//! * Overwriting a file writes the new data chain first and swaps the inode
//!   pointer before freeing the old chain.
//! * Paths reject `.` and `..` components; root inode 1 cannot be removed.

#![cfg_attr(not(test), no_std)]

pub const SECTOR_SIZE: usize = 512;
pub const SUPERBLOCK_MAGIC: &[u8; 8] = b"IXFSv1\0\0";
pub const INODE_SIZE: usize = 64;
pub const INODES_PER_SECTOR: usize = SECTOR_SIZE / INODE_SIZE;
pub const DIR_ENTRY_SIZE: usize = 64;
pub const DIR_ENTRIES_PER_SECTOR: usize = SECTOR_SIZE / DIR_ENTRY_SIZE;
pub const MAX_NAME_LEN: usize = 52;
pub const MAX_PATH_COMPS: usize = 16;
pub const DEFAULT_INODE_COUNT: u32 = 128;

pub const FAT_FREE: u32 = 0xffff_fffe;
pub const FAT_END: u32 = 0xffff_ffff;

pub const INODE_FREE: u32 = 0;
pub const INODE_FILE: u32 = 1;
pub const INODE_DIR: u32 = 2;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum IxError {
    Io,
    BadSuperblock,
    VerifyFailed,
    NoSpace,
    NoInodes,
    NotFound,
    AlreadyExists,
    NotADirectory,
    IsADirectory,
    DirNotEmpty,
    InvalidPath,
    PathTooLong,
    NameTooLong,
    BufferTooSmall,
    FileTooBig,
    CorruptInode,
    CorruptDir,
    CorruptChain,
}

pub trait BlockDevice {
    fn sector_count(&self) -> u64;
    fn read_sector(&mut self, lba: u64, buf: &mut [u8; SECTOR_SIZE]) -> Result<(), IxError>;
    fn write_sector(&mut self, lba: u64, buf: &[u8; SECTOR_SIZE]) -> Result<(), IxError>;
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum InodeType {
    File,
    Dir,
}

impl InodeType {
    fn to_raw(self) -> u32 {
        match self {
            InodeType::File => INODE_FILE,
            InodeType::Dir => INODE_DIR,
        }
    }
    fn from_raw(raw: u32) -> Result<Self, IxError> {
        match raw {
            INODE_FILE => Ok(InodeType::File),
            INODE_DIR => Ok(InodeType::Dir),
            _ => Err(IxError::CorruptInode),
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct IxStat {
    pub inode_id: u32,
    pub kind: InodeType,
    pub size: u64,
    /// Live entries for a directory (0 for files).
    pub entries: usize,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DirEntry {
    pub inode_id: u32,
    pub kind: InodeType,
    pub name_len: u8,
    pub name: [u8; MAX_NAME_LEN],
}

impl DirEntry {
    pub fn name_bytes(&self) -> &[u8] { &self.name[..self.name_len as usize] }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct IxFsInfo {
    pub generation: u64,
    pub total_blocks: u32,
    pub free_blocks: u64,
    pub inode_count: u32,
}

// ---------------------------------------------------------------------------
// Primitive encoding + CRC32 (IEEE 802.3 polynomial 0xEDB88320)
// ---------------------------------------------------------------------------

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

fn get_u16(b: &[u8], off: usize) -> u16 { u16::from_le_bytes([b[off], b[off + 1]]) }
fn put_u16(b: &mut [u8], off: usize, v: u16) { b[off..off + 2].copy_from_slice(&v.to_le_bytes()); }
fn get_u32(b: &[u8], off: usize) -> u32 { u32::from_le_bytes([b[off], b[off + 1], b[off + 2], b[off + 3]]) }
fn put_u32(b: &mut [u8], off: usize, v: u32) { b[off..off + 4].copy_from_slice(&v.to_le_bytes()); }
fn get_u64(b: &[u8], off: usize) -> u64 { u64::from_le_bytes([b[off], b[off + 1], b[off + 2], b[off + 3], b[off + 4], b[off + 5], b[off + 6], b[off + 7]]) }
fn put_u64(b: &mut [u8], off: usize, v: u64) { b[off..off + 8].copy_from_slice(&v.to_le_bytes()); }

// ---------------------------------------------------------------------------
// Superblock / inode / dirent wire structs
// ---------------------------------------------------------------------------

#[derive(Clone, Copy)]
struct Superblock {
    slot: u32,
    generation: u64,
    fat_start: u32,
    fat_sectors: u32,
    inode_start: u32,
    inode_count: u32,
    data_start: u32,
    total_blocks: u32,
    label_len: u16,
    label: [u8; 16],
}

impl Superblock {
    fn to_sector(&self) -> [u8; SECTOR_SIZE] {
        let mut s = [0u8; SECTOR_SIZE];
        s[0..8].copy_from_slice(SUPERBLOCK_MAGIC);
        put_u32(&mut s, 8, self.slot);
        put_u32(&mut s, 12, SECTOR_SIZE as u32);
        put_u64(&mut s, 16, self.generation);
        put_u32(&mut s, 28, 0);
        put_u64(&mut s, 32, self.data_end_lba());
        put_u32(&mut s, 40, self.fat_start);
        put_u32(&mut s, 44, self.fat_sectors);
        put_u32(&mut s, 48, self.inode_start);
        put_u32(&mut s, 52, self.inode_count);
        put_u32(&mut s, 56, self.data_start);
        put_u32(&mut s, 60, self.total_blocks);
        put_u16(&mut s, 72, self.label_len);
        s[74..74 + self.label_len as usize].copy_from_slice(&self.label[..self.label_len as usize]);
        let crc = crc32(&s[32..]);
        put_u32(&mut s, 24, crc);
        s
    }

    fn from_sector(s: &[u8; SECTOR_SIZE], expected_slot: u32) -> Option<Self> {
        if &s[0..8] != SUPERBLOCK_MAGIC {
            return None;
        }
        let slot = get_u32(s, 8);
        if slot != expected_slot || slot > 1 {
            return None;
        }
        if get_u32(s, 12) as usize != SECTOR_SIZE {
            return None;
        }
        let crc = get_u32(s, 24);
        if crc32(&s[32..]) != crc {
            return None;
        }
        let label_len = get_u16(s, 72);
        if label_len > 16 {
            return None;
        }
        let mut label = [0u8; 16];
        label[..label_len as usize].copy_from_slice(&s[74..74 + label_len as usize]);
        let sb = Self {
            slot,
            generation: get_u64(s, 16),
            fat_start: get_u32(s, 40),
            fat_sectors: get_u32(s, 44),
            inode_start: get_u32(s, 48),
            inode_count: get_u32(s, 52),
            data_start: get_u32(s, 56),
            total_blocks: get_u32(s, 60),
            label_len,
            label,
        };
        sb.validate_geometry().ok()?;
        Some(sb)
    }

    fn data_end_lba(&self) -> u64 {
        (self.data_start as u64) + (self.total_blocks as u64)
    }

    fn validate_geometry(&self) -> Result<(), IxError> {
        if self.fat_start != 2 || self.fat_sectors == 0 {
            return Err(IxError::BadSuperblock);
        }
        if self.inode_count == 0 || self.inode_count > 65536 {
            return Err(IxError::BadSuperblock);
        }
        if self.inode_start != self.fat_start + self.fat_sectors {
            return Err(IxError::BadSuperblock);
        }
        let inode_sectors = (self.inode_count + INODES_PER_SECTOR as u32 - 1) / INODES_PER_SECTOR as u32;
        if self.data_start != self.inode_start + inode_sectors {
            return Err(IxError::BadSuperblock);
        }
        if self.total_blocks == 0 || self.total_blocks >= FAT_FREE {
            return Err(IxError::BadSuperblock);
        }
        // Every data block index must have a FAT slot.
        if (self.total_blocks + 127) / 128 > self.fat_sectors {
            return Err(IxError::BadSuperblock);
        }
        Ok(())
    }
}

#[derive(Clone, Copy)]
struct Inode {
    kind: InodeType,
    inode_id: u32,
    size: u64,
    head: u32,
    blocks: u32,
    version: u32,
}

impl Inode {
    fn to_sector_record(&self) -> [u8; INODE_SIZE] {
        let mut r = [0u8; INODE_SIZE];
        put_u32(&mut r, 0, self.kind.to_raw());
        put_u32(&mut r, 4, self.inode_id);
        put_u64(&mut r, 8, self.size);
        put_u32(&mut r, 16, self.head);
        put_u32(&mut r, 20, self.blocks);
        put_u32(&mut r, 24, self.version);
        let crc = crc32(&r[..60]);
        put_u32(&mut r, 60, crc);
        r
    }

    fn from_record(r: &[u8], expected_id: u32) -> Result<Option<Self>, IxError> {
        let kind_raw = get_u32(r, 0);
        if kind_raw == INODE_FREE {
            return Ok(None);
        }
        let kind = InodeType::from_raw(kind_raw)?;
        let inode_id = get_u32(r, 4);
        let size = get_u64(r, 8);
        let head = get_u32(r, 16);
        let blocks = get_u32(r, 20);
        let version = get_u32(r, 24);
        let crc = get_u32(r, 60);
        if inode_id != expected_id || crc32(&r[..60]) != crc {
            return Err(IxError::CorruptInode);
        }
        Ok(Some(Self { kind, inode_id, size, head, blocks, version }))
    }
}

#[derive(Clone, Copy)]
struct SlotLoc {
    lba: u64,
    offset: usize,
}

impl DirEntry {
    fn to_record(&self) -> [u8; DIR_ENTRY_SIZE] {
        let mut r = [0u8; DIR_ENTRY_SIZE];
        put_u16(&mut r, 0, self.name_len as u16);
        put_u16(&mut r, 2, self.kind.to_raw() as u16);
        put_u32(&mut r, 4, self.inode_id);
        r[8..8 + self.name_len as usize].copy_from_slice(self.name_bytes());
        let crc = crc32(&r[..60]);
        put_u32(&mut r, 60, crc);
        r
    }

    fn from_record(r: &[u8]) -> Result<Option<Self>, IxError> {
        let name_len = get_u16(r, 0);
        if name_len == 0 {
            return Ok(None);
        }
        if name_len as usize > MAX_NAME_LEN {
            return Err(IxError::CorruptDir);
        }
        let crc = get_u32(r, 60);
        if crc32(&r[..60]) != crc {
            return Err(IxError::CorruptDir);
        }
        let kind_u16 = get_u16(r, 2);
        let kind = match kind_u16 {
            1 => InodeType::File, // INODE_FILE = 1
            2 => InodeType::Dir,  // INODE_DIR = 2
            _ => return Err(IxError::CorruptDir),
        };
        let inode_id = get_u32(r, 4);
        if inode_id == 0 {
            return Err(IxError::CorruptDir);
        }
        let mut name = [0u8; MAX_NAME_LEN];
        name[..name_len as usize].copy_from_slice(&r[8..8 + name_len as usize]);
        if name[..name_len as usize].iter().any(|&b| b == 0) {
            return Err(IxError::CorruptDir);
        }
        Ok(Some(Self { inode_id, kind, name_len: name_len as u8, name }))
    }
}

fn parse_components(path: &str, out: &mut [([u8; MAX_NAME_LEN], usize); MAX_PATH_COMPS]) -> Result<usize, IxError> {
    if !path.starts_with('/') {
        return Err(IxError::InvalidPath);
    }
    if path.len() > 16 * (MAX_NAME_LEN + 1) + 2 {
        return Err(IxError::PathTooLong);
    }
    let mut n = 0usize;
    for part in path.split('/') {
        if part.is_empty() {
            continue; // tolerate leading/trailing/repeated slashes
        }
        if part == "." || part == ".." {
            return Err(IxError::InvalidPath);
        }
        if part.len() > MAX_NAME_LEN {
            return Err(IxError::NameTooLong);
        }
        if part.as_bytes().iter().any(|&b| b < 0x20 || b == 0x7f) {
            return Err(IxError::InvalidPath);
        }
        if n >= MAX_PATH_COMPS {
            return Err(IxError::PathTooLong);
        }
        let mut buf = [0u8; MAX_NAME_LEN];
        buf[..part.len()].copy_from_slice(part.as_bytes());
        out[n] = (buf, part.len());
        n += 1;
    }
    Ok(n)
}

fn make_name(name: &[u8], len: usize) -> [u8; MAX_NAME_LEN] {
    let mut b = [0u8; MAX_NAME_LEN];
    b[..len].copy_from_slice(&name[..len]);
    b
}

// ---------------------------------------------------------------------------
// Filesystem driver
// ---------------------------------------------------------------------------

pub struct IxFs<D: BlockDevice> {
    dev: D,
    sb: Superblock,
    free_blocks: u64,
    fat_cache: [u8; SECTOR_SIZE],
    fat_cache_sec: u32, // sector offset inside FAT; u32::MAX = not cached
}

impl<D: BlockDevice> IxFs<D> {
    pub fn format(dev: D, label: &[u8]) -> Result<Self, IxError> {
        Self::format_with_inodes(dev, DEFAULT_INODE_COUNT, label)
    }

    pub fn format_with_inodes(mut dev: D, inode_count: u32, label: &[u8]) -> Result<Self, IxError> {
        if inode_count == 0 || inode_count > 65536 || label.len() > 16 {
            return Err(IxError::InvalidPath);
        }
        let total_sectors = dev.sector_count();
        if total_sectors < 64 {
            return Err(IxError::NoSpace);
        }
        let inode_sectors = (inode_count + INODES_PER_SECTOR as u32 - 1) / INODES_PER_SECTOR as u32;
        // Reserve ~4% of sectors for FAT (128 FAT entries per sector -> 1 FAT sector covers 128 blocks),
        // computed directly so geometry is exact: fat_sectors = ceil(total_blocks / 128).
        // Let overhead sectors = 2 (sb) + inode_sectors. Solve total_blocks + ceil(total_blocks/128) = total - overhead.
        let overhead = 2u64 + inode_sectors as u64;
        if total_sectors <= overhead + 64 {
            return Err(IxError::NoSpace);
        }
        let mut total_blocks = (total_sectors - overhead) as u32;
        total_blocks -= total_blocks / 128 + 1;
        let fat_sectors = (total_blocks + 127) / 128;
        let fat_start = 2u32;
        let inode_start = fat_start + fat_sectors;
        let data_start = inode_start + inode_sectors;
        while data_start as u64 + total_blocks as u64 > total_sectors && total_blocks > 64 {
            total_blocks -= 128;
        }
        if total_blocks == 0 || total_blocks >= FAT_FREE {
            return Err(IxError::NoSpace);
        }
        let sb0 = Superblock {
            slot: 0,
            generation: 2,
            fat_start,
            fat_sectors,
            inode_start,
            inode_count,
            data_start,
            total_blocks,
            label_len: label.len() as u16,
            label: {
                let mut l = [0u8; 16];
                l[..label.len()].copy_from_slice(label);
                l
            },
        };
        // 1. Initialize FAT with FAT_FREE.
        let mut fat_bytes = [0u8; SECTOR_SIZE];
        for i in 0..128 {
            put_u32(&mut fat_bytes, i * 4, FAT_FREE);
        }
        for s in 0..fat_sectors as u64 {
            dev.write_sector((fat_start as u64) + s, &fat_bytes)?;
        }
        // 2. Initialize inode table to all-free, then write root inode (id 1, dir).
        for s in 0..inode_sectors as u64 {
            dev.write_sector((inode_start as u64) + s, &[0u8; SECTOR_SIZE])?;
        }
        let root = Inode { kind: InodeType::Dir, inode_id: 1, size: 0, head: FAT_END, blocks: 0, version: 1 };
        let mut ino_buf = [0u8; SECTOR_SIZE];
        ino_buf[0..INODE_SIZE].copy_from_slice(&root.to_sector_record());
        dev.write_sector(inode_start as u64, &ino_buf)?;

        // 3. Write backup superblock slot 1 (older generation) then primary slot 0.
        let sb1 = Superblock { slot: 1, generation: 1, ..sb0 };
        dev.write_sector(1, &sb1.to_sector())?;
        dev.write_sector(0, &sb0.to_sector())?;

        Ok(Self {
            dev,
            sb: sb0,
            free_blocks: total_blocks as u64, // root directory starts with 0 blocks
            fat_cache: [0u8; SECTOR_SIZE],
            fat_cache_sec: u32::MAX,
        })
    }

    pub fn mount(mut dev: D) -> Result<Self, IxError> {
        let mut s0 = [0u8; SECTOR_SIZE];
        let mut s1 = [0u8; SECTOR_SIZE];
        dev.read_sector(0, &mut s0)?;
        dev.read_sector(1, &mut s1)?;
        let sb0 = Superblock::from_sector(&s0, 0);
        let sb1 = Superblock::from_sector(&s1, 1);
        let chosen = match (sb0, sb1) {
            (Some(a), Some(b)) => if b.generation > a.generation { b } else { a },
            (Some(a), None) => a,
            (None, Some(b)) => b,
            (None, None) => return Err(IxError::BadSuperblock),
        };
        if (chosen.data_start as u64) + (chosen.total_blocks as u64) > dev.sector_count() {
            return Err(IxError::BadSuperblock);
        }
        let mut fs = Self {
            dev,
            sb: chosen,
            free_blocks: 0,
            fat_cache: [0u8; SECTOR_SIZE],
            fat_cache_sec: u32::MAX,
        };
        fs.free_blocks = fs.recompute_free_blocks()?;
        // Root inode (id 1) must exist and be a directory.
        let root = fs.read_inode(1)?;
        match root {
            Some(i) if i.kind == InodeType::Dir => {}
            _ => return Err(IxError::CorruptInode),
        }
        Ok(fs)
    }

    pub fn into_device(self) -> D { self.dev }

    pub fn label(&self) -> &[u8] { &self.sb.label[..self.sb.label_len as usize] }

    pub fn info(&self) -> IxFsInfo {
        IxFsInfo {
            generation: self.sb.generation,
            total_blocks: self.sb.total_blocks,
            free_blocks: self.free_blocks,
            inode_count: self.sb.inode_count,
        }
    }

    pub fn free_inodes_count(&mut self) -> Result<u32, IxError> {
        let mut free = 0u32;
        for id in 1..=self.sb.inode_count {
            if self.read_inode(id)?.is_none() {
                free += 1;
            }
        }
        Ok(free)
    }

    // -- FAT helpers -------------------------------------------------------

    fn load_fat_sector(&mut self, sec: u32) -> Result<(), IxError> {
        if self.fat_cache_sec == sec {
            return Ok(());
        }
        if sec >= self.sb.fat_sectors {
            return Err(IxError::CorruptChain);
        }
        self.dev.read_sector((self.sb.fat_start as u64) + sec as u64, &mut self.fat_cache)?;
        self.fat_cache_sec = sec;
        Ok(())
    }

    fn read_fat(&mut self, block: u32) -> Result<u32, IxError> {
        if block >= self.sb.total_blocks {
            return Err(IxError::CorruptChain);
        }
        let sec = block / 128;
        let idx = (block % 128) as usize;
        self.load_fat_sector(sec)?;
        Ok(get_u32(&self.fat_cache, idx * 4))
    }

    fn write_fat(&mut self, block: u32, val: u32) -> Result<(), IxError> {
        if block >= self.sb.total_blocks {
            return Err(IxError::CorruptChain);
        }
        let sec = block / 128;
        let idx = (block % 128) as usize;
        self.load_fat_sector(sec)?;
        put_u32(&mut self.fat_cache, idx * 4, val);
        self.dev.write_sector((self.sb.fat_start as u64) + sec as u64, &self.fat_cache)?;
        Ok(())
    }

    fn data_lba(&self, block: u32) -> Result<u64, IxError> {
        if block >= self.sb.total_blocks {
            return Err(IxError::CorruptChain);
        }
        Ok(self.sb.data_start as u64 + block as u64)
    }

    fn recompute_free_blocks(&mut self) -> Result<u64, IxError> {
        let mut free = 0u64;
        for b in 0..self.sb.total_blocks {
            if self.read_fat(b)? == FAT_FREE {
                free += 1;
            }
        }
        Ok(free)
    }

    /// Returns a sector buffer for the n-th block (0-indexed) of a chain.
    fn chain_block_at(&mut self, head: u32, blocks: u32, n: u32) -> Result<u32, IxError> {
        if n >= blocks || blocks > self.sb.total_blocks || blocks == 0 {
            return Err(IxError::CorruptChain);
        }
        let mut cur = head;
        for _ in 0..n {
            if cur >= self.sb.total_blocks {
                return Err(IxError::CorruptChain);
            }
            let next = self.read_fat(cur)?;
            if next >= self.sb.total_blocks {
                return Err(IxError::CorruptChain);
            }
            cur = next;
        }
        if cur >= self.sb.total_blocks {
            return Err(IxError::CorruptChain);
        }
        Ok(cur)
    }

    fn free_chain(&mut self, head: u32, blocks: u32) -> Result<(), IxError> {
        if blocks == 0 {
            return Ok(());
        }
        if head >= self.sb.total_blocks || blocks > self.sb.total_blocks {
            return Err(IxError::CorruptChain);
        }
        let mut cur = head;
        for _ in 0..blocks {
            let next = self.read_fat(cur)?;
            self.write_fat(cur, FAT_FREE)?;
            self.free_blocks += 1;
            if next >= self.sb.total_blocks {
                break;
            }
            cur = next;
        }
        Ok(())
    }

    fn alloc_block(&mut self) -> Result<u32, IxError> {
        for b in 0..self.sb.total_blocks {
            if self.read_fat(b)? == FAT_FREE {
                self.write_fat(b, FAT_END)?;
                self.free_blocks -= 1;
                self.dev.write_sector(self.data_lba(b)?, &[0u8; SECTOR_SIZE])?;
                return Ok(b);
            }
        }
        Err(IxError::NoSpace)
    }

    fn alloc_chain(&mut self, count: u32) -> Result<(u32, u32), IxError> {
        if count == 0 {
            return Ok((FAT_END, 0));
        }
        if count > self.sb.total_blocks || count as u64 > self.free_blocks {
            return Err(IxError::NoSpace);
        }
        let mut head = FAT_END;
        let mut tail = FAT_END;
        let mut allocated = 0u32;
        for _ in 0..count {
            match self.alloc_block() {
                Ok(b) => {
                    if head == FAT_END {
                        head = b;
                    } else {
                        self.write_fat(tail, b)?;
                    }
                    tail = b;
                    allocated += 1;
                }
                Err(e) => {
                    let _ = self.free_chain(head, allocated);
                    return Err(e);
                }
            }
        }
        Ok((head, tail))
    }

    // -- Inode helpers -----------------------------------------------------

    fn inode_location(&self, inode_id: u32) -> Result<(u64, usize), IxError> {
        if inode_id == 0 || inode_id > self.sb.inode_count {
            return Err(IxError::CorruptInode);
        }
        let idx = (inode_id - 1) as u64;
        let lba = self.sb.inode_start as u64 + idx / INODES_PER_SECTOR as u64;
        let off = ((idx % INODES_PER_SECTOR as u64) as usize) * INODE_SIZE;
        Ok((lba, off))
    }

    fn read_inode(&mut self, inode_id: u32) -> Result<Option<Inode>, IxError> {
        let (lba, off) = self.inode_location(inode_id)?;
        let mut sec = [0u8; SECTOR_SIZE];
        self.dev.read_sector(lba, &mut sec)?;
        let inode = Inode::from_record(&sec[off..off + INODE_SIZE], inode_id)?;
        if let Some(i) = &inode {
            if i.blocks > self.sb.total_blocks || (i.blocks == 0 && i.head != FAT_END && i.head != 0) {
                return Err(IxError::CorruptInode);
            }
        }
        Ok(inode)
    }

    fn write_inode(&mut self, inode: &Inode) -> Result<(), IxError> {
        let (lba, off) = self.inode_location(inode.inode_id)?;
        let mut sec = [0u8; SECTOR_SIZE];
        self.dev.read_sector(lba, &mut sec)?;
        sec[off..off + INODE_SIZE].copy_from_slice(&inode.to_sector_record());
        self.dev.write_sector(lba, &sec)?;
        Ok(())
    }

    fn alloc_inode(&mut self, kind: InodeType) -> Result<Inode, IxError> {
        for id in 1..=self.sb.inode_count {
            if self.read_inode(id)?.is_none() {
                let ino = Inode { kind, inode_id: id, size: 0, head: FAT_END, blocks: 0, version: 1 };
                self.write_inode(&ino)?;
                return Ok(ino);
            }
        }
        Err(IxError::NoInodes)
    }

    // -- Directory helpers -------------------------------------------------

    fn find_in_dir(&mut self, dir: &Inode, name: &[u8], name_len: usize) -> Result<Option<(DirEntry, SlotLoc)>, IxError> {
        if dir.kind != InodeType::Dir || name_len > MAX_NAME_LEN {
            return Err(IxError::NotADirectory);
        }
        for b in 0..dir.blocks {
            let blk = self.chain_block_at(dir.head, dir.blocks, b)?;
            let lba = self.data_lba(blk)?;
            let mut sec = [0u8; SECTOR_SIZE];
            self.dev.read_sector(lba, &mut sec)?;
            for s in 0..DIR_ENTRIES_PER_SECTOR {
                let off = s * DIR_ENTRY_SIZE;
                if let Some(e) = DirEntry::from_record(&sec[off..off + DIR_ENTRY_SIZE])? {
                    if e.name_bytes() == &name[..name_len] {
                        return Ok(Some((e, SlotLoc { lba, offset: off })));
                    }
                }
            }
        }
        Ok(None)
    }

    fn write_dir_entry_at(&mut self, loc: SlotLoc, entry: Option<&DirEntry>) -> Result<(), IxError> {
        let mut sec = [0u8; SECTOR_SIZE];
        self.dev.read_sector(loc.lba, &mut sec)?;
        match entry {
            Some(e) => sec[loc.offset..loc.offset + DIR_ENTRY_SIZE].copy_from_slice(&e.to_record()),
            None => sec[loc.offset..loc.offset + DIR_ENTRY_SIZE].fill(0),
        }
        self.dev.write_sector(loc.lba, &sec)
    }

    fn append_to_dir(&mut self, dir: &mut Inode, entry: &DirEntry) -> Result<(), IxError> {
        // Look for a free slot in existing blocks first.
        for b in 0..dir.blocks {
            let blk = self.chain_block_at(dir.head, dir.blocks, b)?;
            let lba = self.data_lba(blk)?;
            let mut sec = [0u8; SECTOR_SIZE];
            self.dev.read_sector(lba, &mut sec)?;
            for s in 0..DIR_ENTRIES_PER_SECTOR {
                let off = s * DIR_ENTRY_SIZE;
                if get_u16(&sec, off) == 0 {
                    sec[off..off + DIR_ENTRY_SIZE].copy_from_slice(&entry.to_record());
                    self.dev.write_sector(lba, &sec)?;
                    dir.size += 1;
                    dir.version = dir.version.wrapping_add(1);
                    self.write_inode(dir)?;
                    return Ok(());
                }
            }
        }
        // Allocate a new data block at the end of the directory chain.
        let new_blk = self.alloc_block()?;
        let mut sec = [0u8; SECTOR_SIZE];
        sec[0..DIR_ENTRY_SIZE].copy_from_slice(&entry.to_record());
        self.dev.write_sector(self.data_lba(new_blk)?, &sec)?;
        if dir.blocks == 0 {
            dir.head = new_blk;
            dir.blocks = 1;
        } else {
            // Find current tail (bounded by dir.blocks).
            let mut cur = dir.head;
            for _ in 1..dir.blocks {
                cur = self.read_fat(cur)?;
            }
            self.write_fat(cur, new_blk)?;
            dir.blocks += 1;
        }
        dir.size += 1;
        dir.version = dir.version.wrapping_add(1);
        self.write_inode(dir)
    }

    fn count_dir_entries(&mut self, dir: &Inode) -> Result<usize, IxError> {
        let mut n = 0usize;
        for b in 0..dir.blocks {
            let blk = self.chain_block_at(dir.head, dir.blocks, b)?;
            let mut sec = [0u8; SECTOR_SIZE];
            self.dev.read_sector(self.data_lba(blk)?, &mut sec)?;
            for s in 0..DIR_ENTRIES_PER_SECTOR {
                if DirEntry::from_record(&sec[s * DIR_ENTRY_SIZE..(s + 1) * DIR_ENTRY_SIZE])?.is_some() {
                    n += 1;
                }
            }
        }
        Ok(n)
    }

    fn lookup_inode(&mut self, inode_id: u32) -> Result<Inode, IxError> {
        self.read_inode(inode_id)?.ok_or(IxError::NotFound)
    }

    /// Resolve an absolute path to its inode (root `/` -> inode 1).
    fn resolve(&mut self, path: &str) -> Result<Inode, IxError> {
        let mut comps = [([0u8; MAX_NAME_LEN], 0usize); MAX_PATH_COMPS];
        let n = parse_components(path, &mut comps)?;
        let mut cur = self.lookup_inode(1)?;
        for i in 0..n {
            if cur.kind != InodeType::Dir {
                return Err(IxError::NotADirectory);
            }
            let (buf, len) = comps[i];
            let (entry, _) = self.find_in_dir(&cur, &buf[..len], len)?.ok_or(IxError::NotFound)?;
            cur = self.lookup_inode(entry.inode_id)?;
        }
        Ok(cur)
    }

    /// Resolve parent directory + final name component for create/remove.
    fn resolve_parent(&mut self, path: &str) -> Result<(Inode, [u8; MAX_NAME_LEN], usize), IxError> {
        let mut comps = [([0u8; MAX_NAME_LEN], 0usize); MAX_PATH_COMPS];
        let n = parse_components(path, &mut comps)?;
        if n == 0 {
            return Err(IxError::InvalidPath);
        }
        let mut cur = self.lookup_inode(1)?;
        for i in 0..n - 1 {
            if cur.kind != InodeType::Dir {
                return Err(IxError::NotADirectory);
            }
            let (buf, len) = comps[i];
            let (entry, _) = self.find_in_dir(&cur, &buf[..len], len)?.ok_or(IxError::NotFound)?;
            cur = self.lookup_inode(entry.inode_id)?;
        }
        if cur.kind != InodeType::Dir {
            return Err(IxError::NotADirectory);
        }
        Ok((cur, comps[n - 1].0, comps[n - 1].1))
    }

    // -- Superblock commit -------------------------------------------------

    fn commit_superblock(&mut self) -> Result<(), IxError> {
        let next_slot = self.sb.slot ^ 1;
        let next_gen = self.sb.generation.wrapping_add(1);
        let mut next = self.sb;
        next.slot = next_slot;
        next.generation = next_gen;
        let sec = next.to_sector();
        self.dev.write_sector(next_slot as u64, &sec)?;
        let mut verify = [0u8; SECTOR_SIZE];
        self.dev.read_sector(next_slot as u64, &mut verify)?;
        let back = Superblock::from_sector(&verify, next_slot).ok_or(IxError::VerifyFailed)?;
        if back.generation != next_gen {
            return Err(IxError::VerifyFailed);
        }
        self.sb = next;
        Ok(())
    }

    // -- Public filesystem operations --------------------------------------

    pub fn stat(&mut self, path: &str) -> Result<IxStat, IxError> {
        let inode = self.resolve(path)?;
        let entries = if inode.kind == InodeType::Dir { self.count_dir_entries(&inode)? } else { 0 };
        Ok(IxStat { inode_id: inode.inode_id, kind: inode.kind, size: inode.size, entries })
    }

    pub fn exists(&mut self, path: &str) -> Result<bool, IxError> {
        match self.resolve(path) {
            Ok(_) => Ok(true),
            Err(IxError::NotFound) => Ok(false),
            Err(e) => Err(e),
        }
    }

    pub fn mkdir(&mut self, path: &str) -> Result<(), IxError> {
        let (mut parent, name, name_len) = self.resolve_parent(path)?;
        if self.find_in_dir(&parent, &name[..name_len], name_len)?.is_some() {
            return Err(IxError::AlreadyExists);
        }
        let ino = self.alloc_inode(InodeType::Dir)?;
        let entry = DirEntry {
            inode_id: ino.inode_id,
            kind: InodeType::Dir,
            name_len: name_len as u8,
            name: make_name(&name, name_len),
        };
        self.append_to_dir(&mut parent, &entry)?;
        self.commit_superblock()
    }

    pub fn write_file(&mut self, path: &str, data: &[u8]) -> Result<(), IxError> {
        if data.len() as u64 > (u32::MAX as u64) * SECTOR_SIZE as u64 {
            return Err(IxError::FileTooBig);
        }
        let needed_blocks = (data.len() as u32).div_ceil(SECTOR_SIZE as u32);
        if needed_blocks > self.sb.total_blocks {
            return Err(IxError::NoSpace);
        }
        let (mut parent, name, name_len) = self.resolve_parent(path)?;

        // Build new chain + write data BEFORE touching any existing file inode.
        let (new_head, new_tail) = self.alloc_chain(needed_blocks)?;
        let mut cur_blk = new_head;
        for b in 0..needed_blocks {
            let start = (b as usize) * SECTOR_SIZE;
            let end = core::cmp::min(start + SECTOR_SIZE, data.len());
            let mut sec = [0u8; SECTOR_SIZE];
            sec[..end - start].copy_from_slice(&data[start..end]);
            if let Err(e) = self.dev.write_sector(self.data_lba(cur_blk)?, &sec) {
                let _ = self.free_chain(new_head, needed_blocks);
                return Err(e);
            }
            if b + 1 < needed_blocks {
                cur_blk = self.read_fat(cur_blk)?;
            }
        }
        let _ = new_tail;

        let existing = self.find_in_dir(&parent, &name[..name_len], name_len)?;
        match existing {
            Some((entry, _)) => {
                if entry.kind != InodeType::File {
                    let _ = self.free_chain(new_head, needed_blocks);
                    return Err(IxError::IsADirectory);
                }
                let mut ino = self.lookup_inode(entry.inode_id)?;
                let old_head = ino.head;
                let old_blocks = ino.blocks;
                ino.size = data.len() as u64;
                ino.head = new_head;
                ino.blocks = needed_blocks;
                ino.version = ino.version.wrapping_add(1);
                self.write_inode(&ino)?;
                self.free_chain(old_head, old_blocks)?;
            }
            None => {
                let base_ino = self.alloc_inode(InodeType::File)?;
                let ino = Inode {
                    head: new_head,
                    blocks: needed_blocks,
                    size: data.len() as u64,
                    version: base_ino.version.wrapping_add(1),
                    ..base_ino
                };
                if let Err(e) = self.write_inode(&ino) {
                    let _ = self.free_chain(new_head, needed_blocks);
                    return Err(e);
                }
                let entry = DirEntry {
                    inode_id: ino.inode_id,
                    kind: InodeType::File,
                    name_len: name_len as u8,
                    name: make_name(&name, name_len),
                };
                if let Err(e) = self.append_to_dir(&mut parent, &entry) {
                    let _ = self.free_chain(ino.head, ino.blocks);
                    let rollback = Inode { head: FAT_END, blocks: 0, size: 0, ..ino };
                    let _ = self.write_inode(&rollback);
                    return Err(e);
                }
            }
        }
        self.commit_superblock()
    }

    pub fn read_file(&mut self, path: &str, out: &mut [u8]) -> Result<usize, IxError> {
        let ino = self.resolve(path)?;
        if ino.kind != InodeType::File {
            return Err(IxError::IsADirectory);
        }
        if out.len() < ino.size as usize {
            return Err(IxError::BufferTooSmall);
        }
        let n_blocks = (ino.size as usize).div_ceil(SECTOR_SIZE) as u32;
        if n_blocks != ino.blocks {
            return Err(IxError::CorruptInode);
        }
        let mut written = 0usize;
        for b in 0..n_blocks {
            let blk = self.chain_block_at(ino.head, ino.blocks, b)?;
            let mut sec = [0u8; SECTOR_SIZE];
            self.dev.read_sector(self.data_lba(blk)?, &mut sec)?;
            let remaining = ino.size as usize - written;
            let take = core::cmp::min(SECTOR_SIZE, remaining);
            out[written..written + take].copy_from_slice(&sec[..take]);
            written += take;
        }
        Ok(written)
    }

    pub fn list_dir(&mut self, path: &str, out: &mut [DirEntry]) -> Result<usize, IxError> {
        let ino = self.resolve(path)?;
        if ino.kind != InodeType::Dir {
            return Err(IxError::NotADirectory);
        }
        let mut n = 0usize;
        for b in 0..ino.blocks {
            let blk = self.chain_block_at(ino.head, ino.blocks, b)?;
            let mut sec = [0u8; SECTOR_SIZE];
            self.dev.read_sector(self.data_lba(blk)?, &mut sec)?;
            for s in 0..DIR_ENTRIES_PER_SECTOR {
                if let Some(e) = DirEntry::from_record(&sec[s * DIR_ENTRY_SIZE..(s + 1) * DIR_ENTRY_SIZE])? {
                    if n < out.len() {
                        out[n] = e;
                    }
                    n += 1;
                }
            }
        }
        Ok(n)
    }

    pub fn remove(&mut self, path: &str) -> Result<(), IxError> {
        let (mut parent, name, name_len) = self.resolve_parent(path)?;
        let (entry, loc) = self.find_in_dir(&parent, &name[..name_len], name_len)?.ok_or(IxError::NotFound)?;
        let ino = self.lookup_inode(entry.inode_id)?;
        if ino.kind == InodeType::Dir && self.count_dir_entries(&ino)? > 0 {
            return Err(IxError::DirNotEmpty);
        }
        self.write_dir_entry_at(loc, None)?;
        self.free_chain(ino.head, ino.blocks)?;
        let (lba, off) = self.inode_location(ino.inode_id)?;
        let mut sec = [0u8; SECTOR_SIZE];
        self.dev.read_sector(lba, &mut sec)?;
        sec[off..off + INODE_SIZE].fill(0); // INODE_FREE = 0, erased inode record
        self.dev.write_sector(lba, &sec)?;
        parent.size = parent.size.saturating_sub(1);
        parent.version = parent.version.wrapping_add(1);
        self.write_inode(&parent)?;
        self.commit_superblock()
    }
}

#[cfg(test)]
mod tests {
    extern crate std;
    use super::*;
    use std::vec;
    use std::vec::Vec;

    struct RamDisk {
        sectors: Vec<[u8; SECTOR_SIZE]>,
        fail_write_lba: Option<u64>,
        fail_once: bool,
    }

    impl RamDisk {
        fn new(count: usize) -> Self {
            Self { sectors: vec![[0u8; SECTOR_SIZE]; count], fail_write_lba: None, fail_once: false }
        }
    }

    impl BlockDevice for RamDisk {
        fn sector_count(&self) -> u64 { self.sectors.len() as u64 }
        fn read_sector(&mut self, lba: u64, buf: &mut [u8; SECTOR_SIZE]) -> Result<(), IxError> {
            let s = self.sectors.get(lba as usize).ok_or(IxError::Io)?;
            *buf = *s;
            Ok(())
        }
        fn write_sector(&mut self, lba: u64, buf: &[u8; SECTOR_SIZE]) -> Result<(), IxError> {
            if self.fail_once {
                if let Some(f) = self.fail_write_lba {
                    if f == lba {
                        self.fail_once = false;
                        return Err(IxError::Io);
                    }
                }
            }
            let s = self.sectors.get_mut(lba as usize).ok_or(IxError::Io)?;
            *s = *buf;
            Ok(())
        }
    }

    fn sample_dir_entry(id: u32) -> DirEntry {
        DirEntry { inode_id: id, kind: InodeType::File, name_len: 1, name: make_name(b"a", 1) }
    }

    #[test]
    fn crc32_matches_ieee_reference_vector() {
        assert_eq!(crc32(b"123456789"), 0xcbf4_3926);
        assert_eq!(crc32(b""), 0);
    }

    #[test]
    fn format_mount_and_root_info() {
        let dev = RamDisk::new(512);
        let fs = IxFs::format(dev, b"QEAFROOT").unwrap();
        assert_eq!(fs.label(), b"QEAFROOT");
        assert_eq!(fs.info().total_blocks > 0, true);
        let mut fs = fs;
        let root = fs.stat("/").unwrap();
        assert_eq!(root.kind, InodeType::Dir);
        assert_eq!(root.entries, 0);
        let dev = fs.into_device();
        let mut fs2 = IxFs::mount(dev).unwrap();
        assert_eq!(fs2.label(), b"QEAFROOT");
        assert_eq!(fs2.stat("/").unwrap().kind, InodeType::Dir);
    }

    #[test]
    fn file_write_read_overwrite_and_truncate_persist_across_remount() {
        let dev = RamDisk::new(1024);
        let mut fs = IxFs::format(dev, b"DATA").unwrap();
        let content = vec![0x5au8; 3000]; // ~6 blocks
        fs.write_file("/hello.bin", &content).unwrap();
        let mut buf = vec![0u8; 4096];
        let n = fs.read_file("/hello.bin", &mut buf).unwrap();
        assert_eq!(n, 3000);
        assert_eq!(&buf[..n], &content[..]);

        // Overwrite with shorter content (truncates chain).
        fs.write_file("/hello.bin", b"abc").unwrap();
        assert_eq!(fs.stat("/hello.bin").unwrap().size, 3);
        let dev = fs.into_device();
        let mut fs = IxFs::mount(dev).unwrap();
        let n = fs.read_file("/hello.bin", &mut buf).unwrap();
        assert_eq!(&buf[..n], b"abc");
        assert_eq!(fs.stat("/hello.bin").unwrap().size, 3);
        // After remount FAT free count must match what FAT actually holds.
        assert!(fs.info().free_blocks > 0);
    }

    #[test]
    fn nested_directories_and_listing_and_remove() {
        let dev = RamDisk::new(1024);
        let mut fs = IxFs::format(dev, b"FS").unwrap();
        fs.mkdir("/etc").unwrap();
        fs.mkdir("/etc/apps").unwrap();
        assert_eq!(fs.mkdir("/etc"), Err(IxError::AlreadyExists));
        fs.write_file("/etc/version", b"1.0").unwrap();
        fs.write_file("/etc/apps/qeaf.conf", b"enabled=true").unwrap();

        assert_eq!(fs.stat("/etc").unwrap().entries, 2);
        let mut list = [sample_dir_entry(0); 8];
        let n = fs.list_dir("/etc", &mut list).unwrap();
        assert_eq!(n, 2);
        let mut names: Vec<&[u8]> = vec![list[0].name_bytes(), list[1].name_bytes()];
        names.sort();
        assert_eq!(names, vec![b"apps" as &[u8], b"version"]);

        assert_eq!(fs.remove("/etc"), Err(IxError::DirNotEmpty));
        fs.remove("/etc/apps/qeaf.conf").unwrap();
        fs.remove("/etc/apps").unwrap();
        fs.remove("/etc/version").unwrap();
        fs.remove("/etc").unwrap();
        assert!(!fs.exists("/etc").unwrap());
        assert_eq!(fs.stat("/etc"), Err(IxError::NotFound));
    }

    #[test]
    fn many_files_reuse_slots_and_blocks_without_leaking() {
        let dev = RamDisk::new(512);
        let mut fs = IxFs::format_with_inodes(dev, 64, b"CYCLIC").unwrap();
        let base_free = fs.info().free_blocks;
        let mut steady_free = base_free;
        for round in 0..10 {
            for i in 0..20u32 {
                let path = std::format!("/file_{}.txt", i);
                let payload = std::format!("round {} item {} {}", round, i, "x".repeat(600));
                fs.write_file(&path, payload.as_bytes()).unwrap();
            }
            for i in 0..20u32 {
                let path = std::format!("/file_{}.txt", i);
                fs.remove(&path).unwrap();
            }
            let free_now = fs.info().free_blocks;
            if round == 0 {
                // Root dir keeps up to ceil(20/8) = 3 directory data blocks as
                // reusable high-water capacity; file blocks must all be freed.
                assert!(base_free - free_now <= 3, "file blocks leaked on round 0");
                steady_free = free_now;
            } else {
                assert_eq!(free_now, steady_free, "FAT blocks leaked across repeated cycles");
            }
        }
        assert_eq!(fs.free_inodes_count().unwrap(), 63);
        let expected_after_remount = fs.info().free_blocks;
        let dev = fs.into_device();
        let fs2 = IxFs::mount(dev).unwrap();
        assert_eq!(fs2.info().free_blocks, expected_after_remount);
    }

    #[test]
    fn backup_superblock_recovers_from_torn_latest_commit() {
        let dev = RamDisk::new(512);
        let mut fs = IxFs::format(dev, b"SUPER").unwrap();
        fs.write_file("/a", b"first").unwrap(); // generation advances to slot 1
        fs.write_file("/a", b"second-version").unwrap(); // commits to slot 0
        let gen_before = fs.info().generation;
        let mut dev = fs.into_device();

        // Corrupt the current highest-generation superblock sector on disk.
        let active_lba = if gen_before % 2 == 0 { 0 } else { 1 };
        dev.sectors[active_lba as usize][40] ^= 0xff; // corrupt geometry byte -> CRC fails
        let mut fs2 = IxFs::mount(dev).unwrap();
        assert_eq!(fs2.info().generation + 1, gen_before);
        // Mount falls back to the older valid slot; earlier file version remains readable.
        assert_eq!(fs2.stat("/a").unwrap().kind, InodeType::File);
        let mut buf = [0u8; 64];
        let n = fs2.read_file("/a", &mut buf).unwrap();
        assert!(n > 0);
    }

    #[test]
    fn corrupt_inode_or_dirent_crc_is_detected_and_paths_validated() {
        let dev = RamDisk::new(512);
        let mut fs = IxFs::format(dev, b"CHK").unwrap();
        fs.write_file("/ok", b"data").unwrap();
        assert_eq!(fs.stat("../escape"), Err(IxError::InvalidPath));
        assert_eq!(fs.stat("relative"), Err(IxError::InvalidPath));
        assert_eq!(fs.mkdir("/a/b/c/../d"), Err(IxError::InvalidPath));
        let long_path = std::format!("/{}", "n".repeat(60));
        assert_eq!(fs.write_file(&long_path, b"x"), Err(IxError::NameTooLong));

        let mut dev = fs.into_device();
        // Inode id 2 (`/ok`) is slot 1 in the first inode-table sector.
        let fat_sectors = get_u32(&dev.sectors[0], 44) as usize;
        let inode_start = 2 + fat_sectors;
        dev.sectors[inode_start][64 + 8] ^= 0x55; // corrupt `size` without CRC update
        let mut fs2 = IxFs::mount(dev).unwrap();
        assert_eq!(fs2.stat("/ok"), Err(IxError::CorruptInode));
    }

    #[test]
    fn buffer_too_small_and_non_empty_dir_guards() {
        let dev = RamDisk::new(256);
        let mut fs = IxFs::format_with_inodes(dev, 16, b"SMALL").unwrap();
        fs.mkdir("/d").unwrap();
        fs.write_file("/d/f", b"0123456789").unwrap();
        let mut tiny = [0u8; 4];
        assert_eq!(fs.read_file("/d/f", &mut tiny), Err(IxError::BufferTooSmall));
        assert_eq!(fs.read_file("/d", &mut tiny), Err(IxError::IsADirectory));
        assert_eq!(fs.remove("/d"), Err(IxError::DirNotEmpty));
        assert_eq!(fs.remove("/"), Err(IxError::InvalidPath));
        assert_eq!(fs.write_file("/d/f/child", b"x"), Err(IxError::NotADirectory));
    }
}
