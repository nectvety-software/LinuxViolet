//! Volatile access to a memory-mapped register window.

use core::ptr::{read_volatile, write_volatile};

use crate::reg::Field;

/// A mapped MMIO window.
///
/// The caller guarantees that `base..base+len` is a valid, exclusively owned
/// device mapping for the lifetime of this value - typically done once by the
/// kernel's memory manager and then handed to a driver.
#[derive(Debug, Clone, Copy)]
pub struct Mmio {
    base: *mut u8,
    len: usize,
}

// The window is just an address range; sharing it across CPUs is what a
// register block is for, and every access is volatile.
unsafe impl Send for Mmio {}
unsafe impl Sync for Mmio {}

impl Mmio {
    /// # Safety
    /// `base` must point to `len` bytes of device memory that stay mapped and
    /// are not aliased by a non-volatile Rust reference for the lifetime of
    /// the returned value.
    pub unsafe fn new(base: usize, len: usize) -> Self {
        Self { base: base as *mut u8, len }
    }

    pub fn base(&self) -> usize {
        self.base as usize
    }

    pub fn len(&self) -> usize {
        self.len
    }

    pub fn is_empty(&self) -> bool {
        self.len == 0
    }

    fn check(&self, offset: u32, width: usize) {
        debug_assert!(
            (offset as usize) + width <= self.len,
            "MMIO access out of range: offset {offset:#x} width {width} len {:#x}",
            self.len
        );
    }

    fn ptr(&self, offset: u32) -> *mut u8 {
        // SAFETY: offset was bounds-checked against len.
        unsafe { self.base.add(offset as usize) }
    }

    pub fn read8(&self, offset: u32) -> u8 {
        self.check(offset, 1);
        // SAFETY: in range and volatile.
        unsafe { read_volatile(self.ptr(offset)) }
    }

    pub fn write8(&self, offset: u32, value: u8) {
        self.check(offset, 1);
        // SAFETY: in range and volatile.
        unsafe { write_volatile(self.ptr(offset), value) }
    }

    pub fn read16(&self, offset: u32) -> u16 {
        self.check(offset, 2);
        // SAFETY: in range, aligned by contract of the caller's device map.
        unsafe { read_volatile(self.ptr(offset) as *const u16) }
    }

    pub fn write16(&self, offset: u32, value: u16) {
        self.check(offset, 2);
        // SAFETY: in range.
        unsafe { write_volatile(self.ptr(offset) as *mut u16, value) }
    }

    pub fn read32(&self, offset: u32) -> u32 {
        self.check(offset, 4);
        // SAFETY: in range.
        unsafe { read_volatile(self.ptr(offset) as *const u32) }
    }

    pub fn write32(&self, offset: u32, value: u32) {
        self.check(offset, 4);
        // SAFETY: in range.
        unsafe { write_volatile(self.ptr(offset) as *mut u32, value) }
    }

    /// Read-modify-write: replace the bits of `field` with `value`.
    pub fn update32(&self, offset: u32, field: Field, value: u32) -> u32 {
        let old = self.read32(offset);
        let new = field.set(old, value);
        self.write32(offset, new);
        new
    }

    /// Set every bit of `field`.
    pub fn set32(&self, offset: u32, field: Field) -> u32 {
        let old = self.read32(offset);
        let new = field.fill(old);
        self.write32(offset, new);
        new
    }

    /// Clear every bit of `field`.
    pub fn clear32(&self, offset: u32, field: Field) -> u32 {
        let old = self.read32(offset);
        let new = field.clear(old);
        self.write32(offset, new);
        new
    }

    /// Poll until `field` reads back as `value`, returning `Timeout` if the
    /// condition never becomes true.  `spin` is called between attempts so the
    /// caller decides whether to yield, sleep or just spin.
    pub fn poll32(
        &self,
        offset: u32,
        field: Field,
        value: u32,
        mut spin: impl FnMut(),
    ) -> crate::Result<u32> {
        // Bounded so a wedged bus cannot hang the caller forever.
        for _ in 0..1_000_000u32 {
            let v = self.read32(offset);
            if field.get(v) == value {
                return Ok(v);
            }
            spin();
        }
        Err(crate::Error::Timeout)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn read_write_roundtrip() {
        let mut backing = [0u32; 4];
        let mmio = unsafe { Mmio::new(backing.as_mut_ptr() as usize, 16) };
        mmio.write32(0, 0xdead_beef);
        assert_eq!(mmio.read32(0), 0xdead_beef);
        mmio.write8(4, 0x12);
        assert_eq!(mmio.read8(4), 0x12);
        mmio.write16(8, 0x3456);
        assert_eq!(mmio.read16(8), 0x3456);
        assert_eq!(backing[0], 0xdead_beef);
    }

    #[test]
    fn update_only_touches_field() {
        let mut backing = [0xffff_ffffu32; 1];
        let mmio = unsafe { Mmio::new(backing.as_mut_ptr() as usize, 4) };
        let f = Field::new(8, 8);
        mmio.update32(0, f, 0x34);
        assert_eq!(mmio.read32(0), 0xffff_34ff);
        mmio.clear32(0, f);
        assert_eq!(mmio.read32(0), 0xffff_00ff);
        mmio.set32(0, f);
        assert_eq!(mmio.read32(0), 0xffff_ffff);
    }

    #[test]
    fn poll_succeeds_when_condition_holds() {
        let mut backing = [0x10u32; 1];
        let mmio = unsafe { Mmio::new(backing.as_mut_ptr() as usize, 4) };
        let f = Field::new(4, 4);
        assert_eq!(mmio.poll32(0, f, 1, || {}), Ok(0x10));
        assert_eq!(mmio.poll32(0, f, 2, || {}), Err(crate::Error::Timeout));
    }
}
