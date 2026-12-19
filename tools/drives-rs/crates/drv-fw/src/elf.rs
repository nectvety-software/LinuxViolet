//! Bounds-checked ELF32/ELF64 program-header reader.
//!
//! Only what firmware loading needs: class, machine, entry point and the
//! program headers (segments).  Section headers are deliberately ignored -
//! Qualcomm firmware images do not use them for loading.

use drv_core::{Error, Result};

pub const ELF_MAGIC: [u8; 4] = [0x7f, b'E', b'L', b'F'];
pub const EI_CLASS: usize = 4;
pub const EI_DATA: usize = 5;
pub const ELFCLASS32: u8 = 1;
pub const ELFCLASS64: u8 = 2;
pub const ELFDATA2LSB: u8 = 1;

/// Machine ids that appear in violet firmware.
pub const EM_QDSP6: u16 = 164;
pub const EM_ARM: u16 = 40;
pub const EM_AARCH64: u16 = 183;

/// ELF class (32/64-bit).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Class {
    Elf32,
    Elf64,
}

fn u16_at(data: &[u8], off: usize) -> Result<u16> {
    data.get(off..off + 2)
        .map(|b| u16::from_le_bytes([b[0], b[1]]))
        .ok_or(Error::BadImage)
}

fn u32_at(data: &[u8], off: usize) -> Result<u32> {
    data.get(off..off + 4)
        .map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
        .ok_or(Error::BadImage)
}

fn u64_at(data: &[u8], off: usize) -> Result<u64> {
    data.get(off..off + 8)
        .map(|b| {
            let mut a = [0u8; 8];
            a.copy_from_slice(b);
            u64::from_le_bytes(a)
        })
        .ok_or(Error::BadImage)
}

/// A parsed ELF image borrowed from the caller's buffer.
#[derive(Debug, Clone, Copy)]
pub struct Elf<'a> {
    data: &'a [u8],
    class: Class,
    machine: u16,
    entry: u64,
    phoff: u64,
    phentsize: u16,
    phnum: u16,
}

impl<'a> Elf<'a> {
    /// Parse and validate the ELF header.
    pub fn parse(data: &'a [u8]) -> Result<Self> {
        if data.len() < 16 || data[..4] != ELF_MAGIC {
            return Err(Error::BadImage);
        }
        let class = match data[EI_CLASS] {
            ELFCLASS32 => Class::Elf32,
            ELFCLASS64 => Class::Elf64,
            _ => return Err(Error::BadImage),
        };
        if data[EI_DATA] != ELFDATA2LSB {
            // Qualcomm firmware is little-endian; refuse instead of guessing.
            return Err(Error::BadImage);
        }
        let (machine, entry, phoff, phentsize, phnum) = match class {
            Class::Elf32 => (
                u16_at(data, 18)?,
                u32_at(data, 24)? as u64,
                u32_at(data, 28)? as u64,
                u16_at(data, 42)?,
                u16_at(data, 44)?,
            ),
            Class::Elf64 => (
                u16_at(data, 18)?,
                u64_at(data, 24)?,
                u64_at(data, 32)?,
                u16_at(data, 54)?,
                u16_at(data, 56)?,
            ),
        };
        let expected = match class {
            Class::Elf32 => 32,
            Class::Elf64 => 56,
        };
        if phentsize as usize != expected {
            return Err(Error::BadImage);
        }
        let table_end = phoff
            .checked_add(phnum as u64 * phentsize as u64)
            .ok_or(Error::BadImage)?;
        if table_end > data.len() as u64 {
            return Err(Error::BadImage);
        }
        Ok(Self { data, class, machine, entry, phoff, phentsize, phnum })
    }

    pub fn class(&self) -> Class {
        self.class
    }

    pub fn machine(&self) -> u16 {
        self.machine
    }

    pub fn entry(&self) -> u64 {
        self.entry
    }

    pub fn program_header_count(&self) -> usize {
        self.phnum as usize
    }

