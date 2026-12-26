//! `newc` (SVR4 ASCII) cpio reader for `no_std` QEAF bootloaders and kernels.
//!
//! Header is 110 bytes; ASCII hex fields:
//! `filesize` at `[54..62]`, `mode` at `[14..22]`, `namesize` (including NUL)
//! at `[94..102]`. Both name and file data are padded to a 4-byte boundary.

#![cfg_attr(not(test), no_std)]

pub const HEADER_SIZE: usize = 110;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CpioError {
    TruncatedHeader,
    BadMagic,
    BadHexField,
    InvalidName,
    TruncatedData,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct CpioEntry<'a> {
    pub name: &'a str,
    pub mode: u32,
    pub data: &'a [u8],
}

impl<'a> CpioEntry<'a> {
    pub const fn is_regular_file(&self) -> bool {
        (self.mode & 0o170000) == 0o100000 || (self.mode & 0o170000) == 0
    }

    /// Path normalized by removing leading `/` and `./`.
    pub fn normalized_name(&self) -> &'a str {
        let mut n = self.name;
        while let Some(rest) = n.strip_prefix("./") {
            n = rest;
        }
        n.strip_prefix('/').unwrap_or(n)
    }
}

pub struct CpioIter<'a> {
    archive: &'a [u8],
    offset: usize,
    finished: bool,
}

impl<'a> CpioIter<'a> {
    pub const fn new(archive: &'a [u8]) -> Self {
        Self { archive, offset: 0, finished: false }
    }
}

fn hex_field(b: &[u8]) -> Result<usize, CpioError> {
    let mut v: usize = 0;
    for &c in b {
        let d = match c {
            b'0'..=b'9' => (c - b'0') as usize,
            b'a'..=b'f' => (c - b'a' + 10) as usize,
            b'A'..=b'F' => (c - b'A' + 10) as usize,
            _ => return Err(CpioError::BadHexField),
        };
        v = v.checked_mul(16).and_then(|x| x.checked_add(d)).ok_or(CpioError::BadHexField)?;
    }
    Ok(v)
}

#[inline]
const fn align4(n: usize) -> usize {
    (n + 3) & !3
}

impl<'a> Iterator for CpioIter<'a> {
    type Item = Result<CpioEntry<'a>, CpioError>;

    fn next(&mut self) -> Option<Self::Item> {
        if self.finished {
            return None;
        }
        let pos = self.offset;
        if pos >= self.archive.len() {
            self.finished = true;
            return None; // tolerate archives without TRAILER!!! at end of buffer
        }
        let end = match pos.checked_add(HEADER_SIZE) {
            Some(e) if e <= self.archive.len() => e,
            _ => {
                self.finished = true;
                return Some(Err(CpioError::TruncatedHeader));
            }
        };
        let hdr = &self.archive[pos..end];
        if &hdr[0..6] != b"070701" && &hdr[0..6] != b"070702" {
            self.finished = true;
            return Some(Err(CpioError::BadMagic));
        }
        let mode = match hex_field(&hdr[14..22]) {
            Ok(m) => m as u32,
            Err(e) => { self.finished = true; return Some(Err(e)); }
        };
        let filesize = match hex_field(&hdr[54..62]) {
            Ok(s) => s,
            Err(e) => { self.finished = true; return Some(Err(e)); }
        };
        let namesize = match hex_field(&hdr[94..102]) {
            Ok(s) => s,
            Err(e) => { self.finished = true; return Some(Err(e)); }
        };
        if namesize == 0 {
            self.finished = true;
            return Some(Err(CpioError::InvalidName));
        }
        let name_start = end;
        let name_end = match name_start.checked_add(namesize) {
            Some(e) if e <= self.archive.len() => e,
            _ => { self.finished = true; return Some(Err(CpioError::InvalidName)); }
        };
        let name_bytes = &self.archive[name_start..name_end - 1];
        let name = match core::str::from_utf8(name_bytes) {
            Ok(n) => n,
            Err(_) => { self.finished = true; return Some(Err(CpioError::InvalidName)); }
        };
        let data_start = align4(name_end);
        let data_end = match data_start.checked_add(filesize) {
            Some(e) if e <= self.archive.len() => e,
            _ => { self.finished = true; return Some(Err(CpioError::TruncatedData)); }
        };
        self.offset = align4(data_end);
        if self.offset > self.archive.len() {
            // Allow final entry whose trailing pad reaches exactly past EOF.
            self.offset = data_end;
        }
        if name == "TRAILER!!!" {
            self.finished = true;
            return None;
        }
        Some(Ok(CpioEntry { name, mode, data: &self.archive[data_start..data_end] }))
    }
}

