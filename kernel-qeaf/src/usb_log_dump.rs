//! Layout and commit protocol for the QEAF eMMC USB debug dump.
//!
//! QEAF writes this buffer into unused space of the `boot` (`p76`) partition
//! at byte offset 32 MiB (LBA `boot.first_lba + 65536`), never overwriting the
//! ~27.4 MiB boot image itself. Recovery then reads the exact same bytes over
//! SSH via `pread()` on `/dev/mmcblk0p76`.
//!
//! Sector 0 (`0..512`) is the commit header and is written LAST, after the
//! body blocks have been written and read-back verified:
//!   `[0..8]`   magic `QEAFLOGD`
//!   `[8..12]`  format version u32 (`1`)
//!   `[12..16]` CRC32-IEEE of the 64-word `meta` array (`buf[META_OFF..0x200]`)
//!   `0x100..0x200` `meta[64]` u32 words (indices below)
//! Body (`0x200..DUMP_SIZE`) is written in `write_blocks` call 1.
//!
//! `meta` indices:
//!   0 version, 1 elapsed_ms, 2 usb_flags, 3 gsnpsid, 4 ghwparams0, 5 probe_dsts,
//!   6 emmc_attach_rc (0 ok, 0xff skipped, else 1+block_err_code), 7 gpt_ok,
//!   8..9 boot_first_lba u64, 10..11 misc_first_lba u64,
//!   12..24 GadgetStats (12 u32), 24..40 16 DWC3 registers, 40 trace_bytes,
//!   41 trace_total, 42 ringlog_head, 43 body_write_rc (0 ok, else 1+code),
//!   44 gadget_init_ok, 45 window_poll_iters,
//!   46 pmic_status (bit31 attempted, bit30 ok, bits15:0 apid), 47 pmic_err_code,
//!   48 packed spare/ctl (orig/post), 49 packed ctl2/subtype/rev2, 50 transport tag.
//! When `usblog` runs without eMMC attach, `emmc_attach_rc` is `0xff` (skipped).
//!
//! RAM transport: the dump is also written into the ramoops console persistent_ram
//! zone at `ramoops_base` (header `sig=0x43474244`, `start=0`, `size=DUMP_SIZE`) so
//! recovery's pstore exposes it directly as `console-ramoops-0` over SSH.

use crate::block::Error as BlockError;
use crate::usb_gadget::GadgetStats;
use crate::usb_trace::UsbTrace;

pub const MAGIC: &[u8; 8] = b"QEAFLOGD";
pub const VERSION: u32 = 1;
pub const BLOCK_BYTES: usize = 512;
pub const META_OFF: usize = 0x100;
pub const META_WORDS: usize = 64;
pub const TRACE_OFF: usize = 0x1000;
pub const RING_OFF: usize = 0x9000;
pub const RING_MAX_BYTES: usize = 64 * 1024;
pub const DUMP_SIZE: usize = RING_OFF + RING_MAX_BYTES; // 0x19000 = 200 sectors

pub const BODY_WRITE_PENDING: u32 = 0xff;
/// Unused padding between header and `META_OFF` used for the last-executed
/// MMIO micro-breadcrumb (survives hard CPU stalls via watchdog reset).
pub const LIVE_BREADCRUMB_OFF: usize = 0x40;
/// Meta index holding the oldest chronological record's physical slot index
/// when the live mirror ring has wrapped (`meta[51]` was previously unused).
pub const META_TRACE_OLDEST: usize = 51;

pub fn crc32_words(words: &[u32]) -> u32 {
    let mut crc: u32 = 0xffff_ffff;
    for &w in words {
        for byte in w.to_le_bytes() {
            crc ^= byte as u32;
            for _ in 0..8 {
                let mask = (crc & 1).wrapping_neg();
                crc = (crc >> 1) ^ (0xedb8_8320 & mask);
            }
        }
    }
    crc ^ 0xffff_ffff
}

/// Linux `PERSISTENT_RAM_SIG` (`0x43474244`, "DBGC") XOR ramoops sig argument (0 for console/pmsg).
pub const PSTORE_RAM_SIG: u32 = 0x4347_4244;
/// `sizeof(struct persistent_ram_buffer)` = `sig` (4) + `start` (4) + `size` (4).
pub const PSTORE_HDR_BYTES: usize = 12;

/// Write `dump` into a Linux ramoops `console` persistent_ram zone with a valid
/// header (`sig = 0x43474244`, `start = 0`, `size = dump.len()`), header `sig`
/// written LAST. On the next boot the kernel's ramoops driver validates the
/// header, saves `old_log` (`dump` bytes verbatim) and exposes it via pstore as
/// `/sys/fs/pstore/console-ramoops-0` — no eMMC writes needed.
pub fn write_persistent_ram_console(write: &mut impl FnMut(usize, u8), dump: &[u8]) -> usize {
    for (i, &b) in dump.iter().enumerate() {
        write(PSTORE_HDR_BYTES + i, b);
    }
    for (i, b) in 0u32.to_le_bytes().iter().enumerate() {
        write(4 + i, *b);
    }
    let sz = (dump.len() as u32).to_le_bytes();
    for i in 0..4 {
        write(8 + i, sz[i]);
    }
    for (i, b) in PSTORE_RAM_SIG.to_le_bytes().iter().enumerate() {
        write(i, *b);
    }
    PSTORE_HDR_BYTES + dump.len()
}

