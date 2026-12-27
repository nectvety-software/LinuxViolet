//! Fixed-capacity USB trace ring for QEAF bare-metal USB debugging.
//!
//! Pure `no_std` data structure (host-unit-tested). Each record is four `u32`
//! words `(tag, a, b, c)` = 16 bytes. Records are kept in a circular buffer and
//! serialized in chronological order into the eMMC log dump so the PC script
//! can replay USB events offline without any screen photos.

pub const TRACE_CAP: usize = 2048;
pub const REC_BYTES: usize = 16;

pub const T_STAGE: u32 = 1; // a = stage code, b = extra 1, c = extra 2
pub const T_EV: u32 = 2; // a = raw event word, b = ring slot index, c = ep0 state (0=Setup,1=Data,2=Status)
pub const T_SETUP: u32 = 3; // a = setup bytes 0..3 LE, b = setup bytes 4..7 LE, c = action code
pub const T_CMD: u32 = 4; // a = ep, b = command (no CMDACT), c = DEPCMD register after completion
pub const T_EPCFG: u32 = 5; // a = ep, b = param0, c = param1
pub const T_STATE: u32 = 6; // a = old state (0/1/2), b = new state, c = extra
pub const T_TRB: u32 = 7; // a = ep, b = TRB size word written, c = TRB ctrl word written
pub const T_TRBDONE: u32 = 8; // a = ep, b = TRB size word after hw completion, c = ep0 state at completion
pub const T_POLL: u32 = 9; // a = DSTS, b = GEVNTCOUNT, c = DCTL (periodic snapshot)

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct TraceRec {
    pub tag: u32,
    pub a: u32,
    pub b: u32,
    pub c: u32,
}

pub struct UsbTrace {
    entries: [TraceRec; TRACE_CAP],
    next: usize,
    total: u32,
}

impl UsbTrace {
    pub const fn new() -> Self {
        Self {
            entries: [TraceRec { tag: 0, a: 0, b: 0, c: 0 }; TRACE_CAP],
            next: 0,
            total: 0,
        }
    }

    pub fn oldest_index(&self) -> u32 {
        if (self.total as usize) >= TRACE_CAP { self.next as u32 } else { 0 }
    }

    pub fn push(&mut self, tag: u32, a: u32, b: u32, c: u32) {
        let slot = self.next;
        self.entries[slot] = TraceRec { tag, a, b, c };
        self.next = (self.next + 1) % TRACE_CAP;
        self.total = self.total.wrapping_add(1);
        #[cfg(target_os = "none")]
        mirror_record_to_pstore(self.next, self.total, self.oldest_index(), slot, tag, a, b, c);
    }

    /// Total records ever pushed (may exceed TRACE_CAP when wrapped).
    pub fn total(&self) -> u32 {
        self.total
    }

    /// Number of valid records currently retained (<= TRACE_CAP).
    pub fn retained(&self) -> usize {
        (self.total as usize).min(TRACE_CAP)
    }

    /// Serialize retained records in chronological order into `out`.
    /// Returns number of bytes written.
    pub fn write_le_bytes(&self, out: &mut [u8]) -> usize {
        let n = self.retained();
        if out.len() < n * REC_BYTES {
            return 0;
        }
        let start = if (self.total as usize) >= TRACE_CAP { self.next } else { 0 };
        for i in 0..n {
            let r = self.entries[(start + i) % TRACE_CAP];
            let o = i * REC_BYTES;
            out[o..o + 4].copy_from_slice(&r.tag.to_le_bytes());
            out[o + 4..o + 8].copy_from_slice(&r.a.to_le_bytes());
            out[o + 8..o + 12].copy_from_slice(&r.b.to_le_bytes());
            out[o + 12..o + 16].copy_from_slice(&r.c.to_le_bytes());
        }
        n * REC_BYTES
    }
}

impl Default for UsbTrace {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(target_os = "none")]
use core::sync::atomic::{AtomicUsize, Ordering};

#[cfg(target_os = "none")]
static LIVE_PSTORE_BASE: AtomicUsize = AtomicUsize::new(0);

/// Enable write-through mirroring of every trace record into the persistent
/// `QEAFLOGD` ramoops console zone so a hard CPU/MMIO hang (rescued by watchdog)
/// never loses trace records pushed after the last periodic snapshot.
#[cfg(target_os = "none")]
pub fn set_live_pstore_base(rbase: usize) {
    if rbase == 0 {
        return;
    }
    use crate::usb_log_dump as uld;
    unsafe {
        let base = rbase + uld::PSTORE_HDR_BYTES;
        // persistent_ram header: sig, start=0, size=DUMP_SIZE (sig written last).
        core::ptr::write_volatile(rbase as *mut u32, 0);
        core::ptr::write_volatile((rbase + 4) as *mut u32, 0);
        core::ptr::write_volatile((rbase + 8) as *mut u32, uld::DUMP_SIZE as u32);
        for i in 0..8 {
            core::ptr::write_volatile((base + i) as *mut u8, uld::MAGIC[i]);
        }
        core::ptr::write_volatile((base + 8) as *mut u32, uld::VERSION);
        // Zero meta region (64 u32 at META_OFF) before computing initial CRC.
        for i in 0..uld::META_WORDS {
            core::ptr::write_volatile((base + uld::META_OFF + i * 4) as *mut u32, 0);
        }
        core::ptr::write_volatile((base + uld::META_OFF + uld::META_TRACE_OLDEST * 4) as *mut u32, 0);
        let crc = read_live_meta_crc32(base);
        core::ptr::write_volatile((base + 12) as *mut u32, crc);
        crate::arch::clean_dcache_range(rbase, rbase + uld::PSTORE_HDR_BYTES + uld::META_OFF + uld::META_WORDS * 4);
        // Write persistent_ram sig LAST so Linux only sees a complete header.
        core::ptr::write_volatile(rbase as *mut u32, uld::PSTORE_RAM_SIG);
        crate::arch::clean_dcache_range(rbase, rbase + 64);
        LIVE_PSTORE_BASE.store(rbase, Ordering::SeqCst);
    }
}

