//! Installer: applies a verified `.nvpkg` to a filesystem root, records file
//! ownership in a package database and keeps a backup for rollback.
//!
//! Every path is relative to an explicit root; tests point it at a temporary
//! directory and never at the running system.

use std::fs;
use std::io;
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use crate::crypto::{hex, sha256};
use crate::format::{self, OwnedFile, Package};
use crate::manifest::{Manifest, Version};

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct InstalledPackage {
    pub manifest: Manifest,
    pub files: Vec<OwnedFile>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Outcome {
    Installed,
    Upgraded { from: Version },
}

#[derive(Debug, Clone)]
pub struct InstallReport {
    pub manifest: Manifest,
    pub outcome: Outcome,
    pub files: usize,
}

pub struct Installer {
    root: PathBuf,
    db: PathBuf,
    arch: String,
}

fn validate_rel_path(path: &str) -> Result<(), String> {
    if path.is_empty() || path.starts_with('/') || path.contains('\\') {
        return Err(format!("unsafe package path: {path:?}"));
    }
    let mut depth = 0i32;
    for part in path.split('/') {
        if part.is_empty() || part == "." {
            return Err(format!("unsafe package path: {path:?}"));
        }
        if part == ".." {
            return Err(format!("package path escapes the root: {path:?}"));
        }
        depth += 1;
    }
    if depth == 0 {
        return Err(format!("empty package path: {path:?}"));
    }
    for reserved in ["proc", "sys", "dev", "run"] {
        if path == reserved || path.starts_with(&format!("{reserved}/")) {
            return Err(format!("package path touches /{reserved}: {path:?}"));
        }
    }
    Ok(())
}

fn now_secs() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}

impl Installer {
    pub fn new(root: impl Into<PathBuf>, db: impl Into<PathBuf>) -> Self {
        Installer {
            root: root.into(),
            db: db.into(),
            arch: "aarch64".into(),
        }
    }

    pub fn arch(&self) -> &str {
        &self.arch
    }

    pub fn set_arch(&mut self, arch: &str) {
        self.arch = arch.to_string();
    }

    pub fn root(&self) -> &Path {
        &self.root
    }

    pub fn db(&self) -> &Path {
        &self.db
    }

    fn installed_dir(&self) -> PathBuf {
        self.db.join("installed")
    }

    fn files_dir(&self) -> PathBuf {
        self.db.join("files")
    }

    fn backup_root(&self) -> PathBuf {
        self.db.join("backup")
    }

    fn manifest_path(&self, name: &str) -> PathBuf {
        self.installed_dir().join(format!("{name}.toml"))
    }

    fn files_path(&self, name: &str) -> PathBuf {
        self.files_dir().join(format!("{name}.tsv"))
    }

    fn ensure_dirs(&self) -> io::Result<()> {
        fs::create_dir_all(self.installed_dir())?;
        fs::create_dir_all(self.files_dir())?;
        fs::create_dir_all(self.backup_root())
    }

    fn log(&self, action: &str, detail: &str) {
        let line = format!("{} {} {}\n", now_secs(), action, detail);
        let _ = fs::create_dir_all(&self.db);
        use std::io::Write;
        if let Ok(mut f) = fs::OpenOptions::new()
            .create(true)
            .append(true)
            .open(self.db.join("log.txt"))
        {
            let _ = f.write_all(line.as_bytes());
        }
    }

    pub fn info(&self, name: &str) -> Option<InstalledPackage> {
        let text = fs::read_to_string(self.manifest_path(name)).ok()?;
        let manifest = Manifest::parse(&text).ok()?;
        let files_text = fs::read_to_string(self.files_path(name)).unwrap_or_default();
        let files = format::parse_files_tsv(&files_text).unwrap_or_default();
        Some(InstalledPackage { manifest, files })
    }

    pub fn list(&self) -> Vec<InstalledPackage> {
        let mut out = Vec::new();
        if let Ok(entries) = fs::read_dir(self.installed_dir()) {
            for e in entries.filter_map(Result::ok) {
                let name = e
                    .path()
                    .file_stem()
                    .map(|s| s.to_string_lossy().into_owned())
                    .unwrap_or_default();
                if let Some(p) = self.info(&name) {
                    out.push(p);
                }
            }
        }
        out.sort_by(|a, b| a.manifest.name.cmp(&b.manifest.name));
        out
    }