pub fn block_err_code(e: BlockError) -> u32 {
    match e {
        BlockError::NotReady => 0,
        BlockError::Timeout => 1,
        BlockError::CardError => 2,
        BlockError::InvalidArgument => 3,
        BlockError::Io => 4,
    }
}

pub fn crc32_ieee(data: &[u8]) -> u32 {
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

fn put_u32(buf: &mut [u8], off: usize, v: u32) {
    buf[off..off + 4].copy_from_slice(&v.to_le_bytes());
}

pub fn fill_meta_stats(meta: &mut [u32; META_WORDS], s: &GadgetStats, base: usize) {
    let vals = [
        s.resets, s.setups, s.set_address, s.set_config, s.bulk_out, s.bulk_in,
        s.status_done, s.connect_done, s.dep_cmd_errs, s.last_ev, s.last_setup0, s.last_setup1,
    ];
    meta[base..base + 12].copy_from_slice(&vals);
}

/// Write `meta` (with body_write_rc = PENDING), trace records, and raw RingLog
/// bytes into `buf`. Returns total byte length of the dump (`DUMP_SIZE`).
pub fn build_dump(
    buf: &mut [u8],
    meta: &mut [u32; META_WORDS],
    trace: &UsbTrace,
    ringlog: Option<&[u8]>,
) -> usize {
    assert!(buf.len() >= DUMP_SIZE);
    let tbytes = trace.write_le_bytes(&mut buf[TRACE_OFF..RING_OFF]);
    meta[40] = tbytes as u32;
    meta[41] = trace.total();
    meta[META_TRACE_OLDEST] = trace.oldest_index();
    meta[43] = BODY_WRITE_PENDING;

    if let Some(rl) = ringlog {
        let n = rl.len().min(RING_MAX_BYTES);
        buf[RING_OFF..RING_OFF + n].copy_from_slice(&rl[..n]);
        if n < RING_MAX_BYTES {
            for b in &mut buf[RING_OFF + n..RING_OFF + RING_MAX_BYTES] {
                *b = 0;
            }
        }
    }

    write_meta(buf, meta);
    DUMP_SIZE
}

fn write_meta(buf: &mut [u8], meta: &[u32; META_WORDS]) {
    for (i, &w) in meta.iter().enumerate() {
        put_u32(buf, META_OFF + i * 4, w);
    }
}

/// Patch `meta[43]` with the body write result, refresh CRC32 and header fields.
/// Caller then writes only `buf[..BLOCK_BYTES]` (sector 0) to commit the dump.
pub fn finalize_commit_sector(buf: &mut [u8], meta: &mut [u32; META_WORDS], body_rc: u32) {
    meta[43] = body_rc;
    write_meta(buf, meta);
    buf[0..8].copy_from_slice(MAGIC);
    put_u32(buf, 8, VERSION);
    let crc = crc32_ieee(&buf[META_OFF..META_OFF + META_WORDS * 4]);
    put_u32(buf, 12, crc);
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::usb_trace::UsbTrace;

    #[test]
    fn crc32_known_ieee_vector() {
        assert_eq!(crc32_ieee(b"123456789"), 0xcbf4_3926);
    }

    #[test]
    fn dump_layout_and_commit_crc_are_consistent() {
        let mut buf = [0u8; DUMP_SIZE];
        let mut meta = [0u32; META_WORDS];
        meta[1] = 10_000;
        let mut trace = UsbTrace::new();
        trace.push(3, 0x0006_0580, 0x0040_0012, 1);
        let rl = [0x42u8; 256];
        assert_eq!(build_dump(&mut buf, &mut meta, &trace, Some(&rl)), DUMP_SIZE);
        assert_eq!(meta[40], 16);
        finalize_commit_sector(&mut buf, &mut meta, 0);
        assert_eq!(&buf[0..8], MAGIC);
        assert_eq!(u32::from_le_bytes(buf[12..16].try_into().unwrap()), crc32_ieee(&buf[META_OFF..0x200]));
        assert_eq!(u32::from_le_bytes(buf[META_OFF + 43 * 4..META_OFF + 44 * 4].try_into().unwrap()), 0);
        assert_eq!(buf[RING_OFF], 0x42);
    }

    #[test]
    fn persistent_ram_console_zone_has_valid_header_and_payload() {
        let mut ram = vec![0xa5u8; PSTORE_HDR_BYTES + DUMP_SIZE + 64];
        let payload: Vec<u8> = (0..DUMP_SIZE).map(|i| (i & 0xff) as u8).collect();
        let touched = write_persistent_ram_console(&mut |i, b| ram[i] = b, &payload);
        assert_eq!(touched, PSTORE_HDR_BYTES + DUMP_SIZE);
        assert_eq!(u32::from_le_bytes(ram[0..4].try_into().unwrap()), PSTORE_RAM_SIG);
        assert_eq!(u32::from_le_bytes(ram[4..8].try_into().unwrap()), 0);
        assert_eq!(u32::from_le_bytes(ram[8..12].try_into().unwrap()), DUMP_SIZE as u32);
        assert_eq!(&ram[12..12 + DUMP_SIZE], &payload[..]);
    }
}