    pub fn data(&self) -> &'a [u8] {
        self.data
    }

    /// Parse program header `index` metadata without requiring its payload to
    /// live inside this ELF buffer.
    ///
    /// Split Qualcomm `.mdt` images keep their segment payloads in sibling
    /// `.bNN` files, so `p_offset` is an offset in the combined split-image
    /// layout and can be larger than the `.mdt` file itself.  Splitters such
    /// as `Mdt` use this method; full-image ELF loaders use
    /// [`Elf::program_header`], which additionally bounds-checks the slice.
    pub fn program_header_metadata(&self, index: usize) -> Result<ProgramHeaderMeta> {
        if index >= self.phnum as usize {
            return Err(Error::InvalidArgument);
        }
        let off = self.phoff as usize + index * self.phentsize as usize;
        let d = self.data;
        let (p_type, offset, vaddr, paddr, file_size, mem_size, flags, align) = match self.class {
            Class::Elf32 => (
                u32_at(d, off)?,
                u32_at(d, off + 4)? as u64,
                u32_at(d, off + 8)? as u64,
                u32_at(d, off + 12)? as u64,
                u32_at(d, off + 16)? as u64,
                u32_at(d, off + 20)? as u64,
                u32_at(d, off + 24)?,
                u32_at(d, off + 28)? as u64,
            ),
            Class::Elf64 => (
                u32_at(d, off)?,
                u64_at(d, off + 8)?,
                u64_at(d, off + 16)?,
                u64_at(d, off + 24)?,
                u64_at(d, off + 32)?,
                u64_at(d, off + 40)?,
                u32_at(d, off + 4)?,
                u64_at(d, off + 48)?,
            ),
        };
        Ok(ProgramHeaderMeta {
            index,
            p_type,
            offset,
            vaddr,
            paddr,
            file_size,
            mem_size,
            flags,
            align,
        })
    }

    /// Parse program header `index` and its in-file payload slice.
    pub fn program_header(&self, index: usize) -> Result<Segment<'a>> {
        let ph = self.program_header_metadata(index)?;
        let d = self.data;
        if ph.offset.checked_add(ph.file_size).ok_or(Error::BadImage)? > d.len() as u64 {
            return Err(Error::BadImage);
        }
        Ok(Segment {
            index,
            p_type: ph.p_type,
            offset: ph.offset,
            vaddr: ph.vaddr,
            paddr: ph.paddr,
            file_size: ph.file_size,
            mem_size: ph.mem_size,
            flags: ph.flags,
            align: ph.align,
            data: &d[ph.offset as usize..(ph.offset + ph.file_size) as usize],
        })
    }

    /// Iterate over all program headers, stopping at the first error.
    pub fn segments(&self) -> impl Iterator<Item = Result<Segment<'a>>> + '_ {
        (0..self.phnum as usize).map(move |i| self.program_header(i))
    }
}

/// Program header fields without a borrowed payload slice.
#[derive(Debug, Clone, Copy)]
pub struct ProgramHeaderMeta {
    pub index: usize,
    pub p_type: u32,
    pub offset: u64,
    pub vaddr: u64,
    pub paddr: u64,
    pub file_size: u64,
    pub mem_size: u64,
    pub flags: u32,
    pub align: u64,
}

/// One ELF program header.
#[derive(Debug, Clone, Copy)]
pub struct Segment<'a> {
    pub index: usize,
    pub p_type: u32,
    pub offset: u64,
    pub vaddr: u64,
    pub paddr: u64,
    pub file_size: u64,
    pub mem_size: u64,
    pub flags: u32,
    pub align: u64,
    data: &'a [u8],
}

impl<'a> Segment<'a> {
    /// File-backed contents of the segment.
    pub fn data(&self) -> &'a [u8] {
        self.data
    }
}

