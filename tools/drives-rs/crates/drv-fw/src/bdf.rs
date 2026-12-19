//! WCN3990 board data (`bdwlan.bin`).
//!
//! The WLAN firmware image (`wlanmdsp.mbn`) is a plain ELF32 - see
//! [`crate::elf`].  The per-board calibration lives in `bdwlan.bin`, a raw
//! little-endian blob whose first word is a version tag (`0x04040001` on
//! violet's stock image).  The firmware consumes the rest opaquely, so the
//! driver treats it as a byte region plus its version tag; the parser exists
//! to validate identity and size before handing it to the chip.

use drv_core::{Error, Result};

/// Version word of violet's stock `bdwlan.bin` (first four bytes).
pub const BDWLAN_VERSION: u32 = 0x0404_0001;

/// Smallest board-data blob the firmware accepts.
pub const BDWLAN_MIN_LEN: usize = 16;

/// A validated board-data blob.
#[derive(Debug, Clone, Copy)]
pub struct BoardData<'a> {
    data: &'a [u8],
    version: u32,
}

impl<'a> BoardData<'a> {
    /// Validate that `data` looks like WCN3990 board data.
    pub fn parse(data: &'a [u8]) -> Result<Self> {
        if data.len() < BDWLAN_MIN_LEN {
            return Err(Error::BadImage);
        }
        let version = u32::from_le_bytes([data[0], data[1], data[2], data[3]]);
        // The high byte identifies the family; the low bits are a revision.
        if version >> 16 != BDWLAN_VERSION >> 16 {
            return Err(Error::BadImage);
        }
        Ok(Self { data, version })
    }

    pub fn version(&self) -> u32 {
        self.version
    }

    pub fn bytes(&self) -> &'a [u8] {
        self.data
    }

    pub fn len(&self) -> usize {
        self.data.len()
    }

    pub fn is_empty(&self) -> bool {
        self.data.is_empty()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn blob(version: u32) -> std::vec::Vec<u8> {
        let mut v = version.to_le_bytes().to_vec();
        v.resize(64, 0x5a);
        v
    }

    #[test]
    fn accepts_violet_stock_data() {
        let b = blob(BDWLAN_VERSION);
        let bd = BoardData::parse(&b).unwrap();
        assert_eq!(bd.version(), BDWLAN_VERSION);
        assert_eq!(bd.len(), 64);
        assert_eq!(bd.bytes()[4], 0x5a);
        assert!(!bd.is_empty());
    }

    #[test]
    fn accepts_newer_revision_of_the_same_family() {
        let b = blob(0x0404_0102);
        assert!(BoardData::parse(&b).is_ok());
    }

    #[test]
    fn rejects_other_families_and_short_blobs() {
        assert_eq!(BoardData::parse(&[0; 8]).err(), Some(Error::BadImage));
        assert_eq!(BoardData::parse(&blob(0x9999_0001)).err(), Some(Error::BadImage));
    }
}