    fn arch_ok(&self, m: &Manifest) -> bool {
        let host_ok = crate::manifest::arch_supported(&self.arch);
        host_ok && m.arch.iter().any(|a| crate::manifest::arch_supported(a))
    }

    fn check_conflicts(&self, m: &Manifest, files: &[OwnedFile]) -> Result<(), String> {
        let installed = self.list();
        for other in &installed {
            if other.manifest.name == m.name {
                continue;
            }
            for c in &m.conflicts {
                if c == &other.manifest.name {
                    return Err(format!("conflicts with installed package {c}"));
                }
            }
            for f in files {
                if other.files.iter().any(|o| o.path == f.path) {
                    return Err(format!(
                        "file conflict: {} is owned by {}",
                        f.path, other.manifest.name
                    ));
                }
            }
        }
        for dep in &m.depends {
            if self.info(dep).is_none() {
                return Err(format!("missing dependency: {dep}"));
            }
        }
        Ok(())
    }

    fn backup_package(&self, pkg: &InstalledPackage) -> Result<PathBuf, String> {
        let dir = self
            .backup_root()
            .join(&pkg.manifest.name)
            .join(pkg.manifest.version.to_string());
        let payload = dir.join("payload");
        fs::create_dir_all(&payload).map_err(|e| e.to_string())?;
        for f in &pkg.files {
            let src = self.root.join(&f.path);
            if !src.exists() {
                continue;
            }
            let dst = payload.join(&f.path);
            if let Some(parent) = dst.parent() {
                fs::create_dir_all(parent).map_err(|e| e.to_string())?;
            }
            fs::copy(&src, &dst).map_err(|e| e.to_string())?;
            fs::set_permissions(&dst, fs::Permissions::from_mode(f.mode))
                .map_err(|e| e.to_string())?;
            fs::remove_file(&src).map_err(|e| e.to_string())?;
        }
        fs::write(dir.join("manifest.toml"), pkg.manifest.to_toml()).map_err(|e| e.to_string())?;
        fs::write(dir.join("files.tsv"), format::files_tsv(&pkg.files))
            .map_err(|e| e.to_string())?;
        Ok(dir)
    }

    fn restore_backup(&self, dir: &Path) -> Result<Manifest, String> {
        let text = fs::read_to_string(dir.join("manifest.toml"))
            .map_err(|e| format!("backup manifest: {e}"))?;
        let manifest = Manifest::parse(&text)?;
        let files = format::parse_files_tsv(
            &fs::read_to_string(dir.join("files.tsv")).map_err(|e| e.to_string())?,
        )?;
        let payload = dir.join("payload");
        for f in &files {
            let src = payload.join(&f.path);
            let dst = self.root.join(&f.path);
            if let Some(parent) = dst.parent() {
                fs::create_dir_all(parent).map_err(|e| e.to_string())?;
            }
            fs::copy(&src, &dst).map_err(|e| e.to_string())?;
            fs::set_permissions(&dst, fs::Permissions::from_mode(f.mode))
                .map_err(|e| e.to_string())?;
        }
        self.ensure_dirs().map_err(|e| e.to_string())?;
        fs::write(self.manifest_path(&manifest.name), manifest.to_toml())
            .map_err(|e| e.to_string())?;
        fs::write(self.files_path(&manifest.name), format::files_tsv(&files))
            .map_err(|e| e.to_string())?;
        Ok(manifest)
    }

    fn write_file(&self, rel: &str, data: &[u8], mode: u32) -> io::Result<PathBuf> {
        let dest = self.root.join(rel);
        if let Some(parent) = dest.parent() {
            fs::create_dir_all(parent)?;
        }
        let tmp = dest.with_extension(format!("nvpkg-tmp-{}", std::process::id()));
        fs::write(&tmp, data)?;
        fs::set_permissions(&tmp, fs::Permissions::from_mode(mode))?;
        fs::rename(&tmp, &dest)?;
        Ok(dest)
    }

