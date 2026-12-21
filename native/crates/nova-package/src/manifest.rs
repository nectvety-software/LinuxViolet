//! `.nvpkg` manifest: identity, version, architecture, dependencies.

use std::cmp::Ordering;
use std::fmt;
use std::str::FromStr;

use nova_config::Config;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Version {
    pub major: u32,
    pub minor: u32,
    pub patch: u32,
}

impl Version {
    pub const fn new(major: u32, minor: u32, patch: u32) -> Self {
        Version {
            major,
            minor,
            patch,
        }
    }
}

impl Ord for Version {
    fn cmp(&self, other: &Self) -> Ordering {
        (self.major, self.minor, self.patch).cmp(&(other.major, other.minor, other.patch))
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
        let (Some(a), Some(b), Some(c), None) = (it.next(), it.next(), it.next(), it.next()) else {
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

impl PackageKind {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::System => "system",
            Self::Application => "application",
        }
    }

    pub fn parse(s: &str) -> Option<Self> {
        match s {
            "system" => Some(Self::System),
            "application" | "app" => Some(Self::Application),
            _ => None,
        }
    }
}

pub fn arch_supported(arch: &str) -> bool {
    matches!(arch, "aarch64" | "arm64")
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Manifest {
    pub name: String,
    pub version: Version,
    pub kind: PackageKind,
    pub arch: Vec<String>,
    pub depends: Vec<String>,
    pub conflicts: Vec<String>,
    pub description: String,
}

impl Manifest {
    pub fn parse(text: &str) -> Result<Self, String> {
        let c = Config::parse(text).map_err(|e| e.to_string())?;
        let name = c
            .get("package", "name")
            .ok_or("package.name is required")?
            .to_string();
        let version: Version = c
            .get("package", "version")
            .ok_or("package.version is required")?
            .parse()
            .map_err(|e: ParseVersionError| e.to_string())?;
        let kind = PackageKind::parse(c.get("package", "kind").unwrap_or("system"))
            .ok_or("package.kind must be system or application")?;
        let arch = c.get_array("package", "arch").unwrap_or(&[]).to_vec();
        let m = Manifest {
            name,
            version,
            kind,
            arch,
            depends: c.get_array("package", "depends").unwrap_or(&[]).to_vec(),
            conflicts: c.get_array("package", "conflicts").unwrap_or(&[]).to_vec(),
            description: c.get("package", "description").unwrap_or("").to_string(),
        };
        m.validate()?;
        Ok(m)
    }

    pub fn to_toml(&self) -> String {
        let arch = self
            .arch
            .iter()
            .map(|a| format!("\"{a}\""))
            .collect::<Vec<_>>()
            .join(", ");
        let deps = self
            .depends
            .iter()
            .map(|a| format!("\"{a}\""))
            .collect::<Vec<_>>()
            .join(", ");
        let conflicts = self
            .conflicts
            .iter()
            .map(|a| format!("\"{a}\""))
            .collect::<Vec<_>>()
            .join(", ");
        format!(
            "[package]\nname = \"{}\"\nversion = \"{}\"\nkind = \"{}\"\narch = [{}]\ndepends = [{}]\nconflicts = [{}]\ndescription = \"{}\"\n",
            self.name,
            self.version,
            self.kind.as_str(),
            arch,
            deps,
            conflicts,
            self.description.replace('"', "'")
        )
    }

    /// Structural check before any file is touched.
    pub fn validate(&self) -> Result<(), String> {
        if self.name.is_empty()
            || !self
                .name
                .chars()
                .all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '-' || c == '.')
        {
            return Err(format!("invalid package name: {:?}", self.name));
        }
        if self.arch.is_empty() {
            return Err("package.arch is required".into());
        }
        if !self.arch.iter().any(|a| arch_supported(a)) {
            return Err(format!(
                "unsupported architecture {:?}; this OS is aarch64",
                self.arch
            ));
        }
        if self.depends.iter().any(|d| d == &self.name) {
            return Err("package cannot depend on itself".into());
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
    fn parses_and_roundtrips_manifest() {
        let text = r#"
[package]
name = "nova-demo"
version = "1.0.0"
kind = "application"
arch = ["aarch64"]
depends = ["musl", "nova-ui"]
conflicts = []
description = "demo"
"#;
        let m = Manifest::parse(text).unwrap();
        assert_eq!(m.name, "nova-demo");
        assert_eq!(m.kind, PackageKind::Application);
        assert_eq!(m.depends, vec!["musl", "nova-ui"]);
        let back = Manifest::parse(&m.to_toml()).unwrap();
        assert_eq!(back, m);
    }

    #[test]
    fn rejects_bad_manifests() {
        assert!(Manifest::parse(
            "[package]\nname = \"Bad Name\"\nversion = \"1.0.0\"\narch = [\"aarch64\"]\n"
        )
        .is_err());
        assert!(Manifest::parse(
            "[package]\nname = \"ok\"\nversion = \"1.0\"\narch = [\"aarch64\"]\n"
        )
        .is_err());
        assert!(Manifest::parse(
            "[package]\nname = \"ok\"\nversion = \"1.0.0\"\narch = [\"x86_64\"]\n"
        )
        .is_err());
        assert!(Manifest::parse("[package]\nname = \"ok\"\nversion = \"1.0.0\"\n").is_err());
        assert!(Manifest::parse("[package]\nname = \"ok\"\nversion = \"1.0.0\"\narch = [\"aarch64\"]\ndepends = [\"ok\"]\n").is_err());
    }
}
