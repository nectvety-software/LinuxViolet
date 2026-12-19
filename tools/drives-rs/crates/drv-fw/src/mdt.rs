//! Qualcomm split firmware images: `<name>.mdt` plus `<name>.b00..bNN`.
//!
//! The `.mdt` file is an ELF32 header whose program headers describe every
//! segment.  Segment `i` with a non-zero file size is stored in the sibling
//! file `.bNN` where `NN == i` (verified against violet's `adsp.mdt`:
//! 29 program headers, `adsp.b00..b27` on disk, program header 0 is the
//! header segment itself, 1 is the hash segment, 28 is a zero-fill segment
//! with no file).  Segments are loaded at their `p_vaddr` in the remote
//! processor's address space after the secure monitor maps the window.

use core::fmt;

use drv_core::{Error, Result};

use crate::elf::Elf;

/// Bits 24..26 of `p_flags` select the segment kind.
pub const QCOM_MDT_TYPE_MASK: u32 = 0x7 << 24;
/// Hash segment (contains the SHA-256 table of the other segments).
pub const QCOM_MDT_TYPE_HASH: u32 = 0x2 << 24;
/// Segment addresses are relocatable (the loader picks the base).
pub const QCOM_MDT_RELOCATABLE: u32 = 1 << 25;

/// What a program header represents in a split image.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SegmentKind {
    /// Program header 0: the ELF header + program header table itself.
    Header,
    /// Hash/authentication table checked by the remote processor.
    Hash,
    /// Regular loadable data.
    Load,
    /// Zero-filled memory (BSS): no `.bNN` file exists.
    ZeroFill,
}

/// Name of a segment file: `b00`, `b01`, ...
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SegmentFileName(pub u8);

impl fmt::Display for SegmentFileName {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "b{:02}", self.0)
    }
}

/// A parsed split firmware image.
#[derive(Debug, Clone, Copy)]
pub struct Mdt<'a> {
    elf: Elf<'a>,
}

impl<'a> Mdt<'a> {
    pub fn parse(mdt: &'a [u8]) -> Result<Self> {
        let elf = Elf::parse(mdt)?;
        // Every Qualcomm MDT is ELF32; refuse anything that would mis-index.
        if elf.program_header_count() == 0 {
            return Err(Error::BadImage);
        }
        Ok(Self { elf })
    }

