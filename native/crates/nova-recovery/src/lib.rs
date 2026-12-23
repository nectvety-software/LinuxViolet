//! Recovery command model.
//!
//! The current recovery UI runs shell scripts (`rootfs-overlay-recovery/
//! usr/bin/{flash-image,flash-novalinux,list-parts,restore-lineage}`). Phase B
//! only parses the same arguments into a typed command so a Rust
//! implementation can be added later without changing the UI contract.
//! Nothing here opens a block device.

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Command {
    ListParts,
    FlashImage {
        part: String,
        source: String,
        sha256: Option<String>,
        yes: bool,
    },
    FlashNovaLinux {
        sha256: Option<String>,
        yes: bool,
    },
    RestoreLineage {
        yes: bool,
    },
    Reboot,
    Help,
}

/* ---------- safe recovery helpers ----------
 * Backup/restore and integrity checks only touch explicit directories. The
 * flashing commands above stay a parsed model: this crate never opens a
 * block device. */

use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use nova_package::crypto::{hex, sha256};

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct FileRecord {
    pub path: String,
    pub sha256: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Partition {
    pub name: String,
    pub blocks: u64,
}

fn walk(dir: &Path, base: &Path, out: &mut Vec<PathBuf>) -> io::Result<()> {
    let mut items: Vec<_> = fs::read_dir(dir)?.filter_map(Result::ok).collect();
    items.sort_by_key(|e| e.file_name());
    for item in items {
        let path = item.path();
        if path.is_dir() {
            walk(&path, base, out)?;
        } else if path.is_file() {
            out.push(path.strip_prefix(base).unwrap_or(&path).to_path_buf());
        }
    }
    Ok(())
}

/// Copies every file under `src` to `dst` (same relative layout) and writes
/// `manifest.tsv` (`sha256<TAB>relative path`). Returns the file records.
pub fn backup_dir(src: &Path, dst: &Path) -> Result<Vec<FileRecord>, String> {
    if !src.is_dir() {
        return Err(format!("{}: not a directory", src.display()));
    }
    let mut rels = Vec::new();
    walk(src, src, &mut rels).map_err(|e| format!("{}: {e}", src.display()))?;
    fs::create_dir_all(dst).map_err(|e| format!("{}: {e}", dst.display()))?;
    let mut records = Vec::new();
    let mut manifest = String::new();
    for rel in rels {
        let from = src.join(&rel);
        let to = dst.join(&rel);
        if let Some(parent) = to.parent() {
            fs::create_dir_all(parent).map_err(|e| e.to_string())?;
        }
        let data = fs::read(&from).map_err(|e| format!("{}: {e}", from.display()))?;
        fs::write(&to, &data).map_err(|e| format!("{}: {e}", to.display()))?;
        let path = rel.to_string_lossy().replace('\\', "/");
        let hash = hex(&sha256(&data));
        manifest.push_str(&format!("{hash}\t{path}\n"));
        records.push(FileRecord { path, sha256: hash });
    }
    fs::write(dst.join("manifest.tsv"), manifest).map_err(|e| e.to_string())?;
    Ok(records)
}

/// Reads a backup manifest.
pub fn read_backup_manifest(backup: &Path) -> Result<Vec<FileRecord>, String> {
    let text = fs::read_to_string(backup.join("manifest.tsv"))
        .map_err(|e| format!("{}: {e}", backup.display()))?;
    let mut out = Vec::new();
    for line in text.lines() {
        let (hash, path) = line
            .split_once('\t')
            .ok_or_else(|| format!("bad backup manifest line: {line:?}"))?;
        out.push(FileRecord {
            path: path.to_string(),
            sha256: hash.to_string(),
        });
    }
    Ok(out)
}

/// Restores a backup into `dst`. Without `apply` it only reports what would
/// be restored. Hash mismatches in the backup abort the restore.
pub fn restore_dir(backup: &Path, dst: &Path, apply: bool) -> Result<Vec<String>, String> {
    let records = read_backup_manifest(backup)?;
    let mut planned = Vec::new();
    for rec in &records {
        let from = backup.join(&rec.path);
        let data = fs::read(&from).map_err(|e| format!("{}: {e}", from.display()))?;
        if hex(&sha256(&data)) != rec.sha256 {
            return Err(format!("backup file corrupted: {}", rec.path));
        }
        planned.push(rec.path.clone());
        if apply {
            let to = dst.join(&rec.path);
            if let Some(parent) = to.parent() {
                fs::create_dir_all(parent).map_err(|e| e.to_string())?;
            }
            fs::write(&to, &data).map_err(|e| format!("{}: {e}", to.display()))?;
        }
    }
    Ok(planned)
}

/// Splits one manifest line into (hash, path).
///
/// The writer emits `sha256<TAB>path`, but `sha256sum` (what the flash and build
/// scripts use) emits `sha256  path`, and a manifest copied out of a shell must
/// still verify, so whitespace separates the fields too and the binary marker
/// `*` that `sha256sum` can print is dropped.
fn split_manifest_line(line: &str) -> Option<(&str, &str)> {
    let (hash, path) = match line.split_once('\t') {
        Some(pair) => pair,
        None => {
            let mut fields = line.split_whitespace();
            let hash = fields.next()?;
            if fields.next().is_none() {
                return None;
            }
            (hash, line.rsplit_once(char::is_whitespace)?.1.trim())
        }
    };
    let path = path.trim().strip_prefix('*').unwrap_or(path.trim());
    if hash.len() == 64 && hash.chars().all(|c| c.is_ascii_hexdigit()) && !path.is_empty() {
        Some((hash, path))
    } else {
        None
    }
}

/// Compares a manifest (`sha256<TAB>path`) against `root`.
pub fn integrity_check(root: &Path, manifest: &Path) -> Vec<String> {
    let mut issues = Vec::new();
    let text = match fs::read_to_string(manifest) {
        Ok(t) => t,
        Err(e) => return vec![format!("{}: {e}", manifest.display())],
    };
    for line in text.lines() {
        let Some((hash, path)) = split_manifest_line(line) else {
            issues.push(format!("bad manifest line: {line:?}"));
            continue;
        };
        match fs::read(root.join(path)) {
            Ok(data) => {
                if hex(&sha256(&data)) != hash {
                    issues.push(format!("{path}: hash mismatch"));
                }
            }
            Err(e) => issues.push(format!("{path}: missing ({e})")),
        }
    }
    issues
}

/// Block device names from /proc/partitions (read-only).
pub fn partitions() -> io::Result<Vec<Partition>> {
    let text = fs::read_to_string("/proc/partitions")?;
    let mut out = Vec::new();
    for line in text.lines().skip(2) {
        let f: Vec<&str> = line.split_whitespace().collect();
        if f.len() != 4 {
            continue;
        }
        if let Ok(blocks) = f[2].parse() {
            out.push(Partition {
                name: f[3].to_string(),
                blocks,
            });
        }
    }
    Ok(out)
}

/// Appends one timestamped line to a recovery log (creates parent dirs).
pub fn log_recovery(path: &Path, message: &str) {
    use std::io::Write;
    if let Some(parent) = path.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    if let Ok(mut f) = fs::OpenOptions::new().create(true).append(true).open(path) {
        let _ = writeln!(f, "{ts} {message}");
    }
}

fn is_sha(s: &str) -> bool {
    s.len() == 64 && s.chars().all(|c| c.is_ascii_hexdigit())
}

pub fn parse(args: &[String]) -> Result<Command, String> {
    let mut it = args.iter();
    let Some(cmd) = it.next() else {
        return Ok(Command::Help);
    };
    match cmd.as_str() {
        "list-parts" => Ok(Command::ListParts),
        "reboot" => Ok(Command::Reboot),
        "help" | "-h" | "--help" => Ok(Command::Help),
        "flash-image" => {
            let part = it.next().ok_or("flash-image: missing partition")?;
            let source = it.next().ok_or("flash-image: missing source")?;
            let mut sha = None;
            let mut yes = false;
            for a in it {
                match a.as_str() {
                    "-y" => yes = true,
                    s if is_sha(s) => sha = Some(s.to_string()),
                    s => return Err(format!("flash-image: unknown argument {s}")),
                }
            }
            Ok(Command::FlashImage {
                part: part.clone(),
                source: source.clone(),
                sha256: sha,
                yes,
            })
        }
        "flash-novalinux" => {
            let mut sha = None;
            let mut yes = false;
            for a in it {
                match a.as_str() {
                    "-y" => yes = true,
                    s if is_sha(s) => sha = Some(s.to_string()),
                    s => return Err(format!("flash-novalinux: unknown argument {s}")),
                }
            }
            Ok(Command::FlashNovaLinux { sha256: sha, yes })
        }
        "restore-lineage" => {
            let mut yes = false;
            for a in it {
                match a.as_str() {
                    "-y" => yes = true,
                    s => return Err(format!("restore-lineage: unknown argument {s}")),
                }
            }
            Ok(Command::RestoreLineage { yes })
        }
        other => Err(format!("unknown command: {other}")),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn v(args: &[&str]) -> Vec<String> {
        args.iter().map(|s| s.to_string()).collect()
    }

    #[test]
    fn manifest_lines_accept_tab_and_sha256sum_spacing() {
        let sha = "a".repeat(64);
        let tab = format!("{sha}	etc/a.conf");
        assert_eq!(split_manifest_line(&tab), Some((sha.as_str(), "etc/a.conf")));
        let spaced = format!("{sha}  etc/a.conf");
        assert_eq!(split_manifest_line(&spaced), Some((sha.as_str(), "etc/a.conf")));
        let binary = format!("{sha} *etc/a.conf");
        assert_eq!(split_manifest_line(&binary), Some((sha.as_str(), "etc/a.conf")));
        assert_eq!(split_manifest_line("not a manifest line"), None);
        assert_eq!(split_manifest_line(&format!("{sha}")), None);
    }

    #[test]
    fn parses_current_recovery_commands() {
        assert_eq!(parse(&v(&["list-parts"])), Ok(Command::ListParts));
        assert_eq!(parse(&v(&["reboot"])), Ok(Command::Reboot));
        let sha = "a".repeat(64);
        let cmd = parse(&v(&["flash-image", "boot", "/tmp/boot.img", &sha, "-y"])).unwrap();
        assert_eq!(
            cmd,
            Command::FlashImage {
                part: "boot".into(),
                source: "/tmp/boot.img".into(),
                sha256: Some(sha),
                yes: true,
            }
        );
        assert_eq!(
            parse(&v(&["restore-lineage", "-y"])),
            Ok(Command::RestoreLineage { yes: true })
        );
    }

    #[test]
    fn rejects_bad_arguments() {
        assert!(parse(&v(&["flash-image", "boot"])).is_err());
        assert!(parse(&v(&["flash-image", "boot", "x", "nothex"])).is_err());
        assert!(parse(&v(&["nope"])).is_err());
        assert_eq!(parse(&[]), Ok(Command::Help));
    }

    fn temp_dir(tag: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!(
            "nova-recovery-{tag}-{}-{}",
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
    fn backup_restore_and_integrity() {
        let base = temp_dir("backup");
        let src = base.join("state");
        fs::create_dir_all(src.join("sub")).unwrap();
        fs::write(src.join("a.conf"), b"alpha").unwrap();
        fs::write(src.join("sub/b.txt"), b"beta").unwrap();
        let backup = base.join("backup");
        let records = backup_dir(&src, &backup).unwrap();
        assert_eq!(records.len(), 2);
        assert!(backup.join("manifest.tsv").exists());

        let dst = base.join("restore");
        let planned = restore_dir(&backup, &dst, false).unwrap();
        assert_eq!(planned.len(), 2);
        assert!(!dst.exists());
        restore_dir(&backup, &dst, true).unwrap();
        assert_eq!(fs::read(dst.join("a.conf")).unwrap(), b"alpha");
        assert_eq!(fs::read(dst.join("sub/b.txt")).unwrap(), b"beta");

        // Corrupt a backup file: restore must refuse.
        fs::write(backup.join("a.conf"), b"tampered").unwrap();
        assert!(restore_dir(&backup, &dst, true).is_err());

        // Integrity is checked against the manifest, not the backup copy.
        fs::write(dst.join("a.conf"), b"changed").unwrap();
        let issues = integrity_check(&dst, &backup.join("manifest.tsv"));
        assert!(!issues.is_empty());
        fs::write(dst.join("a.conf"), b"alpha").unwrap();
        let issues = integrity_check(&dst, &backup.join("manifest.tsv"));
        assert_eq!(issues.len(), 0, "{issues:?}");
        let _ = fs::remove_dir_all(base);
    }

    #[test]
    fn partitions_are_readable() {
        let parts = partitions().unwrap();
        assert!(!parts.is_empty());
    }
}