pub fn find_file<'a>(archive: &'a [u8], name: &str) -> Result<Option<CpioEntry<'a>>, CpioError> {
    for entry in CpioIter::new(archive) {
        let e = entry?;
        if e.normalized_name() == name {
            return Ok(Some(e));
        }
    }
    Ok(None)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn hex8(mut n: usize) -> [u8; 8] {
        let mut s = [b'0'; 8];
        let chars = b"0123456789ABCDEF";
        for i in (0..8).rev() {
            s[i] = chars[n & 15];
            n = n >> 4;
        }
        s
    }

    fn build(files: &[(&str, &[u8])]) -> Vec<u8> {
        let mut out = Vec::new();
        // Keep alignment relative to archive start (which is 4-byte aligned).
        for (name, data) in files {
            push_entry_aligned(&mut out, name, 0o100644, data);
        }
        push_entry_aligned(&mut out, "TRAILER!!!", 0, &[]);
        out
    }

    fn push_entry_aligned(out: &mut Vec<u8>, name: &str, mode: u32, data: &[u8]) {
        let start = out.len();
        out.extend_from_slice(b"070701");
        out.extend_from_slice(b"00000001"); // ino
        out.extend_from_slice(b"00000000"); // uid
        out.extend_from_slice(b"00000000"); // gid
        out.extend_from_slice(b"00000001"); // nlink
        out.extend_from_slice(&hex8(mode as usize));
        out.extend_from_slice(b"00000000"); // mtime
        out.extend_from_slice(&hex8(data.len()));
        out.extend_from_slice(b"00000000"); // devmajor
        out.extend_from_slice(b"00000000"); // devminor
        out.extend_from_slice(b"00000000"); // rdevmajor
        out.extend_from_slice(b"00000000"); // rdevminor
        out.extend_from_slice(&hex8(name.len() + 1));
        out.extend_from_slice(b"00000000"); // check
        assert_eq!(out.len() - start, 110);
        out.extend_from_slice(name.as_bytes());
        out.push(0);
        while out.len() % 4 != 0 { out.push(0); }
        out.extend_from_slice(data);
        while out.len() % 4 != 0 { out.push(0); }
    }

    #[test]
    fn parses_multiple_files_and_alignment() {
        let a = build(&[
            ("kernel.bin", b"0123456789ABC"), // 13 bytes
            ("./qeaf/dtb.bin", &[0xAA, 0xBB]),
            ("/bootargs.txt", b"x"),
        ]);
        let entries: Vec<_> = CpioIter::new(&a).map(|r| r.unwrap()).collect();
        assert_eq!(entries.len(), 3);
        assert_eq!(entries[0].data.len(), 13);
        assert_eq!(entries[0].normalized_name(), "kernel.bin");
        assert_eq!(entries[1].normalized_name(), "qeaf/dtb.bin");
        assert_eq!(find_file(&a, "bootargs.txt").unwrap().unwrap().data, b"x");
        assert_eq!(find_file(&a, "missing").unwrap(), None);
    }

    #[test]
    fn rejects_malformed_archives() {
        let mut a = build(&[("a", b"hello")]);
        assert_eq!(find_file(&a[..50], "a").unwrap_err(), CpioError::TruncatedHeader);
        assert_eq!(find_file(&a[..116], "a").unwrap_err(), CpioError::TruncatedData);
        a[0] = b'X';
        assert_eq!(find_file(&a, "a").unwrap_err(), CpioError::BadMagic);
        let mut b = build(&[("a", b"hello")]);
        b[55] = b'Z';
        assert_eq!(find_file(&b, "a").unwrap_err(), CpioError::BadHexField);
    }
}
