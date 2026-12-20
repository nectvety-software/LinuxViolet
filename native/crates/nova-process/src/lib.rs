//! Process inspection helpers used by `nova-init` and `nova-serviced`.
//!
//! Everything here is read-only `/proc` access plus `std::process`. Signal
//! and waitpid handling lives in `nova-init` because it owns PID 1.

use std::fs;
use std::io;

pub fn is_pid1() -> bool {
    std::process::id() == 1
}

/// NUL-separated argv of `pid`, exactly as the kernel stores it.
pub fn cmdline(pid: u32) -> io::Result<Vec<String>> {
    let raw = fs::read(format!("/proc/{pid}/cmdline"))?;
    Ok(raw
        .split(|b| *b == 0)
        .filter(|s| !s.is_empty())
        .map(|s| String::from_utf8_lossy(s).into_owned())
        .collect())
}

/// Short kernel name (`comm`) of `pid`.
pub fn comm(pid: u32) -> io::Result<String> {
    let text = fs::read_to_string(format!("/proc/{pid}/comm"))?;
    Ok(text.trim_end().to_string())
}

/// Zombie/child listing from `/proc/<pid>/task/<pid>/children`.
pub fn child_pids(pid: u32) -> io::Result<Vec<u32>> {
    let text = fs::read_to_string(format!("/proc/{pid}/task/{pid}/children"))?;
    Ok(text
        .split_whitespace()
        .filter_map(|s| s.parse().ok())
        .collect())
}

/// State letter from `/proc/<pid>/stat` (`R`, `S`, `Z`, ...).
pub fn state(pid: u32) -> io::Result<char> {
    let text = fs::read_to_string(format!("/proc/{pid}/stat"))?;
    // comm may contain spaces/parentheses: state is the field after the
    // last ')'.
    let tail = text
        .rsplit_once(')')
        .map(|(_, t)| t)
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidData, "bad stat"))?;
    tail.split_whitespace()
        .next()
        .and_then(|s| s.chars().next())
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidData, "empty state"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_own_process() {
        let pid = std::process::id();
        assert!(!is_pid1());
        let argv = cmdline(pid).unwrap();
        assert!(!argv.is_empty());
        assert!(!comm(pid).unwrap().is_empty());
        assert!(matches!(state(pid).unwrap(), 'R' | 'S' | 'D'));
    }

    #[test]
    fn missing_pid_is_an_error() {
        assert!(cmdline(4_000_000_000).is_err());
    }
}