    /// Verifies, resolves and applies one package.
    pub fn install_bytes(
        &mut self,
        data: &[u8],
        keyring: &dyn Fn(&str) -> Option<Vec<u8>>,
    ) -> Result<InstallReport, String> {
        let pkg = Package::from_bytes(data)?;
        pkg.manifest.validate()?;
        pkg.verify_signature(keyring)?;
        pkg.verify_file_list()?;
        if !self.arch_ok(&pkg.manifest) {
            return Err(format!(
                "package architecture {:?} does not match host {}",
                pkg.manifest.arch, self.arch
            ));
        }
        if pkg.manifest.kind == crate::manifest::PackageKind::Application {
            let prefix = format!("opt/apps/{}/", pkg.manifest.name);
            for f in &pkg.files {
                if !f.path.starts_with(&prefix) {
                    return Err(format!(
                        "application package file outside {prefix}: {}",
                        f.path
                    ));
                }
            }
        }
        for f in &pkg.files {
            validate_rel_path(&f.path)?;
        }

        self.ensure_dirs().map_err(|e| e.to_string())?;
        let existing = self.info(&pkg.manifest.name);
        if let Some(old) = &existing {
            use std::cmp::Ordering;
            match pkg.manifest.version.cmp(&old.manifest.version) {
                Ordering::Equal => {
                    return Err(format!(
                        "{} {} is already installed",
                        pkg.manifest.name, pkg.manifest.version
                    ))
                }
                Ordering::Less => {
                    return Err(format!(
                        "installed {} is newer than package",
                        old.manifest.version
                    ))
                }
                Ordering::Greater => {}
            }
        }
        self.check_conflicts(&pkg.manifest, &pkg.files)?;

        let backup = match &existing {
            Some(old) => Some(self.backup_package(old)?),
            None => None,
        };
        let payload: Vec<_> = pkg
            .payload_files()
            .into_iter()
            .map(|(p, e)| (p.to_string(), e.data.clone(), e.mode))
            .collect();
        let mut written: Vec<PathBuf> = Vec::new();
        for (rel, data, mode) in &payload {
            match self.write_file(rel, data, *mode) {
                Ok(path) => written.push(path),
                Err(e) => {
                    for p in &written {
                        let _ = fs::remove_file(p);
                    }
                    if let Some(dir) = &backup {
                        let _ = self.restore_backup(dir);
                    }
                    return Err(format!("write {rel}: {e}"));
                }
            }
        }

        let files = pkg.files.clone();
        fs::write(
            self.manifest_path(&pkg.manifest.name),
            pkg.manifest.to_toml(),
        )
        .map_err(|e| e.to_string())?;
        fs::write(
            self.files_path(&pkg.manifest.name),
            format::files_tsv(&files),
        )
        .map_err(|e| e.to_string())?;
        let outcome = match &existing {
            Some(old) => Outcome::Upgraded {
                from: old.manifest.version,
            },
            None => Outcome::Installed,
        };
        self.log(
            "install",
            &format!(
                "{} {} files={}",
                pkg.manifest.name,
                pkg.manifest.version,
                files.len()
            ),
        );
        Ok(InstallReport {
            manifest: pkg.manifest,
            outcome,
            files: files.len(),
        })
    }

    pub fn install_file(
        &mut self,
        path: impl AsRef<Path>,
        keyring: &dyn Fn(&str) -> Option<Vec<u8>>,
    ) -> Result<InstallReport, String> {
        let data = fs::read(path).map_err(|e| e.to_string())?;
        self.install_bytes(&data, keyring)
    }

    /// Removes a package, moving its files into the backup area first.
    pub fn remove(&self, name: &str, purge: bool) -> Result<Version, String> {
        let pkg = self
            .info(name)
            .ok_or_else(|| format!("not installed: {name}"))?;
        for other in self.list() {
            if other.manifest.name != name && other.manifest.depends.iter().any(|d| d == name) {
                return Err(format!("{} depends on {name}", other.manifest.name));
            }
        }
        let dir = self.backup_package(&pkg)?;
        let _ = fs::remove_file(self.manifest_path(name));
        let _ = fs::remove_file(self.files_path(name));
        if purge {
            let _ = fs::remove_dir_all(dir.parent().unwrap_or(&dir));
        }
        self.log(
            "remove",
            &format!("{name} {} purge={purge}", pkg.manifest.version),
        );
        Ok(pkg.manifest.version)
    }

