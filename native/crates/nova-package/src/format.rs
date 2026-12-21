//! `.nvpkg` container: ustar archive with manifest, payload, file metadata
//! and an HMAC-SHA256 signature. The OS owns the format; no APK code or
//! Alpine repository is involved.

use std::path::Path;

use crate::crypto::{hex, hmac_sha256, sha256, unhex};
use crate::manifest::Manifest;
use crate::tar::{tar_read, tar_write, TarEntry};

pub const MANIFEST: &str = "manifest.toml";
pub const FILES: &str = "metadata/files.tsv";
pub const SIGNATURE: &str = "signature/hmac.sha256";
pub const PAYLOAD: &str = "payload/";

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct OwnedFile {
    pub path: String,
    pub sha256: String,
    pub mode: u32,
}

#[derive(Debug, Clone)]
pub struct Package {
    pub manifest: Manifest,
    pub files: Vec<OwnedFile>,
    pub entries: Vec<TarEntry>,
    pub signature: Option<(String, String)>,
}

fn entry<'a>(entries: &'a [TarEntry], name: &str) -> Option<&'a TarEntry> {
    entries.iter().find(|e| e.name == name && !e.dir)
}

pub fn parse_files_tsv(text: &str) -> Result<Vec<OwnedFile>, String> {
    let mut out = Vec::new();
    for line in text.lines() {
        let line = line.trim_end();
        if line.is_empty() {
            continue;
        }
        let mut it = line.split('\t');
        let (Some(mode), Some(sha), Some(path)) = (it.next(), it.next(), it.next()) else {
            return Err(format!("bad files.tsv line: {line:?}"));
        };
        let mode = u32::from_str_radix(mode.trim_start_matches("0o"), 8)
            .map_err(|_| format!("bad mode in files.tsv: {mode:?}"))?;
        if sha.len() != 64 || !sha.chars().all(|c| c.is_ascii_hexdigit()) {
            return Err(format!("bad sha256 in files.tsv: {sha:?}"));
        }
        out.push(OwnedFile {
            path: path.to_string(),
            sha256: sha.to_string(),
            mode,
        });
    }
    Ok(out)
}

pub fn files_tsv(files: &[OwnedFile]) -> String {
    let mut out = String::new();
    for f in files {
        out.push_str(&format!("{:o}\t{}\t{}\n", f.mode, f.sha256, f.path));
    }
    out
}

/// Canonical bytes covered by the signature: every entry except the
/// signature itself, sorted by name, as `name\0sha256\n`.
pub fn signing_blob(entries: &[TarEntry]) -> Vec<u8> {
    let mut sorted: Vec<&TarEntry> = entries
        .iter()
        .filter(|e| !e.name.starts_with("signature/"))
        .collect();
    sorted.sort_by(|a, b| a.name.cmp(&b.name));
    let mut blob = Vec::new();
    for e in sorted {
        blob.extend_from_slice(e.name.as_bytes());
        blob.push(0);
        blob.extend_from_slice(hex(&sha256(&e.data)).as_bytes());
        blob.push(b'\n');
    }
    blob
}

impl Package {
    /// Payload files as `(relative path without payload/, entry)`.
    pub fn payload_files(&self) -> Vec<(&str, &TarEntry)> {
        self.entries
            .iter()
            .filter(|e| !e.dir && e.name.starts_with(PAYLOAD))
            .map(|e| (&e.name[PAYLOAD.len()..], e))
            .collect()
    }

    pub fn from_bytes(data: &[u8]) -> Result<Package, String> {
        let entries = tar_read(data)?;
        let manifest_entry = entry(&entries, MANIFEST).ok_or("package is missing manifest.toml")?;
        let manifest_text = String::from_utf8(manifest_entry.data.clone())
            .map_err(|_| "manifest.toml is not UTF-8")?;
        let manifest = Manifest::parse(&manifest_text)?;
        let files_entry = entry(&entries, FILES).ok_or("package is missing metadata/files.tsv")?;
        let files = parse_files_tsv(&String::from_utf8_lossy(&files_entry.data))?;
        let signature = entry(&entries, SIGNATURE).and_then(|sig| {
            let text = String::from_utf8_lossy(&sig.data).into_owned();
            let mut it = text.split_whitespace();
            match (it.next(), it.next()) {
                (Some(id), Some(v)) => Some((id.to_string(), v.to_string())),
                _ => None,
            }
        });
        Ok(Package {
            manifest,
            files,
            entries,
            signature,
        })
    }

