//! Nova package manager model and installer for `.nvpkg`.
//!
//! Also hosts the Rust `.qeapp` application installer (`app`, `zip`, `json`,
//! `inflate`) so the OS needs no Alpine `unzip`/`sha256sum` shell tools.
//!
//! `.nvpkg` format: a POSIX ustar archive with `manifest.toml`, `payload/`,
//! `metadata/files.tsv` and `signature/hmac.sha256`.

pub mod app;
pub mod crypto;
pub mod format;
pub mod inflate;
pub mod install;
pub mod json;
pub mod manifest;
pub mod tar;
pub mod zip;

pub use app::{AppInstallReport, AppInstaller, AppManifest, InstalledApp, PublisherSignature};
pub use format::{files_tsv, parse_files_tsv, OwnedFile, Package};
pub use install::{InstallReport, InstalledPackage, Installer, Outcome};
pub use manifest::{arch_supported, Manifest, PackageKind, Version};
