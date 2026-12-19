//! Nova package manager model and installer for `.nvpkg`.
//!
//! Format: a POSIX ustar archive with `manifest.toml`, `payload/`,
//! `metadata/files.tsv` and `signature/hmac.sha256`. Verification uses
//! SHA-256/HMAC-SHA256 implemented in this crate; installation applies the
//! payload under an explicit root and records ownership in a package
//! database with backups for rollback.
//!
//! This is the package layer of the Nova Native userspace: it does not use
//! APK, apk-tools or any Alpine repository.

pub mod crypto;
pub mod format;
pub mod install;
pub mod manifest;
pub mod tar;

pub use format::{files_tsv, parse_files_tsv, OwnedFile, Package};
pub use install::{InstallReport, Installer, InstalledPackage, Outcome};
pub use manifest::{arch_supported, Manifest, PackageKind, Version};
