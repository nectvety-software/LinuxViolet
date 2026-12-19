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
}
