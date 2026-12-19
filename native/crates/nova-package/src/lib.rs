//! Data model for the Nova package manager (`.nvpkg`).
//!
//! Phase B defines versions, architectures and the manifest the installer
//! will read. Archive extraction, signatures and the package database are
//! later milestones; nothing here touches `/opt`.

use std::cmp::Ordering;
use std::fmt;
use std::str::FromStr;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Version {
    pub major: u32,
    pub minor: u32,
    pub patch: u32,
}

impl Version {
    pub const fn new(major: u32, minor: u32, patch: u32) -> Self {
        Version { major, minor, patch }
    }
}

impl Ord for Version {
    fn cmp(&self, other: &Self) -> Ordering {
        (self.major, self.minor, self.patch)
            .cmp(&(other.major, other.minor, other.patch))
    }
}

impl PartialOrd for Version {
    fn partial_cmp(&self, other: &Self) -> Option<Ordering> {
        Some(self.cmp(other))
    }
}

impl fmt::Display for Version {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{}.{}.{}", self.major, self.minor, self.patch)
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ParseVersionError;

impl fmt::Display for ParseVersionError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "version must be MAJOR.MINOR.PATCH")
    }
}

impl FromStr for Version {
    type Err = ParseVersionError;

    fn from_str(s: &str) -> Result<Self, Self::Err> {
        let mut it = s.trim().split('.');
        let (Some(a), Some(b), Some(c), None) =
            (it.next(), it.next(), it.next(), it.next())
        else {
            return Err(ParseVersionError);
        };
        Ok(Version::new(
            a.parse().map_err(|_| ParseVersionError)?,
            b.parse().map_err(|_| ParseVersionError)?,
            c.parse().map_err(|_| ParseVersionError)?,
        ))
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PackageKind {
    /// Ships into the OS image (init, libraries, services).
    System,
    /// Installed at runtime like an app.
    Application,
}

pub fn arch_supported(arch: &str) -> bool {
    matches!(arch, "aarch64" | "arm64")
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Manifest {
    pub name: String,
    pub version: Version,
    pub arch: String,
    pub kind: PackageKind,
    pub depends: Vec<String>,
}

impl Manifest {
    /// Structural check before any file is touched.
    pub fn validate(&self) -> Result<(), String> {
        if self.name.is_empty() {
            return Err("name is empty".into());
        }
        if !arch_supported(&self.arch) {
            return Err(format!("unsupported architecture: {}", self.arch));
        }
        if self.depends.iter().any(|d| d.is_empty()) {
            return Err("empty dependency name".into());
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn version_ordering() {
        let a: Version = "1.2.3".parse().unwrap();
        let b: Version = "1.2.10".parse().unwrap();
        assert!(a < b);
        assert_eq!(a.to_string(), "1.2.3");
        assert!("1.2".parse::<Version>().is_err());
        assert!("x.y.z".parse::<Version>().is_err());
    }

    #[test]
    fn manifest_validation() {
        let m = Manifest {
            name: "nova-init".into(),
            version: Version::new(0, 1, 0),
            arch: "aarch64".into(),
            kind: PackageKind::System,
            depends: vec!["musl".into()],
        };
        assert!(m.validate().is_ok());
        assert!(!arch_supported("x86_64"));
        let bad = Manifest { arch: "riscv".into(), ..m };
        assert!(bad.validate().is_err());
    }
}