/// Minimal ELF32 builder used by tests and by tools that need to synthesise an
/// image (not used at runtime on the device).
#[cfg(any(test, feature = "std"))]
pub fn build_elf32(entry: u64, segments: &[(u32, u64, u64, &[u8])]) -> std::vec::Vec<u8> {
    let phnum = segments.len();
    let ehsize = 52u32;
    let phentsize = 32u32;
    let mut data_off = ehsize + phentsize * phnum as u32;
    let mut out = std::vec::Vec::new();
    out.extend_from_slice(&ELF_MAGIC);
    out.push(ELFCLASS32);
    out.push(ELFDATA2LSB);
    out.push(1); // version
    out.resize(16, 0);
    out.extend_from_slice(&2u16.to_le_bytes()); // ET_EXEC
    out.extend_from_slice(&EM_ARM.to_le_bytes());
    out.extend_from_slice(&1u32.to_le_bytes()); // version
    out.extend_from_slice(&(entry as u32).to_le_bytes());
    out.extend_from_slice(&ehsize.to_le_bytes()); // phoff
    out.extend_from_slice(&0u32.to_le_bytes()); // shoff
    out.extend_from_slice(&0u32.to_le_bytes()); // flags
    out.extend_from_slice(&(ehsize as u16).to_le_bytes());
    out.extend_from_slice(&(phentsize as u16).to_le_bytes());
    out.extend_from_slice(&(phnum as u16).to_le_bytes());
    out.extend_from_slice(&0u16.to_le_bytes()); // shentsize
    out.extend_from_slice(&0u16.to_le_bytes()); // shnum
    out.extend_from_slice(&0u16.to_le_bytes()); // shstrndx
    for (p_type, vaddr, flags, payload) in segments {
        let offset = data_off;
        data_off += payload.len() as u32;
        out.extend_from_slice(&p_type.to_le_bytes());
        out.extend_from_slice(&offset.to_le_bytes());
        out.extend_from_slice(&(*vaddr as u32).to_le_bytes());
        out.extend_from_slice(&(*vaddr as u32).to_le_bytes());
        out.extend_from_slice(&(payload.len() as u32).to_le_bytes());
        out.extend_from_slice(&(payload.len() as u32).to_le_bytes());
        out.extend_from_slice(&(*flags as u32).to_le_bytes());
        out.extend_from_slice(&0u32.to_le_bytes());
    }
    for (_, _, _, payload) in segments {
        out.extend_from_slice(payload);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_a_synthetic_elf() {
        let img = build_elf32(0x1000, &[(1, 0x8000_0000, 5, &[1, 2, 3, 4]), (1, 0x8000_1000, 6, &[9; 8])]);
        let elf = Elf::parse(&img).unwrap();
        assert_eq!(elf.class(), Class::Elf32);
        assert_eq!(elf.machine(), EM_ARM);
        assert_eq!(elf.entry(), 0x1000);
        assert_eq!(elf.program_header_count(), 2);
        let s0 = elf.program_header(0).unwrap();
        assert_eq!(s0.vaddr, 0x8000_0000);
        assert_eq!(s0.data(), &[1, 2, 3, 4]);
        let s1 = elf.program_header(1).unwrap();
        assert_eq!(s1.data(), &[9; 8]);
        assert_eq!(elf.program_header(2).err(), Some(Error::InvalidArgument));
        assert_eq!(elf.segments().count(), 2);
    }

    #[test]
    fn rejects_bad_images() {
        assert_eq!(Elf::parse(&[]).err(), Some(Error::BadImage));
        assert_eq!(Elf::parse(b"NOPE").err(), Some(Error::BadImage));
        let mut img = build_elf32(0, &[(1, 0, 0, &[0; 4])]);
        img[EI_CLASS] = 9;
        assert_eq!(Elf::parse(&img).err(), Some(Error::BadImage));
        let mut img = build_elf32(0, &[(1, 0, 0, &[0; 4])]);
        img[EI_DATA] = 2; // big endian: unsupported
        assert_eq!(Elf::parse(&img).err(), Some(Error::BadImage));
    }

    #[test]
    fn rejects_out_of_range_program_headers() {
        let mut img = build_elf32(0, &[(1, 0, 0, &[0; 4])]);
        // phoff beyond the buffer
        img[28..32].copy_from_slice(&0xffffu32.to_le_bytes());
        assert_eq!(Elf::parse(&img).err(), Some(Error::BadImage));
        // segment payload beyond the buffer still fails the slicing reader
        let payload = build_elf32(0, &[(1, 0, 0, &[0; 4])]);
        let phoff = u32::from_le_bytes(payload[28..32].try_into().unwrap()) as usize;
        let mut img = payload.clone();
        img[phoff + 4..phoff + 8].copy_from_slice(&4096u32.to_le_bytes());
        let elf = Elf::parse(&img).unwrap();
        assert_eq!(elf.program_header(0).err(), Some(Error::BadImage));
        let meta = elf.program_header_metadata(0).unwrap();
        assert_eq!(meta.offset, 4096);
        assert_eq!(meta.file_size, 4);
    }

    #[test]
    fn parses_a_real_elf64_header() {
        // Synthesise an ELF64 header with one program header.
        let mut img = std::vec::Vec::new();
        img.extend_from_slice(&ELF_MAGIC);
        img.push(ELFCLASS64);
        img.push(ELFDATA2LSB);
        img.push(1);
        img.resize(16, 0);
        img.extend_from_slice(&2u16.to_le_bytes()); // type
        img.extend_from_slice(&EM_AARCH64.to_le_bytes());
        img.extend_from_slice(&1u32.to_le_bytes());
        img.extend_from_slice(&0x4000u64.to_le_bytes()); // entry
        img.extend_from_slice(&64u64.to_le_bytes()); // phoff
        img.extend_from_slice(&0u64.to_le_bytes()); // shoff
        img.extend_from_slice(&0u32.to_le_bytes()); // flags
        img.extend_from_slice(&64u16.to_le_bytes()); // ehsize
        img.extend_from_slice(&56u16.to_le_bytes()); // phentsize
        img.extend_from_slice(&1u16.to_le_bytes()); // phnum
        img.extend_from_slice(&0u16.to_le_bytes());
        img.extend_from_slice(&0u16.to_le_bytes());
        img.extend_from_slice(&0u16.to_le_bytes());
        // program header
        img.extend_from_slice(&1u32.to_le_bytes()); // p_type
        img.extend_from_slice(&5u32.to_le_bytes()); // p_flags
        img.extend_from_slice(&120u64.to_le_bytes()); // offset: payload follows the phdr
        img.extend_from_slice(&0u64.to_le_bytes()); // vaddr
        img.extend_from_slice(&0u64.to_le_bytes()); // paddr
        img.extend_from_slice(&4u64.to_le_bytes()); // filesz
        img.extend_from_slice(&4u64.to_le_bytes()); // memsz
        img.extend_from_slice(&4u64.to_le_bytes()); // align
        img.extend_from_slice(&[0xaa, 0xbb, 0xcc, 0xdd]); // payload at offset 112
        let elf = Elf::parse(&img).unwrap();
        assert_eq!(elf.class(), Class::Elf64);
        assert_eq!(elf.entry(), 0x4000);
        let seg = elf.program_header(0).unwrap();
        assert_eq!(seg.file_size, 4);
        assert_eq!(seg.data(), &[0xaa, 0xbb, 0xcc, 0xdd]);
    }
}
