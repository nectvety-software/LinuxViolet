//! DMA buffer helpers.
//!
//! The allocator itself is a platform concern (see
//! [`crate::bus::DmaAllocator`]); this module only adds the safe slice view
//! and a small bump allocator used by tests.

use crate::bus::{DmaAllocator, DmaRegion};
use crate::Result;

impl DmaRegion {
    /// View the buffer as bytes.
    ///
    /// # Safety
    /// The caller must ensure no device is concurrently writing the region and
    /// that the region is valid for `len` bytes.
    pub unsafe fn as_slice(&self) -> &[u8] {
        // SAFETY: guaranteed by the caller.
        unsafe { core::slice::from_raw_parts(self.virt(), self.len) }
    }

    /// Mutable view of the buffer.
    ///
    /// # Safety
    /// Same rules as [`Self::as_slice`], plus exclusive access.
    pub unsafe fn as_mut_slice(&mut self) -> &mut [u8] {
        // SAFETY: guaranteed by the caller.
        unsafe { core::slice::from_raw_parts_mut(self.virt(), self.len) }
    }
}

/// Simple bump allocator over a caller-provided arena, for host tests and
/// early boot stages before the real memory manager exists.
pub struct BumpDma<'a> {
    arena: &'a mut [u8],
    phys_base: u64,
    used: usize,
}

impl<'a> BumpDma<'a> {
    pub fn new(arena: &'a mut [u8], phys_base: u64) -> Self {
        Self { arena, phys_base, used: 0 }
    }

    pub fn remaining(&self) -> usize {
        self.arena.len() - self.used
    }
}

impl DmaAllocator for BumpDma<'_> {
    fn alloc(&mut self, len: usize, align: usize) -> Result<DmaRegion> {
        let align = align.max(1);
        let start = (self.used + align - 1) & !(align - 1);
        if start + len > self.arena.len() {
            return Err(crate::Error::NoMemory);
        }
        let ptr = self.arena[start..].as_mut_ptr();
        self.used = start + len;
        // SAFETY: the region lies inside the arena and is now handed out once.
        Ok(unsafe { DmaRegion::new(self.phys_base + start as u64, ptr, len) })
    }

    fn free(&mut self, _region: DmaRegion) -> Result<()> {
        // A bump allocator cannot reclaim; documented and accepted.
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::Error;

    #[test]
    fn bump_allocates_aligned_regions() {
        let mut arena = [0u8; 64];
        let mut dma = BumpDma::new(&mut arena, 0x8000_0000);
        let a = dma.alloc(8, 4).unwrap();
        assert_eq!(a.phys, 0x8000_0000);
        assert_eq!(a.len, 8);
        let b = dma.alloc(8, 16).unwrap();
        assert_eq!(b.phys % 16, 0);
        assert_eq!(b.phys, 0x8000_0010);
        assert!(dma.alloc(128, 4).is_err());
        assert_eq!(dma.remaining(), 64 - 8 - 16);
        assert_eq!(dma.free(b), Ok(()));
    }

    #[test]
    fn slice_views_work() {
        let mut arena = [0u8; 16];
        let mut dma = BumpDma::new(&mut arena, 0);
        let mut r = dma.alloc(8, 1).unwrap();
        let bytes = unsafe { r.as_mut_slice() };
        bytes[0] = 42;
        assert_eq!(unsafe { r.as_slice() }[0], 42);
        assert_eq!(dma.alloc(9, 1).err(), Some(Error::NoMemory));
        assert_eq!(dma.alloc(8, 1).map(|r| r.len), Ok(8));
        assert_eq!(dma.alloc(1, 1).err(), Some(Error::NoMemory));
        assert_eq!(dma.alloc(0, 1).map(|r| r.is_empty()), Ok(true));
    }
}
