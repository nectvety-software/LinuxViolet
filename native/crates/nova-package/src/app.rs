//! `.qeapp` application installer in Rust.
//!
//! Verifies the SDK HMAC signature and manifest, extracts into an ext4
//! staging directory, writes the shell's `app.conf`/`run.sh` and installer
//! metadata, and swaps atomically like the shell installer did. App-private
//! `data/` survives updates. No Alpine tools (`unzip`, `sha256sum`) are used.

use std::fs;
use std::path::{Path, PathBuf};

use crate::crypto::{hex, sha256};
use crate::json::{self, Json};
use crate::manifest::arch_supported;
use crate::zip::{Zip, DEV_KEY, SIG_HEADER};

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AppManifest {
    pub id: String,
    pub name: String,
    pub version: String,
    pub abi_version: u32,
    pub entry: String,
    pub icon: Option<String>,
    pub architecture: Vec<String>,
    pub permissions: Vec<String>,
    pub publisher: Option<String>,
}

fn string_list(j: &Json, key: &str) -> Vec<String> {
    j.get(key)
        .and_then(Json::as_array)
        .map(|a| {
            a.iter()
                .filter_map(Json::as_str)
                .map(str::to_string)
                .collect()
        })
        .unwrap_or_default()
}

impl AppManifest {
    pub fn from_json(text: &str) -> Result<Self, String> {
        let j = json::parse(text)?;
        let get = |k: &str| j.get(k).and_then(Json::as_str).map(str::to_string);
        let id = get("id").ok_or("manifest.id is required")?;
        if id.is_empty()
            || !id.chars().all(|c| {
                c.is_ascii_lowercase() || c.is_ascii_digit() || c == '.' || c == '-' || c == '_'
            })
        {
            return Err(format!("invalid app id: {id:?}"));
        }
        Ok(AppManifest {
            id,
            name: get("name").ok_or("manifest.name is required")?,
            version: get("version").ok_or("manifest.version is required")?,
            abi_version: j.get("abi_version").and_then(Json::as_u64).unwrap_or(0) as u32,
            entry: get("entry").ok_or("manifest.entry is required")?,
            icon: get("icon"),
            architecture: string_list(&j, "architecture"),
            permissions: string_list(&j, "permissions"),
            publisher: get("publisher"),
        })
    }

    pub fn validate(&self) -> Result<(), String> {
        if self.abi_version < 2 || self.abi_version > 12 {
            return Err(format!("unsupported abi_version {}", self.abi_version));
        }
        if !self.architecture.iter().any(|a| arch_supported(a)) {
            return Err(format!("unsupported architecture {:?}", self.architecture));
        }
        if self.entry.is_empty() || self.entry.starts_with('/') || self.entry.contains("..") {
            return Err("unsafe entry path".into());
        }
        Ok(())
    }
}

#[derive(Debug, Clone)]
pub struct InstalledApp {
    pub manifest: AppManifest,
    pub dir: PathBuf,
    pub system: bool,
}

#[derive(Debug, Clone)]
pub struct AppInstallReport {
    pub manifest: AppManifest,
    pub updated: bool,
    pub files: usize,
}

#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct PublisherSignature {
    pub signed: bool,
    pub key_id: String,
    pub name: String,
    pub fingerprint: String,
    pub trusted: bool,
}

fn meta_value(text: &str, key: &str) -> Option<String> {
    text.lines()
        .find_map(|l| l.strip_prefix(&format!("{key}=")).map(str::to_string))
}

fn read_meta(dir: &Path) -> Option<(AppManifest, bool)> {
    let text = fs::read_to_string(dir.join(".qeaf-install")).ok()?;
    let manifest_text = fs::read_to_string(dir.join("manifest.json")).ok()?;
    let manifest = AppManifest::from_json(&manifest_text).ok()?;
    let system = meta_value(&text, "system").as_deref() == Some("1");
    Some((manifest, system))
}

fn version_cmp(a: &str, b: &str) -> std::cmp::Ordering {
    let pa: Vec<u64> = a.split('.').map(|x| x.parse().unwrap_or(0)).collect();
    let pb: Vec<u64> = b.split('.').map(|x| x.parse().unwrap_or(0)).collect();
    for i in 0..3 {
        match pa.get(i).unwrap_or(&0).cmp(pb.get(i).unwrap_or(&0)) {
            std::cmp::Ordering::Equal => {}
            other => return other,
        }
    }
    std::cmp::Ordering::Equal
}

