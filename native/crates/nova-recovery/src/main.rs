//! `nova-recovery` - safe recovery helpers for NovaLinux.
//!
//! Read-only by default: backup/restore/integrity work on explicit paths and
//! the flashing command model is only parsed, never executed here.

use std::path::PathBuf;

use nova_recovery::{
    backup_dir, integrity_check, log_recovery, parse, partitions, restore_dir, Command,
};

fn usage() -> &'static str {
    "nova-recovery 0.1.0\n\
     usage: nova-recovery <command>\n\
     \n\
       list-parts                     block partitions from /proc/partitions\n\
       backup --from DIR --to DIR     copy a config tree + sha256 manifest\n\
       restore BACKUP --to DIR [--apply]\n\
                                      verify (and with --apply write) a backup\n\
       verify --root DIR --manifest FILE\n\
                                      compare a sha256 manifest to DIR\n\
       log MESSAGE [--file PATH]      append to the recovery log\n\
       plan <recovery args...>        parse the existing recovery command\n"
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.is_empty() {
        print!("{}", usage());
        return;
    }
    let result: Result<(), String> = (|| {
        match args[0].as_str() {
            "list-parts" => {
                for p in partitions().map_err(|e| e.to_string())? {
                    println!("{} {}", p.name, p.blocks);
                }
            }
            "backup" => {
                let mut from = PathBuf::from("/opt/state");
                let mut to = PathBuf::from("/opt/backups/nova-recovery");
                let mut i = 1;
                while i < args.len() {
                    match args[i].as_str() {
                        "--from" => {
                            i += 1;
                            from = args.get(i).ok_or("--from needs a path")?.into();
                        }
                        "--to" => {
                            i += 1;
                            to = args.get(i).ok_or("--to needs a path")?.into();
                        }
                        other => return Err(format!("backup: unknown argument {other}")),
                    }
                    i += 1;
                }
                let records = backup_dir(&from, &to)?;
                println!(
                    "backed up {} file(s) from {} to {}",
                    records.len(),
                    from.display(),
                    to.display()
                );
            }
            "restore" => {
                let backup = args.get(1).ok_or("restore needs a backup directory")?;
                let mut to = PathBuf::from("/");
                let mut apply = false;
                let mut i = 2;
                while i < args.len() {
                    match args[i].as_str() {
                        "--to" => {
                            i += 1;
                            to = args.get(i).ok_or("--to needs a path")?.into();
                        }
                        "--apply" => apply = true,
                        other => return Err(format!("restore: unknown argument {other}")),
                    }
                    i += 1;
                }
                let planned = restore_dir(PathBuf::from(backup).as_path(), &to, apply)?;
                println!(
                    "{} {} file(s) to {}",
                    if apply { "restored" } else { "would restore" },
                    planned.len(),
                    to.display()
                );
            }
            "verify" => {
                let mut root = PathBuf::from("/");
                let mut manifest: Option<PathBuf> = None;
                let mut i = 1;
                while i < args.len() {
                    match args[i].as_str() {
                        "--root" => {
                            i += 1;
                            root = args.get(i).ok_or("--root needs a path")?.into();
                        }
                        "--manifest" => {
                            i += 1;
                            manifest = Some(args.get(i).ok_or("--manifest needs a path")?.into());
                        }
                        other => return Err(format!("verify: unknown argument {other}")),
                    }
                    i += 1;
                }
                let manifest = manifest.ok_or("verify needs --manifest FILE")?;
                let issues = integrity_check(&root, &manifest);
                if issues.is_empty() {
                    println!("integrity OK");
                } else {
                    for issue in &issues {
                        println!("BAD {issue}");
                    }
                    return Err(format!("{} issue(s)", issues.len()));
                }
            }
            "log" => {
                let mut message = String::new();
                let mut file = PathBuf::from("/opt/state/recovery.log");
                let mut i = 1;
                while i < args.len() {
                    if args[i] == "--file" {
                        i += 1;
                        file = args.get(i).ok_or("--file needs a path")?.into();
                    } else {
                        if !message.is_empty() {
                            message.push(' ');
                        }
                        message.push_str(&args[i]);
                    }
                    i += 1;
                }
                log_recovery(&file, &message);
                println!("logged to {}", file.display());
            }
            "plan" => {
                let rest: Vec<String> = args[1..].to_vec();
                match parse(&rest)? {
                    Command::Help => print!("{}", usage()),
                    other => println!("{other:?}"),
                }
            }
            other => return Err(format!("unknown command: {other}")),
        }
        Ok(())
    })();
    if let Err(e) = result {
        eprintln!("nova-recovery: {e}");
        std::process::exit(1);
    }
}