    pub fn read(path: impl AsRef<Path>) -> Result<Package, String> {
        let data = std::fs::read(path).map_err(|e| e.to_string())?;
        Self::from_bytes(&data)
    }

    /// Checks the signature with a keyring lookup `key_id -> key bytes`.
    pub fn verify_signature(
        &self,
        keyring: &dyn Fn(&str) -> Option<Vec<u8>>,
    ) -> Result<(), String> {
        let (id, sig) = self
            .signature
            .as_ref()
            .ok_or("package is not signed (signature/hmac.sha256)")?;
        let key = keyring(id).ok_or_else(|| format!("unknown signing key: {id}"))?;
        let want = hmac_sha256(&key, &signing_blob(&self.entries));
        let got = unhex(sig).ok_or("signature is not hex")?;
        if want.as_slice() == got.as_slice() {
            Ok(())
        } else {
            Err("package signature does not match".into())
        }
    }

    /// Every payload file must appear once in files.tsv with the same hash,
    /// and files.tsv must not list paths that are not in the payload.
    pub fn verify_file_list(&self) -> Result<(), String> {
        let mut payload: Vec<(&str, &TarEntry)> = self.payload_files();
        payload.sort_by(|a, b| a.0.cmp(b.0));
        if payload.len() != self.files.len() {
            return Err(format!(
                "files.tsv lists {} files but payload has {}",
                self.files.len(),
                payload.len()
            ));
        }
        let mut listed = self.files.clone();
        listed.sort_by(|a, b| a.path.cmp(&b.path));
        for ((path, e), f) in payload.iter().zip(listed.iter()) {
            if *path != f.path {
                return Err(format!("files.tsv path mismatch: {path} != {}", f.path));
            }
            if hex(&sha256(&e.data)) != f.sha256 {
                return Err(format!("files.tsv hash mismatch: {path}"));
            }
        }
        Ok(())
    }
}

fn walk(dir: &Path, rel: &str, out: &mut Vec<(String, Vec<u8>, u32, bool)>) -> Result<(), String> {
    use std::os::unix::fs::PermissionsExt;
    let mut items: Vec<_> = std::fs::read_dir(dir)
        .map_err(|e| format!("{}: {e}", dir.display()))?
        .filter_map(Result::ok)
        .collect();
    items.sort_by_key(|e| e.file_name());
    for item in items {
        let path = item.path();
        let name = format!("{rel}/{}", item.file_name().to_string_lossy());
        let meta = item.metadata().map_err(|e| e.to_string())?;
        let mode = meta.permissions().mode() & 0o7777;
        if meta.is_dir() {
            out.push((name.clone(), Vec::new(), mode, true));
            walk(&path, &name, out)?;
        } else if meta.is_file() {
            let data = std::fs::read(&path).map_err(|e| e.to_string())?;
            out.push((name, data, mode, false));
        }
    }
    Ok(())
}

