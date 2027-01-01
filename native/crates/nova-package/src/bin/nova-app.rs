//! `nova-app` - install/list/remove `.vqg` applications (Rust port of the
//! old `qeaf-install` shell tool; `.vqg` is the only supported format).

use std::path::PathBuf;

use nova_package::AppInstaller;
use nova_package::zip::{Zip, DEV_KEY, SIG_HEADER};

fn usage() -> &'static str {
    "nova-app 0.1.0\n\
     usage: nova-app [--root R] <command>\n\
     \n\
       install FILE [--allow-downgrade]  install or update a .vqg\n\
       remove ID                         uninstall an application\n\
       list                              installed applications\n\
       info ID                           metadata of one application\n\
       verify FILE                       check signature and manifest only\n"
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mut root = PathBuf::from("/");
    let mut rest: Vec<String> = Vec::new();
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--root" => {
                i += 1;
                match args.get(i) {
                    Some(p) => root = p.into(),
                    None => {
                        eprintln!("nova-app: --root needs a path");
                        std::process::exit(2);
                    }
                }
            }
            "--version" | "-V" => {
                println!("nova-app {}", env!("CARGO_PKG_VERSION"));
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
    let installer = AppInstaller::new(&root);
    let result: Result<(), String> = (|| {
        match rest[0].as_str() {
            "install" => {
                let path = rest.get(1).ok_or("install needs a .vqg file")?;
                let allow = rest.iter().any(|a| a == "--allow-downgrade");
                let r = installer.install(std::path::Path::new(path), allow)?;
                println!(
                    "{} {} {} files={}",
                    if r.updated { "updated" } else { "installed" },
                    r.manifest.id,
                    r.manifest.version,
                    r.files
                );
            }
            "remove" => {
                let id = rest.get(1).ok_or("remove needs an app id")?;
                installer.remove(id)?;
                println!("removed {id}");
            }
            "list" => {
                for app in installer.list() {
                    println!(
                        "{:<28} {:<10} {:<12} {}",
                        app.manifest.id,
                        app.manifest.version,
                        if app.system { "system" } else { "user" },
                        app.manifest.name
                    );
                }
            }
            "info" => {
                let id = rest.get(1).ok_or("info needs an app id")?;
                let app = installer.info(id).ok_or_else(|| format!("not installed: {id}"))?;
                let m = &app.manifest;
                println!("id={}", m.id);
                println!("name={}", m.name);
                println!("version={}", m.version);
                println!("abi={}", m.abi_version);
                println!("entry={}", m.entry);
                println!("arch={:?}", m.architecture);
                println!("permissions={:?}", m.permissions);
                println!("publisher={}", m.publisher.as_deref().unwrap_or("-"));
                println!("dir={}", app.dir.display());
                println!("system={}", app.system);
            }
            "verify" => {
                let path = rest.get(1).ok_or("verify needs a .vqg file")?;
                let data = std::fs::read(path).map_err(|e| format!("{path}: {e}"))?;
                let zip = Zip::read(&data)?;
                zip.verify_signature(DEV_KEY, SIG_HEADER)?;
                let entry = zip.find("manifest.json").ok_or("manifest.json missing")?;
                let manifest =
                    nova_package::AppManifest::from_json(&String::from_utf8_lossy(
                        &zip.read_entry(entry)?,
                    ))?;
                manifest.validate()?;
                println!(
                    "ok {} {} abi={} entries={}",
                    manifest.id,
                    manifest.version,
                    manifest.abi_version,
                    zip.entries.len()
                );
            }
            other => return Err(format!("unknown command: {other}")),
        }
        Ok(())
    })();
    if let Err(e) = result {
        eprintln!("nova-app: {e}");
        std::process::exit(1);
    }
}