#[cfg(target_os = "none")]
unsafe fn read_live_meta_crc32(buf_base: usize) -> u32 {
    use crate::usb_log_dump as uld;
    let mut words = [0u32; uld::META_WORDS];
    for i in 0..uld::META_WORDS {
        words[i] = core::ptr::read_volatile((buf_base + uld::META_OFF + i * 4) as *const u32);
    }
    uld::crc32_words(&words)
}

#[cfg(target_os = "none")]
fn mirror_record_to_pstore(next: usize, total: u32, oldest: u32, slot: usize, tag: u32, a: u32, b: u32, c: u32) {
    use crate::usb_log_dump as uld;
    let rbase = LIVE_PSTORE_BASE.load(Ordering::Relaxed);
    if rbase == 0 {
        return;
    }
    unsafe {
        let base = rbase + uld::PSTORE_HDR_BYTES;
        let rec_addr = (base + uld::TRACE_OFF + slot * 16) as *mut u32;
        // Write payload dwords, clean the single cache line to DDR immediately.
        core::ptr::write_volatile(rec_addr, tag);
        core::ptr::write_volatile(rec_addr.add(1), a);
        core::ptr::write_volatile(rec_addr.add(2), b);
        core::ptr::write_volatile(rec_addr.add(3), c);
        let rec_line = (base + uld::TRACE_OFF + slot * 16) & !63;
        crate::arch::clean_dcache_range(rec_line, rec_line + 64);

        let m = base + uld::META_OFF;
        core::ptr::write_volatile((m + 40 * 4) as *mut u32, (total as usize).min(TRACE_CAP) as u32 * 16);
        core::ptr::write_volatile((m + 41 * 4) as *mut u32, total);
        core::ptr::write_volatile((m + uld::META_TRACE_OLDEST * 4) as *mut u32, oldest);
        let _ = next;
        let crc = read_live_meta_crc32(base);
        core::ptr::write_volatile((base + 12) as *mut u32, crc);
        crate::arch::clean_dcache_range(base, base + uld::META_OFF + uld::META_WORDS * 4);
    }
}

/// Synchronous single-line breadcrumb recording the exact MMIO sub-step about to
/// execute. Cheap (~1 cache line clean), so safe to call right before MMIO ops.
pub fn live_breadcrumb(code: u32, a: u32, b: u32) {
    #[cfg(target_os = "none")]
    {
        use crate::usb_log_dump as uld;
        let rbase = LIVE_PSTORE_BASE.load(Ordering::Relaxed);
        if rbase == 0 {
            return;
        }
        let addr = rbase + uld::PSTORE_HDR_BYTES + uld::LIVE_BREADCRUMB_OFF;
        unsafe {
            core::ptr::write_volatile(addr as *mut u32, u32::from_le_bytes(*b"LIVE"));
            core::ptr::write_volatile((addr + 4) as *mut u32, code);
            let prev_seq = core::ptr::read_volatile((addr + 8) as *const u32);
            core::ptr::write_volatile((addr + 8) as *mut u32, prev_seq.wrapping_add(1));
            core::ptr::write_volatile((addr + 12) as *mut u32, a);
            core::ptr::write_volatile((addr + 16) as *mut u32, b);
            core::ptr::write_volatile((addr + 20) as *mut u32, crate::arch::arch_counter() as u32);
            crate::arch::clean_dcache_range(addr, addr + 32);
        }
    }
    #[cfg(not(target_os = "none"))]
    let _ = (code, a, b);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn chronological_order_when_not_wrapped() {
        let mut t = UsbTrace::new();
        t.push(T_STAGE, 1, 0x11, 0);
        t.push(T_SETUP, 0x0006_0580, 0x0040_0012, 1);
        let mut buf = [0u8; 64];
        assert_eq!(t.write_le_bytes(&mut buf), 2 * REC_BYTES);
        assert_eq!(u32::from_le_bytes(buf[0..4].try_into().unwrap()), T_STAGE);
        assert_eq!(u32::from_le_bytes(buf[16..20].try_into().unwrap()), T_SETUP);
        assert_eq!(u32::from_le_bytes(buf[20..24].try_into().unwrap()), 0x0006_0580);
    }

    #[test]
    fn circular_wrap_keeps_latest_in_order() {
        let mut t = UsbTrace::new();
        for i in 0..(TRACE_CAP as u32 + 7) {
            t.push(T_POLL, i, 0, 0);
        }
        assert_eq!(t.total(), TRACE_CAP as u32 + 7);
        assert_eq!(t.retained(), TRACE_CAP);
        let mut buf = [0u8; TRACE_CAP * REC_BYTES];
        assert_eq!(t.write_le_bytes(&mut buf), TRACE_CAP * REC_BYTES);
        assert_eq!(u32::from_le_bytes(buf[4..8].try_into().unwrap()), 7);
        let last = (TRACE_CAP - 1) * REC_BYTES;
        assert_eq!(
            u32::from_le_bytes(buf[last + 4..last + 8].try_into().unwrap()),
            TRACE_CAP as u32 + 6
        );
    }
}
