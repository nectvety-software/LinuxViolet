//! Kernel hardening applied by PID 1 once `/proc` and `/sys` are mounted.
//!
//! These are the knobs a QEAF image has to set itself: the kernel defaults are
//! the permissive ones, and a distribution normally sets them from `sysctl.d`
//! at boot. The native image has no `sysctl` binary, so init owns the policy.
//! Every write is best-effort; a kernel without the knob logs a warning instead
//! of aborting the boot.

use std::fs;
use std::path::Path;

use nova_logging::Logger;

/// (`/proc/sys` path, value, why the image wants it).
const KNOBS: &[(&str, &str, &str)] = &[
    (
        "kernel/kptr_restrict",
        "1",
        "hide kernel pointers from unprivileged readers",
    ),
    (
        "kernel/dmesg_restrict",
        "1",
        "keep the kernel ring buffer to privileged readers",
    ),
    (
        "kernel/perf_event_paranoid",
        "2",
        "restrict perf events to CPU-only for unprivileged users",
    ),
    (
        "kernel/randomize_va_space",
        "2",
        "full address space layout randomisation",
    ),
    (
        "fs/protected_symlinks",
        "1",
        "refuse symlink following in sticky world-writable directories",
    ),
    (
        "fs/protected_hardlinks",
        "1",
        "refuse hardlink creation to files the caller does not own",
    ),
    (
        "kernel/yama/ptrace_scope",
        "1",
        "restrict ptrace to descendants",
    ),
];

pub struct Report {
    pub applied: usize,
    pub skipped: usize,
    pub failed: usize,
}

/// Writes every knob under `/proc/sys`. Returns what happened for the boot log.
pub fn apply(logger: &Logger) -> Report {
    let mut report = Report {
        applied: 0,
        skipped: 0,
        failed: 0,
    };
    let root = Path::new("/proc/sys");
    for (key, value, why) in KNOBS {
        let path = root.join(key);
        if !path.exists() {
            report.skipped += 1;
            logger.info(&format!("hardening {key}: not present in this kernel"));
            continue;
        }
        let current = fs::read_to_string(&path).unwrap_or_default();
        if current.trim() == *value {
            report.applied += 1;
            logger.info(&format!("hardening {key}={value}: already set ({why})"));
            continue;
        }
        match fs::write(&path, value) {
            Ok(()) => {
                report.applied += 1;
                logger.info(&format!("hardening {key}={value} ({why})"));
            }
            Err(err) => {
                report.failed += 1;
                logger.warn(&format!("hardening {key}={value} failed: {err}"));
            }
        }
    }
    report
}
