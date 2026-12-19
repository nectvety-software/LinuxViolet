//! WCN3990 copy-engine ring management.
//!
//! Wi-Fi traffic between the AP and the WCN3990 goes through 12 copy engines
//! (CE0..CE11, GIC SPI 414..425).  Each engine has a descriptor ring shared
//! between host and firmware:
//!
//! ```text
//! entry (8 bytes): buffer address (4) | length (2) | flags (2)
//! ```
//!
//! The driver owns the producer (source) index for TX rings and the consumer
//! (destination) index for RX rings; the firmware owns the opposite end.  The
//! hardware index registers are free-running counters, so all ring
//! arithmetic is done modulo the ring size.

/// One CE ring descriptor, exactly as the hardware reads it.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct RingEntry {
    pub buffer_addr: u32,
    pub length: u16,
    pub flags: u16,
}

/// Descriptor flags.
pub mod flags {
    /// The descriptor has valid data.
    pub const VALID: u16 = 1 << 0;
    /// The buffer is written by the device (RX).
    pub const WRITE: u16 = 1 << 1;
    /// The buffer is read by the device (TX).
    pub const READ: u16 = 1 << 2;
    /// End of the ring.
    pub const END: u16 = 1 << 3;
}

impl RingEntry {
    pub const fn new(buffer_addr: u32, length: u16, flags: u16) -> Self {
        Self { buffer_addr, length, flags }
    }

    /// Serialise into the two 32-bit words the ring uses.
    pub const fn to_words(self) -> [u32; 2] {
        [self.buffer_addr, (self.length as u32) | ((self.flags as u32) << 16)]
    }

    pub const fn from_words(words: [u32; 2]) -> Self {
        Self {
            buffer_addr: words[0],
            length: (words[1] & 0xffff) as u16,
            flags: (words[1] >> 16) as u16,
        }
    }
}

/// Ring size must be a power of two, as the hardware masks the index.
pub const RING_SIZE: u32 = 32;

/// Number of entries currently filled (producer ahead of consumer).
pub const fn entries_used(producer: u32, consumer: u32) -> u32 {
    producer.wrapping_sub(consumer) & (RING_SIZE - 1)
}

/// Number of free entries.
pub const fn entries_free(producer: u32, consumer: u32) -> u32 {
    RING_SIZE - 1 - entries_used(producer, consumer)
}

/// Advance an index by one, wrapping at the ring size.
pub const fn next_index(index: u32) -> u32 {
    (index + 1) & (RING_SIZE - 1)
}

/// Ring slot for a free-running index.
pub const fn slot(index: u32) -> usize {
    (index & (RING_SIZE - 1)) as usize
}

/// True when the ring descriptor is ready for the owner to process.
pub const fn entry_ready(entry: RingEntry, owner_is_device: bool) -> bool {
    if entry.flags & flags::VALID == 0 {
        return false;
    }
    if owner_is_device {
        entry.flags & flags::WRITE != 0
    } else {
        entry.flags & flags::READ != 0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn entry_roundtrip() {
        let e = RingEntry::new(0x9330_0000, 1500, flags::VALID | flags::WRITE);
        let [w0, w1] = e.to_words();
        assert_eq!(w0, 0x9330_0000);
        assert_eq!(w1, 1500 | ((flags::VALID | flags::WRITE) as u32) << 16);
        assert_eq!(RingEntry::from_words([w0, w1]), e);
    }

    #[test]
    fn ring_full_and_empty() {
        assert_eq!(entries_used(0, 0), 0);
        assert_eq!(entries_free(0, 0), RING_SIZE - 1);
        // one entry can never tell full from empty, so we stop one short
        let mut p = 0;
        for _ in 0..RING_SIZE - 1 {
            p = next_index(p);
        }
        assert_eq!(entries_used(p, 0), RING_SIZE - 1);
        assert_eq!(entries_free(p, 0), 0);
        // consumer catches up
        assert_eq!(entries_used(p, p), 0);
        assert_eq!(entries_free(p, p), RING_SIZE - 1);
    }

    #[test]
    fn index_wraps() {
        let mut i = 0;
        for _ in 0..RING_SIZE * 3 + 5 {
            i = next_index(i);
        }
        assert_eq!(i, 5);
        assert_eq!(slot(5), 5);
        assert_eq!(slot(RING_SIZE + 5), 5);
    }

    #[test]
    fn readiness_depends_on_owner() {
        let empty = RingEntry::default();
        assert!(!entry_ready(empty, true));
        let rx = RingEntry::new(0x1000, 64, flags::VALID | flags::WRITE);
        assert!(entry_ready(rx, true));
        assert!(!entry_ready(rx, false));
        let tx = RingEntry::new(0x2000, 64, flags::VALID | flags::READ);
        assert!(!entry_ready(tx, true));
        assert!(entry_ready(tx, false));
    }
}
