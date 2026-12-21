//! `nova-pkg` - package manager CLI for `.nvpkg` files.
//!
//! All paths are explicit: `--root` (payload root), `--db` (package database)
//! and `--keyring` (trusted HMAC keys). Nothing defaults to touching the
//! running system except the standard device locations when the flags are
//! omitted on the device.

use std::path::{Path, PathBuf};

use nova_package::crypto::unhex;
use nova_package::{Installer, Package};

fn usage() -> &'static str {
    "nova-pkg 0.1.0\n\
     usage: nova-pkg [--root R] [--db D] [--keyring K] <command>\n\
     \n\
     commands:\n\
       install FILE          install or upgrade a signed .nvpkg\n\
       upgrade FILE          same as install (version must increase)\n\
       remove NAME [--purge] remove a package (files are backed up)\n\
       rollback NAME         restore the last backup of NAME\n\
       list                  installed packages\n\
       info NAME             manifest of an installed package\n\
       verify                check every owned file against its hash\n\
       inspect FILE          print a package manifest and file list\n\
       build DIR -o FILE [--key HEX] [--key-id ID]\n\
                             pack DIR/manifest.toml + DIR/payload\n"
}

fn keyring_lookup(dir: &Path) -> impl Fn(&str) -> Option<Vec<u8>> + '_ {
    move |id: &str| {
        let text = std::fs::read_to_string(dir.join(format!("{id}.key"))).ok()?;
        unhex(text.trim())
    }
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mut root = PathBuf::from("/");
    let mut db = PathBuf::from("/opt/nova/pkg");
    let mut keyring = PathBuf::from("/etc/nova/nvpkg-keys");
    let mut arch = "aarch64".to_string();
    let mut rest: Vec<String> = Vec::new();
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--root" => {
                i += 1;
                match args.get(i) {
                    Some(p) => root = p.into(),
                    None => {
                        eprintln!("nova-pkg: --root needs a path");
                        std::process::exit(2);
                    }
                }
            }
            "--db" => {
                i += 1;
                match args.get(i) {
                    Some(p) => db = p.into(),
                    None => {
                        eprintln!("nova-pkg: --db needs a path");
                        std::process::exit(2);
                    }
                }
            }
            "--keyring" => {
                i += 1;
                match args.get(i) {
                    Some(p) => keyring = p.into(),
                    None => {
                        eprintln!("nova-pkg: --keyring needs a path");
                        std::process::exit(2);
                    }
                }
            }
            "--arch" => {
                i += 1;
                match args.get(i) {
                    Some(p) => arch = p.clone(),
                    None => {
                        eprintln!("nova-pkg: --arch needs a value");
                        std::process::exit(2);
                    }
                }
            }
            "--version" | "-V" => {
                println!("nova-pkg {}", env!("CARGO_PKG_VERSION"));
                return;
            }
            "--help" | "-h" => {
                print!("{}", usage());
                return;
            }
            other => rest.push(other.to_string()),
        }
        i += 1;
    }
    if rest.is_empty() {
        print!("{}", usage());
        return;
    }
    let mut inst = Installer::new(&root, &db);
    inst.set_arch(&arch);
    let keyring = keyring_lookup(&keyring);
    let result: Result<(), String> = (|| {
        match rest[0].as_str() {
            "install" | "upgrade" => {
                let path = rest.get(1).ok_or("install needs a package file")?;
                let r = inst.install_file(path, &keyring)?;
                println!(
                    "{:?}: {} {} files={}",
                    r.outcome, r.manifest.name, r.manifest.version, r.files
                );
            }
            "remove" => {
                let name = rest.get(1).ok_or("remove needs a package name")?;
                let purge = rest.iter().any(|a| a == "--purge");
                let v = inst.remove(name, purge)?;
                println!("removed {name} {v}");
            }
            "rollback" => {
                let name = rest.get(1).ok_or("rollback needs a package name")?;
                let m = inst.rollback(name)?;
                println!("restored {} {}", m.name, m.version);
            }
            "list" => {
                for p in inst.list() {
                    println!(
                        "{:<24} {:<8} {:<12} files={}",
                        p.manifest.name,
                        p.manifest.version.to_string(),
                        p.manifest.kind.as_str(),
                        p.files.len()
                    );
                }
            }
            "info" => {
                let name = rest.get(1).ok_or("info needs a package name")?;
                let p = inst
                    .info(name)
                    .ok_or_else(|| format!("not installed: {name}"))?;
                print!("{}", p.manifest.to_toml());
                println!("files = {}", p.files.len());
            }
            "verify" => {
                let issues = inst.verify();
                if issues.is_empty() {
                    println!("all installed files verified");
                } else {
                    for issue in &issues {
                        println!("BAD {issue}");
                    }
                    return Err(format!("{} file(s) failed verification", issues.len()));
                }
            }
            "inspect" => {
                let path = rest.get(1).ok_or("inspect needs a package file")?;
                let pkg = Package::read(path)?;
                print!("{}", pkg.manifest.to_toml());
                for f in &pkg.files {
                    println!("{:>4o} {} {}", f.mode, f.sha256, f.path);
                }
            }
            "build" => {
                let dir = rest.get(1).ok_or("build needs a directory")?;
                let mut out = None;
                let mut key_hex = std::env::var("NVPKG_KEY").unwrap_or_default();
                let mut key_id = "dev".to_string();
                let mut j = 2;
                while j < rest.len() {
                    match rest[j].as_str() {
                        "-o" | "--out" => {
                            j += 1;
                            out = rest.get(j).cloned();
                        }
                        "--key" => {
                            j += 1;
                            key_hex = rest.get(j).cloned().unwrap_or_default();
                        }
                        "--key-id" => {
                            j += 1;
                            key_id = rest.get(j).cloned().unwrap_or_default();
                        }
                        other => return Err(format!("build: unknown argument {other}")),
                    }
                    j += 1;
                }
                let out = out.ok_or("build needs -o FILE")?;
                let key = unhex(&key_hex).ok_or("--key must be hex (or set NVPKG_KEY)")?;
                let blob = nova_package::format::pack_dir(Path::new(dir), &key, &key_id)?;
                std::fs::write(&out, &blob).map_err(|e| format!("{out}: {e}"))?;
                println!("built {out} ({} bytes, key {key_id})", blob.len());
            }
            other => return Err(format!("unknown command: {other}")),
        }
        Ok(())
    })();
    if let Err(e) = result {
        eprintln!("nova-pkg: {e}");
        std::process::exit(1);
    }
}