    /// Restores the backup kept by the last install/upgrade/remove.
    pub fn rollback(&self, name: &str) -> Result<Manifest, String> {
        let base = self.backup_root().join(name);
        let mut versions: Vec<PathBuf> = fs::read_dir(&base)
            .map_err(|_| format!("no backup for {name}"))?
            .filter_map(Result::ok)
            .map(|e| e.path())
            .filter(|p| p.is_dir())
            .collect();
        versions.sort();
        let dir = versions
            .last()
            .ok_or_else(|| format!("no backup for {name}"))?;
        if let Some(current) = self.info(name) {
            let _ = self.backup_package(&current);
        }
        let manifest = self.restore_backup(dir)?;
        self.log("rollback", &format!("{name} {}", manifest.version));
        Ok(manifest)
    }

    /// Verifies every owned file exists with the recorded hash.
    pub fn verify(&self) -> Vec<String> {
        let mut issues = Vec::new();
        for pkg in self.list() {
            for f in &pkg.files {
                let path = self.root.join(&f.path);
                match fs::read(&path) {
                    Ok(data) => {
                        if hex(&sha256(&data)) != f.sha256 {
                            issues.push(format!("{}: {} hash mismatch", pkg.manifest.name, f.path));
                        }
                    }
                    Err(e) => {
                        issues.push(format!("{}: {} missing ({e})", pkg.manifest.name, f.path))
                    }
                }
            }
        }
        issues
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::format::{files_tsv, signing_blob, FILES, MANIFEST, SIGNATURE};
    use crate::tar::{tar_write, TarEntry};
    use crate::{crypto::hmac_sha256, manifest::PackageKind};

    const KEY: &[u8] = b"test-key";

    fn keyring(id: &str) -> Option<Vec<u8>> {
        if id == "test" {
            Some(KEY.to_vec())
        } else {
            None
        }
    }

    /// Builds a signed package with the given manifest and payload files.
    fn package(m: &Manifest, files: &[(&str, &[u8], u32)]) -> Vec<u8> {
        let mut entries = vec![TarEntry::file(MANIFEST, m.to_toml().into_bytes(), 0o644)];
        let mut owned = Vec::new();
        for (path, data, mode) in files {
            entries.push(TarEntry::file(
                format!("payload/{path}"),
                data.to_vec(),
                *mode,
            ));
            owned.push(OwnedFile {
                path: path.to_string(),
                sha256: hex(&sha256(data)),
                mode: *mode,
            });
        }
        entries.push(TarEntry::file(FILES, files_tsv(&owned).into_bytes(), 0o644));
        let sig = hmac_sha256(KEY, &signing_blob(&entries));
        entries.push(TarEntry::file(
            SIGNATURE,
            format!("test {}\n", hex(&sig)).into_bytes(),
            0o600,
        ));
        tar_write(&entries)
    }

    fn manifest(name: &str, version: Version, kind: PackageKind) -> Manifest {
        Manifest {
            name: name.into(),
            version,
            kind,
            arch: vec!["aarch64".into()],
            depends: vec![],
            conflicts: vec![],
            description: String::new(),
        }
    }

    struct Env {
        _tmp: PathBuf,
        root: PathBuf,
        db: PathBuf,
    }

    fn env() -> Env {
        let tmp = std::env::temp_dir().join(format!(
            "nova-pkg-test-{}-{}",
            std::process::id(),
            now_secs() as u128 * 1_000_000
                + std::time::SystemTime::now()
                    .duration_since(UNIX_EPOCH)
                    .unwrap()
                    .subsec_nanos() as u128
        ));
        fs::create_dir_all(tmp.join("root")).unwrap();
        fs::create_dir_all(tmp.join("db")).unwrap();
        Env {
            root: tmp.join("root"),
            db: tmp.join("db"),
            _tmp: tmp,
        }
    }

    #[test]
    fn install_list_verify_remove_rollback() {
        let e = env();
        let mut inst = Installer::new(&e.root, &e.db);
        let m = manifest("demo-app", Version::new(1, 0, 0), PackageKind::Application);
        let blob = package(
            &m,
            &[
                ("opt/apps/demo-app/run", b"#!/bin/sh\n", 0o755),
                ("opt/apps/demo-app/data.txt", b"data", 0o644),
            ],
        );
        let r = inst.install_bytes(&blob, &keyring).unwrap();
        assert_eq!(r.outcome, Outcome::Installed);
        assert_eq!(inst.list().len(), 1);
        assert_eq!(inst.info("demo-app").unwrap().files.len(), 2);
        assert!(e.root.join("opt/apps/demo-app/run").exists());
        assert!(inst.verify().is_empty());

        // Upgrade to 2.0.0 and roll back to 1.0.0.
        let m2 = manifest("demo-app", Version::new(2, 0, 0), PackageKind::Application);
        let blob2 = package(&m2, &[("opt/apps/demo-app/run", b"v2", 0o755)]);
        let r = inst.install_bytes(&blob2, &keyring).unwrap();
        assert_eq!(
            r.outcome,
            Outcome::Upgraded {
                from: Version::new(1, 0, 0)
            }
        );
        assert_eq!(
            inst.info("demo-app").unwrap().manifest.version,
            Version::new(2, 0, 0)
        );
        let restored = inst.rollback("demo-app").unwrap();
        assert_eq!(restored.version, Version::new(1, 0, 0));
        assert_eq!(
            fs::read(e.root.join("opt/apps/demo-app/run")).unwrap(),
            b"#!/bin/sh\n"
        );

        inst.remove("demo-app", false).unwrap();
        assert!(inst.info("demo-app").is_none());
        assert!(!e.root.join("opt/apps/demo-app/run").exists());
        // Backup still allows a rollback after removal.
        inst.rollback("demo-app").unwrap();
        assert!(inst.info("demo-app").is_some());
    }

    #[test]
    fn rejects_conflicts_deps_and_arch() {
        let e = env();
        let mut inst = Installer::new(&e.root, &e.db);
        let mut a = manifest("pkg-a", Version::new(1, 0, 0), PackageKind::System);
        a.depends = vec!["missing-dep".into()];
        let blob = package(&a, &[("usr/bin/a", b"a", 0o755)]);
        assert!(inst
            .install_bytes(&blob, &keyring)
            .unwrap_err()
            .contains("missing dependency"));

        let b = manifest("pkg-b", Version::new(1, 0, 0), PackageKind::System);
        let blob = package(&b, &[("usr/bin/b", b"b", 0o755)]);
        inst.install_bytes(&blob, &keyring).unwrap();

        // Same file from another package.
        let c = manifest("pkg-c", Version::new(1, 0, 0), PackageKind::System);
        let blob = package(&c, &[("usr/bin/b", b"c", 0o755)]);
        assert!(inst
            .install_bytes(&blob, &keyring)
            .unwrap_err()
            .contains("file conflict"));

        // x86_64 manifest on an aarch64 host.
        let mut d = manifest("pkg-d", Version::new(1, 0, 0), PackageKind::System);
        d.arch = vec!["x86_64".into()];
        assert!(d.validate().is_err());
    }

    #[test]
    fn rejects_unsafe_paths_and_bad_signatures() {
        let e = env();
        let mut inst = Installer::new(&e.root, &e.db);
        let m = manifest("pkg-x", Version::new(1, 0, 0), PackageKind::System);
        let blob = package(&m, &[("usr/bin/x", b"x", 0o755)]);
        assert!(inst
            .install_bytes(&blob, &|_| Some(b"wrong".to_vec()))
            .is_err());
        assert!(inst.install_bytes(&blob, &|_| None).is_err());

        let bad = package(&m, &[("../escape", b"x", 0o644)]);
        assert!(inst
            .install_bytes(&bad, &keyring)
            .unwrap_err()
            .contains("escapes"));
        let bad = package(&m, &[("proc/sysrq-trigger", b"x", 0o644)]);
        assert!(inst
            .install_bytes(&bad, &keyring)
            .unwrap_err()
            .contains("touches"));
    }

    #[test]
    fn application_files_must_stay_in_their_directory() {
        let e = env();
        let mut inst = Installer::new(&e.root, &e.db);
        let m = manifest("my-app", Version::new(1, 0, 0), PackageKind::Application);
        let blob = package(&m, &[("usr/bin/elsewhere", b"x", 0o755)]);
        assert!(inst
            .install_bytes(&blob, &keyring)
            .unwrap_err()
            .contains("outside opt/apps/my-app/"));
    }
}
