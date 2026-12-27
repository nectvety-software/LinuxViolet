//! Emergency crash persistence + automatic return to recovery.
//!
//! In the USB-SSH debug loop, hanging forever on a Rust panic (`wfi` loop in
//! the panic handler) or an unhandled CPU exception forces a manual power
//! cycle and loses the trace context. Instead we write a compact `QEAFEXCP`
//! payload into the ramoops `persistent_ram` console zone (same layout Linux
//! ramoops expects) and then perform the proven PMIC warm reset to recovery.
//!
//! Payload layout inside `persistent_ram` data (`size = 64` bytes):
//!   0..8   b"QEAFEXCP"
//!   8..12  kind (1 = CPU exception, 2 = Rust panic)
//!   12..16 extra u32 (source line for panic, 0 otherwise)
//!   16..24 esr_el1 (or 0xdead_beef for panic)
//!   24..32 far_el1
//!   32..40 elr_el1
//!   40..48 stack pointer at crash
//!   48..64 reserved zero

#[cfg(target_os = "none")]
use core::sync::atomic::{AtomicUsize, Ordering};

pub const CRASH_MAGIC: &[u8; 8] = b"QEAFEXCP";
pub const CRASH_PAYLOAD_SIZE: usize = 64;
pub const CRASH_KIND_EXCEPTION: u32 = 1;
pub const CRASH_KIND_PANIC: u32 = 2;

/// Pure layout builder (host-testable, no hardware access).
pub fn build_crash_payload(kind: u32, line: u32, esr: u64, far: u64, elr: u64, sp: u64) -> [u8; CRASH_PAYLOAD_SIZE] {
    let mut out = [0u8; CRASH_PAYLOAD_SIZE];
    out[0..8].copy_from_slice(CRASH_MAGIC);
    out[8..12].copy_from_slice(&kind.to_le_bytes());
    out[12..16].copy_from_slice(&line.to_le_bytes());
    out[16..24].copy_from_slice(&esr.to_le_bytes());
    out[24..32].copy_from_slice(&far.to_le_bytes());
    out[32..40].copy_from_slice(&elr.to_le_bytes());
    out[40..48].copy_from_slice(&sp.to_le_bytes());
    out
}

#[cfg(target_os = "none")]
static EMERGENCY_BASE: AtomicUsize = AtomicUsize::new(0xa160_0000);

#[cfg(target_os = "none")]
pub fn set_emergency_base(base: usize) {
    if base != 0 {
        EMERGENCY_BASE.store(base, Ordering::Relaxed);
    }
}

#[cfg(target_os = "none")]
pub unsafe fn write_crash_and_reboot(kind: u32, line: u32, esr: u64, far: u64, elr: u64) -> ! {
    use crate::pmic_reboot::{
        configure_recovery_warm_reset, deassert_ps_hold_and_reboot, Sm6150SpmiBus,
        IMEM_RESTART_REASON_PHYS, IMEM_RESTART_REASON_RECOVERY, PON_BASE_PM6150,
        PON_SID_PM6150,
    };
    use crate::usb_log_dump::{write_persistent_ram_console, PSTORE_HDR_BYTES};

    let base = EMERGENCY_BASE.load(Ordering::Relaxed);
    let sp: u64;
    core::arch::asm!("mov {0}, sp", out(reg) sp, options(nomem, nostack, preserves_flags));
    let payload = build_crash_payload(kind, line, esr, far, elr, sp);
    if base != 0 {
        write_persistent_ram_console(
            &mut |off, b| core::ptr::write_volatile((base + off) as *mut u8, b),
            &payload,
        );
        crate::arch::clean_dcache_range(base, base + PSTORE_HDR_BYTES + CRASH_PAYLOAD_SIZE);
        crate::arch::dsb_sy();
    }
    crate::arch::w32(IMEM_RESTART_REASON_PHYS, IMEM_RESTART_REASON_RECOVERY);
    crate::arch::dsb_sy();
    if let Ok(mut bus) = Sm6150SpmiBus::new(PON_SID_PM6150, PON_BASE_PM6150) {
        let _ = configure_recovery_warm_reset(&mut bus, PON_BASE_PM6150);
    }
    crate::arch::delay_ms(50);
    deassert_ps_hold_and_reboot();
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn crash_payload_encodes_header_and_regs_le() {
        let b = build_crash_payload(2, 424, 0x9600_0004_8520_0004, 0xdead_1234, 0xffff_0000_0001_2340, 0x8f00_0000);
        assert_eq!(&b[0..8], b"QEAFEXCP");
        assert_eq!(u32::from_le_bytes(b[8..12].try_into().unwrap()), 2);
        assert_eq!(u32::from_le_bytes(b[12..16].try_into().unwrap()), 424);
        assert_eq!(u64::from_le_bytes(b[16..24].try_into().unwrap()), 0x9600_0004_8520_0004);
        assert_eq!(u64::from_le_bytes(b[24..32].try_into().unwrap()), 0xdead_1234);
        assert_eq!(u64::from_le_bytes(b[32..40].try_into().unwrap()), 0xffff_0000_0001_2340);
        assert_eq!(u64::from_le_bytes(b[40..48].try_into().unwrap()), 0x8f00_0000);
    }
}