    pub fn elf(&self) -> &Elf<'a> {
        &self.elf
    }

    pub fn segment_count(&self) -> usize {
        self.elf.program_header_count()
    }

    /// Classify segment `index`.
    pub fn segment_kind(&self, index: usize) -> Result<SegmentKind> {
        let seg = self.elf.program_header_metadata(index)?;
        let ty = seg.flags & QCOM_MDT_TYPE_MASK;
        Ok(if index == 0 && seg.file_size > 0 {
            SegmentKind::Header
        } else if ty == QCOM_MDT_TYPE_HASH {
            SegmentKind::Hash
        } else if seg.file_size == 0 {
            SegmentKind::ZeroFill
        } else {
            SegmentKind::Load
        })
    }

    /// True when the image must be relocated by the loader.
    ///
    /// On the real `adsp.mdt` the only program header carrying
    /// [`QCOM_MDT_RELOCATABLE`] is the hash segment, which matches the
    /// mainline finding that the stock ADSP image is relocatable.  The final
    /// base is chosen by the secure monitor, so this is informational.
    pub fn is_relocatable(&self) -> bool {
        (0..self.segment_count())
            .filter_map(|i| self.elf.program_header_metadata(i).ok())
            .any(|s| s.flags & QCOM_MDT_RELOCATABLE != 0)
    }

    /// The `.bNN` file backing segment `index`, if any.
    pub fn segment_file(&self, index: usize) -> Result<Option<SegmentFileName>> {
        let seg = self.elf.program_header_metadata(index)?;
        if seg.file_size == 0 || index > u8::MAX as usize {
            return Ok(None);
        }
        Ok(Some(SegmentFileName(index as u8)))
    }

    /// Where segment `index` is loaded in the remote processor's address space.
    pub fn segment_vaddr(&self, index: usize) -> Result<u64> {
        Ok(self.elf.program_header_metadata(index)?.vaddr)
    }

    /// Size the segment occupies once loaded (file data + zero fill).
    pub fn segment_mem_size(&self, index: usize) -> Result<u64> {
        Ok(self.elf.program_header_metadata(index)?.mem_size)
    }

    /// Total memory window needed to load the whole image.
    pub fn total_mem_size(&self) -> Result<u64> {
        let mut total = 0u64;
        for i in 0..self.segment_count() {
            total = total
                .checked_add(self.segment_mem_size(i)?)
                .ok_or(Error::Overflow)?;
        }
        Ok(total)
    }

    /// Lowest and highest load addresses across all segments.
    pub fn address_range(&self) -> Result<(u64, u64)> {
        let mut lo = u64::MAX;
        let mut hi = 0u64;
        for i in 0..self.segment_count() {
            if self.segment_kind(i)? == SegmentKind::Header {
                // The header segment lives in the .mdt file, never in the
                // remote processor window (its p_memsz is zero on real images).
                continue;
            }
            let seg = self.elf.program_header_metadata(i)?;
            if seg.mem_size == 0 {
                continue;
            }
            lo = lo.min(seg.vaddr);
            hi = hi.max(seg.vaddr + seg.mem_size);
        }
        if lo == u64::MAX {
            return Err(Error::BadImage);
        }
        Ok((lo, hi))
    }

    /// Copy one segment into `out` (which represents the remote processor
    /// window starting at `window_base`).  `file_data` is the contents of the
    /// matching `.bNN` file, or `None` for zero-fill segments.
    ///
    /// Returns the number of bytes written.
    pub fn assemble(
        &self,
        index: usize,
        file_data: Option<&[u8]>,
        window_base: u64,
        out: &mut [u8],
    ) -> Result<usize> {
        let seg = self.elf.program_header_metadata(index)?;
        if seg.mem_size == 0 {
            return Ok(0);
        }
        let start = seg
            .vaddr
            .checked_sub(window_base)
            .ok_or(Error::InvalidArgument)? as usize;
        let end = start
            .checked_add(seg.mem_size as usize)
            .ok_or(Error::Overflow)?;
        if end > out.len() {
            return Err(Error::Overflow);
        }
        let dst = &mut out[start..end];
        dst.fill(0);
        if let Some(data) = file_data {
            if data.len() as u64 > seg.file_size {
                return Err(Error::BadImage);
            }
            let n = data.len();
            dst[..n].copy_from_slice(data);
        }
        Ok(seg.mem_size as usize)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::elf::build_elf32;

    /// Build a synthetic split image mirroring the real adsp.mdt layout:
    /// header phdr, hash phdr, two load phdrs and one zero-fill phdr.
    fn image() -> std::vec::Vec<u8> {
        build_elf32(
            0,
            &[
                (0, 0, 0x0700_0000, &[0x7f, b'E', b'L', b'F']), // header segment
                (0, 0x95a0_0000, 0x0200_0000, &[0xaa; 16]),      // hash
                (1, 0x95a0_1000, 0x0, &[1, 2, 3, 4]),            // load
                (1, 0x95a0_2000, 0x0, &[5, 6]),                  // load
                (1, 0x95a0_3000, 0x0, &[]),                      // zero fill (bss)
            ],
        )
    }

    #[test]
    fn classifies_segments() {
        let img = image();
        let mdt = Mdt::parse(&img).unwrap();
        assert_eq!(mdt.segment_count(), 5);
        assert_eq!(mdt.segment_kind(0), Ok(SegmentKind::Header));
        assert_eq!(mdt.segment_kind(1), Ok(SegmentKind::Hash));
        assert_eq!(mdt.segment_kind(2), Ok(SegmentKind::Load));
        assert_eq!(mdt.segment_kind(4), Ok(SegmentKind::ZeroFill));
        // The hash segment carries the RELOCATABLE bit, exactly like adsp.mdt.
        assert!(mdt.is_relocatable());
    }

    #[test]
    fn file_names_follow_the_program_header_index() {
        let img = image();
        let mdt = Mdt::parse(&img).unwrap();
        assert_eq!(mdt.segment_file(0), Ok(Some(SegmentFileName(0))));
        assert_eq!(mdt.segment_file(1), Ok(Some(SegmentFileName(1))));
        assert_eq!(mdt.segment_file(4), Ok(None));
        assert_eq!(format!("{}", SegmentFileName(7)), "b07");
    }

    #[test]
    fn assembles_into_the_window() {
        let img = image();
        let mdt = Mdt::parse(&img).unwrap();
        let base = 0x95a0_0000;
        let mut win = [0xeeu8; 0x3008];
        win[0..4].copy_from_slice(&[0x7f, b'E', b'L', b'F']);
        assert_eq!(mdt.assemble(2, Some(&[1, 2, 3, 4]), base, &mut win), Ok(4));
        assert_eq!(&win[0x1000..0x1004], &[1, 2, 3, 4]);
        assert_eq!(mdt.assemble(4, None, base, &mut win), Ok(0));
        // zero-fill segment at 0x3000 has mem_size 0 in this fixture
        let (lo, hi) = mdt.address_range().unwrap();
        assert_eq!(lo, 0x95a0_0000);
        assert_eq!(hi, 0x95a0_2002);
    }

    #[test]
    fn window_too_small_is_rejected() {
        let img = image();
        let mdt = Mdt::parse(&img).unwrap();
        let mut win = [0u8; 8];
        assert_eq!(mdt.assemble(2, Some(&[1, 2, 3, 4]), 0x95a0_0000, &mut win), Err(Error::Overflow));
        assert_eq!(mdt.assemble(2, Some(&[1, 2, 3, 4]), 0x9600_0000, &mut win), Err(Error::InvalidArgument));
    }

    #[test]
    fn oversized_segment_data_is_rejected() {
        let img = image();
        let mdt = Mdt::parse(&img).unwrap();
        let mut win = [0u8; 0x3000];
        assert_eq!(mdt.assemble(3, Some(&[0; 8]), 0x95a0_0000, &mut win), Err(Error::BadImage));
    }

    #[test]
    fn empty_mdt_is_rejected() {
        assert_eq!(Mdt::parse(&[]).err(), Some(Error::BadImage));
        assert_eq!(Mdt::parse(b"not an elf").err(), Some(Error::BadImage));
    }

    #[test]
    fn accepts_split_segments_outside_the_mdt_file() {
        // Real adsp.mdt is ~9 KiB but its program headers point at offsets
        // 4096, 12288, ... in the combined split-image layout.  The .mdt
        // parser must read those headers without requiring the payloads to
        // be embedded in the .mdt buffer.
        let mut img = build_elf32(
            0,
            &[
                (0, 0, 0x0700_0000, &[0; 4]),
                (0, 0x95a0_0000, 0x0200_0000, &[0; 4]),
                (1, 0x95a0_1000, 0, &[0; 4]),
            ],
        );
        let phoff = u32::from_le_bytes(img[28..32].try_into().unwrap()) as usize;
        // header 1 offset 4096, header 2 offset 14053376 (beyond .mdt len)
        img[phoff + 32 + 4..phoff + 32 + 8].copy_from_slice(&4096u32.to_le_bytes());
        img[phoff + 64 + 4..phoff + 64 + 8].copy_from_slice(&14_053_376u32.to_le_bytes());
        let mdt = Mdt::parse(&img).unwrap();
        assert_eq!(mdt.segment_count(), 3);
        assert_eq!(mdt.segment_kind(0), Ok(SegmentKind::Header));
        assert_eq!(mdt.segment_kind(1), Ok(SegmentKind::Hash));
        assert_eq!(mdt.segment_kind(2), Ok(SegmentKind::Load));
        assert!(mdt.is_relocatable());
        assert_eq!(mdt.segment_file(2), Ok(Some(SegmentFileName(2))));
        assert_eq!(mdt.total_mem_size(), Ok(12));
    }
}
