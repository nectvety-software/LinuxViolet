//! Android sparse image format v1 parser (`system/core/libsparse/sparse_format.h`).
//!
//! No allocation: iterator yields typed chunks with borrowed raw payloads.
//! Callers expanding to a block device must write `Fill` and `DontCare`
//! runs to their destination at the running block offset — `DontCare`
//! blocks must still advance the destination offset without writing.

#![cfg_attr(not(test), no_std)]

pub const SPARSE_MAGIC: u32 = 0xed26_ff3a;
pub const CHUNK_RAW: u16 = 0xcac1;
pub const CHUNK_FILL: u16 = 0xcac2;
pub const CHUNK_DONT_CARE: u16 = 0xcac3;
pub const CHUNK_CRC32: u16 = 0xcac4;
pub const FILE_HDR_MIN: usize = 28;
pub const CHUNK_HDR_MIN: usize = 12;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SparseError {
    TooSmall,
    BadMagic,
    UnsupportedVersion(u16, u16),
    BadHeaderSize(u16, u16),
    BadBlockSize(u32),
    TruncatedChunk,
    ChunkOverflow,
    BlockCountMismatch { expected: u32, actual: u32 },
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SparseHeader {
    pub major: u16,
    pub minor: u16,
    pub file_hdr_sz: u16,
    pub chunk_hdr_sz: u16,
    pub blk_sz: u32,
    pub total_blks: u32,
    pub total_chunks: u32,
    pub image_checksum: u32,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Chunk<'a> {
    Raw { blocks: u32, data: &'a [u8] },
    Fill { blocks: u32, value: u32 },
    DontCare { blocks: u32 },
    Crc32 { blocks: u32, checksum: u32 },
}

impl<'a> Chunk<'a> {
    pub const fn blocks(&self) -> u32 {
        match self {
            Chunk::Raw { blocks, .. }
            | Chunk::Fill { blocks, .. }
            | Chunk::DontCare { blocks }
            | Chunk::Crc32 { blocks, .. } => *blocks,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SparseImage<'a> {
    pub header: SparseHeader,
    data: &'a [u8],
}

impl<'a> SparseImage<'a> {
    pub fn parse(buf: &'a [u8]) -> Result<Self, SparseError> {
        if buf.len() < FILE_HDR_MIN {
            return Err(SparseError::TooSmall);
        }
        let magic = u32::from_le_bytes(buf[0..4].try_into().unwrap());
        if magic != SPARSE_MAGIC {
            return Err(SparseError::BadMagic);
        }
        let major = u16::from_le_bytes(buf[4..6].try_into().unwrap());
        let minor = u16::from_le_bytes(buf[6..8].try_into().unwrap());
        if major != 1 {
            return Err(SparseError::UnsupportedVersion(major, minor));
        }
        let file_hdr_sz = u16::from_le_bytes(buf[8..10].try_into().unwrap());
        let chunk_hdr_sz = u16::from_le_bytes(buf[10..12].try_into().unwrap());
        if (file_hdr_sz as usize) < FILE_HDR_MIN || (chunk_hdr_sz as usize) < CHUNK_HDR_MIN {
            return Err(SparseError::BadHeaderSize(file_hdr_sz, chunk_hdr_sz));
        }
        let blk_sz = u32::from_le_bytes(buf[12..16].try_into().unwrap());
        if blk_sz == 0 || blk_sz % 4 != 0 {
            return Err(SparseError::BadBlockSize(blk_sz));
        }
        let header = SparseHeader {
            major, minor, file_hdr_sz, chunk_hdr_sz, blk_sz,
            total_blks: u32::from_le_bytes(buf[16..20].try_into().unwrap()),
            total_chunks: u32::from_le_bytes(buf[20..24].try_into().unwrap()),
            image_checksum: u32::from_le_bytes(buf[24..28].try_into().unwrap()),
        };
        let data = &buf[file_hdr_sz as usize..];
        let img = Self { header, data };
        // Validate eagerly so callers never fail mid-flash on malformed images.
        img.validate_all()?;
        Ok(img)
    }

    fn validate_all(&self) -> Result<(), SparseError> {
        let mut iter = self.chunks();
        let mut blocks: u32 = 0;
        let mut count: u32 = 0;
        while let Some(item) = iter.next() {
            let c = item?;
            blocks = blocks.checked_add(c.blocks()).ok_or(SparseError::ChunkOverflow)?;
            count = count.checked_add(1).ok_or(SparseError::ChunkOverflow)?;
        }
        if count != self.header.total_chunks || blocks != self.header.total_blks {
            return Err(SparseError::BlockCountMismatch {
                expected: self.header.total_blks,
                actual: blocks,
            });
        }
        Ok(())
    }

    pub fn chunks(&self) -> ChunkIter<'a> {
        ChunkIter {
            data: self.data,
            chunk_hdr_sz: self.header.chunk_hdr_sz as usize,
            blk_sz: self.header.blk_sz as usize,
            remaining: self.header.total_chunks,
            error: None,
        }
    }

    pub fn output_size_bytes(&self) -> u64 {
        self.header.total_blks as u64 * self.header.blk_sz as u64
    }

    /// Expand into `out` (must be >= `output_size_bytes()`). `DontCare` regions
    /// are left untouched; caller that needs deterministic zeroes should zero
    /// the buffer first or handle `DontCare` via `chunks()`.
    pub fn expand_into(&self, out: &mut [u8]) -> Result<usize, SparseError> {
        let need = self.output_size_bytes() as usize;
        if out.len() < need {
            return Err(SparseError::TooSmall);
        }
        let mut pos = 0usize;
        for item in self.chunks() {
            let c = item?;
            match c {
                Chunk::Raw { blocks, data } => {
                    let bytes = blocks as usize * self.header.blk_sz as usize;
                    if data.len() != bytes || pos + bytes > need {
                        return Err(SparseError::TruncatedChunk);
                    }
                    out[pos..pos + bytes].copy_from_slice(data);
                    pos += bytes;
                }
                Chunk::Fill { blocks, value } => {
                    let bytes = blocks as usize * self.header.blk_sz as usize;
                    let pat = value.to_le_bytes();
                    for b in out[pos..pos + bytes].chunks_exact_mut(4) {
                        b.copy_from_slice(&pat);
                    }
                    pos += bytes;
                }
                Chunk::DontCare { blocks } => {
                    pos += blocks as usize * self.header.blk_sz as usize;
                }
                Chunk::Crc32 { blocks, .. } => {
                    // CRC32 chunk carries no payload bytes.
                    let _ = blocks;
                }
            }
        }
        Ok(pos)
    }
}

pub struct ChunkIter<'a> {
    data: &'a [u8],
    chunk_hdr_sz: usize,
    blk_sz: usize,
    remaining: u32,
    error: Option<SparseError>,
}

impl<'a> Iterator for ChunkIter<'a> {
    type Item = Result<Chunk<'a>, SparseError>;

    fn next(&mut self) -> Option<Self::Item> {
        if self.remaining == 0 || self.error.is_some() {
            return None;
        }
        self.remaining -= 1;
        if self.data.len() < self.chunk_hdr_sz || self.chunk_hdr_sz < CHUNK_HDR_MIN {
            self.error = Some(SparseError::TruncatedChunk);
            return Some(Err(SparseError::TruncatedChunk));
        }
        let ctype = u16::from_le_bytes(self.data[0..2].try_into().unwrap());
        let blocks = u32::from_le_bytes(self.data[4..8].try_into().unwrap());
        let total_sz = u32::from_le_bytes(self.data[8..12].try_into().unwrap()) as usize;
        let payload_len = match total_sz.checked_sub(self.chunk_hdr_sz) {
            Some(p) => p,
            None => {
                self.error = Some(SparseError::TruncatedChunk);
                return Some(Err(SparseError::TruncatedChunk));
            }
        };
        if self.data.len() < self.chunk_hdr_sz + payload_len {
            self.error = Some(SparseError::TruncatedChunk);
            return Some(Err(SparseError::TruncatedChunk));
        }
        let payload = &self.data[self.chunk_hdr_sz..self.chunk_hdr_sz + payload_len];
        self.data = &self.data[self.chunk_hdr_sz + payload_len..];

        let res = match ctype {
            CHUNK_RAW => {
                let want = match (blocks as usize).checked_mul(self.blk_sz) {
                    Some(w) => w,
                    None => {
                        self.error = Some(SparseError::ChunkOverflow);
                        return Some(Err(SparseError::ChunkOverflow));
                    }
                };
                if payload.len() != want {
                    Err(SparseError::TruncatedChunk)
                } else {
                    Ok(Chunk::Raw { blocks, data: payload })
                }
            }
            CHUNK_FILL => {
                if payload.len() != 4 {
                    Err(SparseError::TruncatedChunk)
                } else {
                    Ok(Chunk::Fill { blocks, value: u32::from_le_bytes(payload[..4].try_into().unwrap()) })
                }
            }
            CHUNK_DONT_CARE => {
                if payload_len != 0 { Err(SparseError::TruncatedChunk) } else { Ok(Chunk::DontCare { blocks }) }
            }
            CHUNK_CRC32 => {
                if payload.len() != 4 { Err(SparseError::TruncatedChunk) } else {
                    Ok(Chunk::Crc32 { blocks, checksum: u32::from_le_bytes(payload[..4].try_into().unwrap()) })
                }
            }
            _ => Err(SparseError::BadHeaderSize(ctype, self.chunk_hdr_sz as u16)),
        };
        if let Err(e) = res {
            self.error = Some(e);
            return Some(Err(e));
        }
        Some(res)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn build_sparse() -> Vec<u8> {
        let mut out = Vec::new();
        out.extend_from_slice(&SPARSE_MAGIC.to_le_bytes());
        out.extend_from_slice(&1u16.to_le_bytes());
        out.extend_from_slice(&0u16.to_le_bytes());
        out.extend_from_slice(&28u16.to_le_bytes());
        out.extend_from_slice(&12u16.to_le_bytes());
        out.extend_from_slice(&4096u32.to_le_bytes());
        out.extend_from_slice(&5u32.to_le_bytes()); // total_blks = 1 + 2 + 2
        out.extend_from_slice(&4u32.to_le_bytes()); // total_chunks (incl crc)
        out.extend_from_slice(&0u32.to_le_bytes());
        let raw = [0x5au8; 4096];
        out.extend_from_slice(&CHUNK_RAW.to_le_bytes());
        out.extend_from_slice(&0u16.to_le_bytes());
        out.extend_from_slice(&1u32.to_le_bytes());
        out.extend_from_slice(&(12 + 4096u32).to_le_bytes());
        out.extend_from_slice(&raw);
        out.extend_from_slice(&CHUNK_FILL.to_le_bytes());
        out.extend_from_slice(&0u16.to_le_bytes());
        out.extend_from_slice(&2u32.to_le_bytes());
        out.extend_from_slice(&(12 + 4u32).to_le_bytes());
        out.extend_from_slice(&0xaabbccddu32.to_le_bytes());
        out.extend_from_slice(&CHUNK_DONT_CARE.to_le_bytes());
        out.extend_from_slice(&0u16.to_le_bytes());
        out.extend_from_slice(&2u32.to_le_bytes());
        out.extend_from_slice(&12u32.to_le_bytes());
        out.extend_from_slice(&CHUNK_CRC32.to_le_bytes());
        out.extend_from_slice(&0u16.to_le_bytes());
        out.extend_from_slice(&0u32.to_le_bytes()); // CRC32 chunk carries no blocks
        out.extend_from_slice(&16u32.to_le_bytes());
        out.extend_from_slice(&0x12345678u32.to_le_bytes());
        out
    }

    #[test]
    fn parses_and_expands_sparse_v1() {
        let s = build_sparse();
        let img = SparseImage::parse(&s).unwrap();
        assert_eq!(img.header.total_blks, 5);
        assert_eq!(img.output_size_bytes(), 5 * 4096);
        assert_eq!(img.chunks().count(), 4);
        let mut out = vec![0u8; 5 * 4096];
        assert_eq!(img.expand_into(&mut out).unwrap(), 5 * 4096);
        assert!(out[..4096].iter().all(|&b| b == 0x5a));
        assert!(out[4096..3 * 4096].chunks_exact(4).all(|b| b == [0xdd, 0xcc, 0xbb, 0xaa]));
        assert!(out[3 * 4096..].iter().all(|&b| b == 0));
    }

    #[test]
    fn rejects_bad_magic_truncation_and_mismatch() {
        let mut s = build_sparse();
        assert_eq!(SparseImage::parse(&s[..20]), Err(SparseError::TooSmall));
        s[0] = 0;
        assert_eq!(SparseImage::parse(&s), Err(SparseError::BadMagic));
        let mut s2 = build_sparse();
        // Claim one extra block in header.
        s2[16] = 6;
        assert_eq!(SparseImage::parse(&s2).unwrap_err(), SparseError::BlockCountMismatch { expected: 6, actual: 5 });
        let s3 = build_sparse();
        assert!(SparseImage::parse(&s3[..s3.len() - 10]).is_err());
    }
}