pub struct AppInstaller {
    root: PathBuf,
}

impl AppInstaller {
    pub fn new(root: impl Into<PathBuf>) -> Self {
        AppInstaller { root: root.into() }
    }

    fn apps_dir(&self) -> PathBuf {
        self.root.join("opt/apps")
    }

    pub fn list(&self) -> Vec<InstalledApp> {
        let mut out = Vec::new();
        if let Ok(entries) = fs::read_dir(self.apps_dir()) {
            for e in entries.filter_map(Result::ok) {
                let dir = e.path();
                if !dir.is_dir() {
                    continue;
                }
                let id = dir
                    .file_name()
                    .unwrap_or_default()
                    .to_string_lossy()
                    .into_owned();
                if let Some(app) = self.info(&id) {
                    out.push(app);
                }
            }
        }
        out.sort_by(|a, b| a.manifest.id.cmp(&b.manifest.id));
        out
    }

    pub fn info(&self, id: &str) -> Option<InstalledApp> {
        let dir = self.apps_dir().join(id);
        let (manifest, system) = read_meta(&dir)?;
        Some(InstalledApp {
            manifest,
            dir,
            system,
        })
    }

    /// Installs or updates a `.qeapp`; returns the extracted manifest.
    pub fn install(
        &self,
        package: &Path,
        allow_downgrade: bool,
    ) -> Result<AppInstallReport, String> {
        self.install_with_publisher(package, allow_downgrade, &PublisherSignature::default())
    }

    pub fn install_with_publisher(
        &self,
        package: &Path,
        allow_downgrade: bool,
        publisher: &PublisherSignature,
    ) -> Result<AppInstallReport, String> {
        let data = fs::read(package).map_err(|e| format!("{}: {e}", package.display()))?;
        let zip = Zip::read(&data)?;
        zip.verify_signature(DEV_KEY, SIG_HEADER)?;
        let manifest_entry = zip
            .find("manifest.json")
            .ok_or("package has no manifest.json")?;
        let manifest_text = String::from_utf8(zip.read_entry(manifest_entry)?)
            .map_err(|_| "manifest.json is not UTF-8")?;
        let manifest = AppManifest::from_json(&manifest_text)?;
        manifest.validate()?;
        if zip.find(&manifest.entry).is_none() {
            return Err(format!("entry not in package: {}", manifest.entry));
        }
        if let Some(icon) = &manifest.icon {
            if zip.find(icon).is_none() {
                return Err(format!("icon not in package: {icon}"));
            }
        }

        let dest = self.apps_dir().join(&manifest.id);
        let old = self.info(&manifest.id);
        if let Some(old) = &old {
            if !allow_downgrade
                && version_cmp(&manifest.version, &old.manifest.version) == std::cmp::Ordering::Less
            {
                return Err(format!(
                    "version downgrade {} -> {} (use --allow-downgrade)",
                    old.manifest.version, manifest.version
                ));
            }
            let old_fingerprint = fs::read_to_string(dest.join(".qeaf-install"))
                .ok()
                .and_then(|text| meta_value(&text, "publisher_fingerprint"))
                .unwrap_or_default();
            if !old_fingerprint.is_empty()
                && (!publisher.signed || publisher.fingerprint != old_fingerprint)
            {
                return Err("publisher signature does not match the installed application".into());
            }
        }

        let staging = self
            .root
            .join(format!("opt/state/.qeaf-rs-inst.{}", std::process::id()));
        let _ = fs::remove_dir_all(&staging);
        fs::create_dir_all(&staging).map_err(|e| e.to_string())?;
        let mut files = 0usize;
        for e in &zip.entries {
            if e.name == "SIGNATURE" || e.name.ends_with('/') {
                continue;
            }
            let rel = Path::new(&e.name);
            if rel.is_absolute() || e.name.contains("..") || e.name.contains('\\') {
                let _ = fs::remove_dir_all(&staging);
                return Err(format!("unsafe entry: {}", e.name));
            }
            let target = staging.join(rel);
            if let Some(parent) = target.parent() {
                fs::create_dir_all(parent).map_err(|e| e.to_string())?;
            }
            let body = zip.read_entry(e)?;
            fs::write(&target, &body).map_err(|e| format!("{}: {e}", target.display()))?;
            files += 1;
        }

        let run_sh = "#!/bin/sh\nexec /usr/bin/qeaf-run \"${0%/*}\"\n";
        fs::write(staging.join("run.sh"), run_sh).map_err(|e| e.to_string())?;
        fs::set_permissions(
            staging.join("run.sh"),
            std::os::unix::fs::PermissionsExt::from_mode(0o755),
        )
        .map_err(|e| e.to_string())?;
        let icon_name = manifest
            .icon
            .as_deref()
            .and_then(|p| Path::new(p).file_name())
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_default();
        let first = manifest.name.chars().next().unwrap_or('A');
        fs::write(
            staging.join("app.conf"),
            format!(
                "NAME={}\nEXEC=run.sh\nICON={}\nVERSION={}\n",
                manifest.name, first, manifest.version
            ),
        )
        .map_err(|e| e.to_string())?;
        let now = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_secs())
            .unwrap_or(0);
        let installer = std::env::var("QEAF_INSTALLER")
            .unwrap_or_else(|_| "nova-app-rs".into())
            .replace(['\n', '\r'], " ");
        let system_marker = if installer == "preload" {
            "system=1\n"
        } else {
            ""
        };
        fs::write(
            staging.join(".qeaf-install"),
            format!(
                "format_version=1\nid={}\nname={}\nversion={}\nentry={}\nabi={}\narch={}\nsigned=1\nsignature=hmac-sha256\npublisher_signed={}\npublisher_key_id={}\npublisher_name={}\npublisher_fingerprint={}\npublisher_trusted={}\npermissions={}\npackage_sha256={}\ninstalled_at={}\ninstaller={}\n{}icon_entry={}\n",
                manifest.id,
                manifest.name,
                manifest.version,
                manifest.entry,
                manifest.abi_version,
                manifest.architecture.join(","),
                publisher.signed as u8,
                publisher.key_id,
                publisher.name,
                publisher.fingerprint,
                publisher.trusted as u8,
                manifest.permissions.join(","),
                hex(&sha256(&data)),
                now,
                installer,
                system_marker,
                icon_name
            ),
        )
        .map_err(|e| e.to_string())?;