/// Packs `<dir>/manifest.toml` + `<dir>/payload/` into a signed `.nvpkg`.
pub fn pack_dir(dir: &Path, key: &[u8], key_id: &str) -> Result<Vec<u8>, String> {
    let manifest_text =
        std::fs::read_to_string(dir.join(MANIFEST)).map_err(|e| format!("manifest.toml: {e}"))?;
    Manifest::parse(&manifest_text)?;
    let payload_dir = dir.join("payload");
    if !payload_dir.is_dir() {
        return Err("payload/ directory is required".into());
    }
    let mut walked = Vec::new();
    walk(&payload_dir, "payload", &mut walked)?;

    let mut entries = vec![
        TarEntry::file(MANIFEST, manifest_text.into_bytes(), 0o644),
        TarEntry::dir("metadata", 0o755),
        TarEntry::dir("signature", 0o755),
    ];
    let mut files = Vec::new();
    for (name, data, mode, is_dir) in &walked {
        if *is_dir {
            entries.push(TarEntry::dir(name.clone(), *mode));
        } else {
            files.push(OwnedFile {
                path: name.trim_start_matches(PAYLOAD).to_string(),
                sha256: hex(&sha256(data)),
                mode: *mode,
            });
            entries.push(TarEntry::file(name.clone(), data.clone(), *mode));
        }
    }
    files.sort_by(|a, b| a.path.cmp(&b.path));
    entries.push(TarEntry::file(FILES, files_tsv(&files).into_bytes(), 0o644));
    let sig = hmac_sha256(key, &signing_blob(&entries));
    entries.push(TarEntry::file(
        SIGNATURE,
        format!("{key_id} {}\n", hex(&sig)).into_bytes(),
        0o600,
    ));
    Ok(tar_write(&entries))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::manifest::{PackageKind, Version};

    fn manifest() -> Manifest {
        Manifest {
            name: "nova-demo".into(),
            version: Version::new(1, 0, 0),
            kind: PackageKind::Application,
            arch: vec!["aarch64".into()],
            depends: vec![],
            conflicts: vec![],
            description: "demo".into(),
        }
    }

    fn sample_package(key: &[u8]) -> Vec<u8> {
        let mut entries = vec![
            TarEntry::file(MANIFEST, manifest().to_toml().into_bytes(), 0o644),
            TarEntry::file("payload/opt/apps/demo/run", b"#!/bin/sh".to_vec(), 0o755),
            TarEntry::file("payload/opt/apps/demo/readme", b"hi".to_vec(), 0o644),
        ];
        let files = vec![
            OwnedFile {
                path: "opt/apps/demo/run".into(),
                sha256: hex(&sha256(b"#!/bin/sh")),
                mode: 0o755,
            },
            OwnedFile {
                path: "opt/apps/demo/readme".into(),
                sha256: hex(&sha256(b"hi")),
                mode: 0o644,
            },
        ];
        entries.push(TarEntry::file(FILES, files_tsv(&files).into_bytes(), 0o644));
        let sig = hmac_sha256(key, &signing_blob(&entries));
        entries.push(TarEntry::file(
            SIGNATURE,
            format!("test {}\n", hex(&sig)).into_bytes(),
            0o600,
        ));
        tar_write(&entries)
    }

    #[test]
    fn roundtrip_and_signature() {
        let key = b"secret";
        let blob = sample_package(key);
        let pkg = Package::from_bytes(&blob).unwrap();
        assert_eq!(pkg.manifest.name, "nova-demo");
        assert_eq!(pkg.payload_files().len(), 2);
        pkg.verify_file_list().unwrap();
        pkg.verify_signature(&|id| {
            if id == "test" {
                Some(key.to_vec())
            } else {
                None
            }
        })
        .unwrap();
        assert!(pkg.verify_signature(&|_| Some(b"wrong".to_vec())).is_err());
        assert!(pkg.verify_signature(&|_| None).is_err());
    }

    #[test]
    fn detects_tampering() {
        let key = b"secret";
        let mut blob = sample_package(key);
        // Flip one payload byte after packing.
        let pos = blob.windows(9).position(|w| w == b"#!/bin/sh").unwrap();
        blob[pos] = b'!';
        let pkg = Package::from_bytes(&blob).unwrap();
        assert!(pkg.verify_signature(&|_| Some(key.to_vec())).is_err());
        assert!(pkg.verify_file_list().is_err());
    }

    #[test]
    fn rejects_missing_parts() {
        let blob = tar_write(&[TarEntry::file("payload/x", b"x".to_vec(), 0o644)]);
        assert!(Package::from_bytes(&blob).is_err());
    }
}