        fs::create_dir_all(self.apps_dir()).map_err(|e| e.to_string())?;
        let old_dir = self
            .root
            .join(format!("opt/state/.qeaf-rs-old.{}", std::process::id()));
        let _ = fs::remove_dir_all(&old_dir);
        if dest.exists() {
            fs::rename(&dest, &old_dir).map_err(|e| e.to_string())?;
        }
        if let Err(e) = fs::rename(&staging, &dest) {
            if old_dir.exists() {
                let _ = fs::rename(&old_dir, &dest);
            }
            return Err(format!("cannot move app into place: {e}"));
        }
        if old_dir.join("data").is_dir() {
            let _ = fs::remove_dir_all(dest.join("data"));
            let _ = fs::rename(old_dir.join("data"), dest.join("data"));
        }
        let _ = fs::remove_dir_all(&old_dir);

        Ok(AppInstallReport {
            updated: old.is_some(),
            files,
            manifest,
        })
    }

    pub fn remove(&self, id: &str) -> Result<(), String> {
        let app = self
            .info(id)
            .ok_or_else(|| format!("not installed: {id}"))?;
        if app.system {
            return Err(format!("{id} is a system app"));
        }
        fs::remove_dir_all(&app.dir).map_err(|e| e.to_string())?;
        let _ = fs::remove_file(self.root.join("opt/state/preload").join(id));
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn preload() -> Option<PathBuf> {
        let p = PathBuf::from(concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/../../rootfs-overlay/usr/share/qeaf/preload/vqeaf-store.qeapp"
        ));
        p.exists().then_some(p)
    }

    fn temp_root(tag: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!(
            "nova-app-{tag}-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn manifest_parsing_and_validation() {
        let text = r#"{"id":"org.vqeaf.store","name":"Store","version":"1.0.0","abi_version":9,"entry":"native/arm64/app.qen","architecture":["arm64"],"permissions":["ui.display"],"icon":"assets/icon.rgba"}"#;
        let m = AppManifest::from_json(text).unwrap();
        assert_eq!(m.id, "org.vqeaf.store");
        assert_eq!(m.abi_version, 9);
        assert_eq!(m.permissions, vec!["ui.display"]);
        m.validate().unwrap();
        let bad = AppManifest::from_json(
            r#"{"id":"Bad Id","name":"x","version":"1","abi_version":9,"entry":"a","architecture":["arm64"]}"#,
        );
        assert!(bad.is_err());
        let mut m2 = m.clone();
        m2.abi_version = 11;
        m2.validate().unwrap();
        m2.abi_version = 12;
        m2.validate().unwrap();
        m2.abi_version = 13;
        assert!(m2.validate().is_err());
        m2.abi_version = 9;
        m2.architecture = vec!["x86_64".into()];
        assert!(m2.validate().is_err());
    }

    #[test]
    fn install_list_remove_real_package() {
        let Some(pkg) = preload() else { return };
        let root = temp_root("install");
        let inst = AppInstaller::new(&root);
        let report = inst.install(&pkg, false).unwrap();
        assert_eq!(report.manifest.id, "org.vqeaf.store");
        assert!(!report.updated);
        assert!(report.files >= 4);
        let dir = root.join("opt/apps/org.vqeaf.store");
        assert!(dir.join("manifest.json").exists());
        assert!(dir.join("run.sh").exists());
        assert!(dir.join("app.conf").exists());
        assert!(dir.join("native/arm64/app.qen").exists());
        assert_eq!(inst.list().len(), 1);
        assert_eq!(
            inst.info("org.vqeaf.store").unwrap().manifest.name,
            "VQEAF Store"
        );
        // Same version reinstall is allowed.
        assert!(inst.install(&pkg, false).unwrap().updated);
        inst.remove("org.vqeaf.store").unwrap();
        assert!(inst.list().is_empty());
        let _ = fs::remove_dir_all(root);
    }

    #[test]
    fn rejects_tampered_package() {
        let Some(pkg) = preload() else { return };
        let mut data = fs::read(&pkg).unwrap();
        let pos = data
            .windows(6)
            .position(|w| w == b"QEAPP\0")
            .unwrap_or(data.len() / 2);
        data[pos] ^= 0xFF;
        let bad = std::env::temp_dir().join(format!("nova-bad-{}.qeapp", std::process::id()));
        fs::write(&bad, &data).unwrap();
        let root = temp_root("tamper");
        let inst = AppInstaller::new(&root);
        assert!(inst.install(&bad, false).is_err());
        let _ = fs::remove_file(bad);
        let _ = fs::remove_dir_all(root);
    }

    #[test]
    fn publisher_signed_app_requires_same_key_on_update() {
        let Some(pkg) = preload() else { return };
        let root = temp_root("publisher");
        let inst = AppInstaller::new(&root);
        let publisher = PublisherSignature {
            signed: true,
            key_id: "0011223344556677".into(),
            name: "Test Publisher".into(),
            fingerprint: "a".repeat(64),
            trusted: true,
        };
        inst.install_with_publisher(&pkg, false, &publisher)
            .unwrap();
        let meta = fs::read_to_string(root.join("opt/apps/org.vqeaf.store/.qeaf-install")).unwrap();
        assert!(meta.contains("publisher_signed=1\n"));
        assert!(meta.contains(&format!("publisher_fingerprint={}\n", "a".repeat(64))));
        assert!(inst
            .install(&pkg, false)
            .unwrap_err()
            .contains("publisher signature"));
        assert!(
            inst.install_with_publisher(&pkg, false, &publisher)
                .unwrap()
                .updated
        );
        let _ = fs::remove_dir_all(root);
    }

    #[test]
    fn version_compare() {
        use std::cmp::Ordering;
        assert_eq!(version_cmp("1.2.3", "1.2.3"), Ordering::Equal);
        assert_eq!(version_cmp("1.2.10", "1.2.9"), Ordering::Greater);
        assert_eq!(version_cmp("0.9", "1.0.0"), Ordering::Less);
    }
}
