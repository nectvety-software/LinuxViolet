//! LED-class controls: torch/flashlight and vibrator.
//!
//! Under Linux the kernel driver owns the hardware; userspace only drives the
//! LED class. Torch needs both the `torch` LED brightness and the companion
//! `switch` LEDs on violet (see docs/flashlight.md).

use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::time::Duration;

pub const LED_ROOT: &str = "/sys/class/leds";

fn names(root: &Path) -> io::Result<Vec<String>> {
    let mut out = Vec::new();
    for e in fs::read_dir(root)? {
        let e = e?;
        out.push(e.file_name().to_string_lossy().into_owned());
    }
    out.sort();
    Ok(out)
}

fn find(root: &Path, needles: &[&str]) -> io::Result<Option<PathBuf>> {
    let names = names(root)?;
    for needle in needles {
        for name in &names {
            if name.to_ascii_lowercase().contains(needle) {
                return Ok(Some(root.join(name)));
            }
        }
    }
    Ok(None)
}

fn write_u32(path: &Path, value: u32) -> io::Result<()> {
    fs::write(path, format!("{value}\n"))
}

fn max_brightness(dir: &Path) -> u32 {
    fs::read_to_string(dir.join("max_brightness"))
        .ok()
        .and_then(|s| s.trim().parse().ok())
        .unwrap_or(255)
}

pub fn list_leds() -> io::Result<Vec<String>> {
    names(Path::new(LED_ROOT))
}

/// Turns the torch (and its switch companions) on or off.
pub fn set_torch_with(root: &Path, on: bool, level: Option<u32>) -> io::Result<PathBuf> {
    let torch = find(root, &["torch", "flashlight", "white"])?.ok_or_else(|| {
        io::Error::new(io::ErrorKind::NotFound, "no torch LED in /sys/class/leds")
    })?;
    let max = max_brightness(&torch);
    let value = if on { level.unwrap_or(max).min(max) } else { 0 };
    write_u32(&torch.join("brightness"), value)?;
    for name in names(root)? {
        if name.to_ascii_lowercase().contains("switch") {
            let _ = write_u32(&root.join(name).join("brightness"), if on { 1 } else { 0 });
        }
    }
    Ok(torch)
}

pub fn set_torch(on: bool, level: Option<u32>) -> io::Result<PathBuf> {
    set_torch_with(Path::new(LED_ROOT), on, level)
}

/// Fires the vibrator for `ms` milliseconds.
pub fn vibrate_with(root: &Path, ms: u32) -> io::Result<()> {
    let vib = find(root, &["vibrat", "haptic"])?
        .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, "no vibrator LED"))?;
    if vib.join("duration").exists() {
        write_u32(&vib.join("duration"), ms)?;
        write_u32(&vib.join("activate"), 1)?;
        return Ok(());
    }
    if vib.join("brightness").exists() {
        write_u32(&vib.join("brightness"), max_brightness(&vib))?;
        std::thread::sleep(Duration::from_millis(ms as u64));
        return write_u32(&vib.join("brightness"), 0);
    }
    Err(io::Error::new(
        io::ErrorKind::Unsupported,
        "vibrator has neither duration/activate nor brightness",
    ))
}

pub fn vibrate(ms: u32) -> io::Result<()> {
    vibrate_with(Path::new(LED_ROOT), ms)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fake_tree(tag: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!(
            "nova-led-{tag}-{}",
            std::process::id() as u128 * 1_000_000
                + std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .unwrap()
                    .subsec_nanos() as u128
        ));
        let _ = fs::remove_dir_all(&dir);
        dir
    }

    #[test]
    fn torch_sets_brightness_and_switch() {
        let root = fake_tree("torch");
        fs::create_dir_all(root.join("led:torch_0")).unwrap();
        fs::create_dir_all(root.join("led:switch_0")).unwrap();
        fs::write(root.join("led:torch_0/max_brightness"), "900\n").unwrap();
        fs::write(root.join("led:torch_0/brightness"), "0\n").unwrap();
        fs::write(root.join("led:switch_0/brightness"), "0\n").unwrap();
        let path = set_torch_with(&root, true, None).unwrap();
        assert_eq!(path, root.join("led:torch_0"));
        assert_eq!(
            fs::read_to_string(root.join("led:torch_0/brightness")).unwrap(),
            "900\n"
        );
        assert_eq!(
            fs::read_to_string(root.join("led:switch_0/brightness")).unwrap(),
            "1\n"
        );
        set_torch_with(&root, true, Some(100)).unwrap();
        assert_eq!(
            fs::read_to_string(root.join("led:torch_0/brightness")).unwrap(),
            "100\n"
        );
        set_torch_with(&root, false, None).unwrap();
        assert_eq!(
            fs::read_to_string(root.join("led:torch_0/brightness")).unwrap(),
            "0\n"
        );
        assert_eq!(
            fs::read_to_string(root.join("led:switch_0/brightness")).unwrap(),
            "0\n"
        );
        let _ = fs::remove_dir_all(root);
    }

    #[test]
    fn vibrator_uses_duration_activate() {
        let root = fake_tree("vib");
        fs::create_dir_all(root.join("vibrator")).unwrap();
        fs::write(root.join("vibrator/duration"), "0\n").unwrap();
        fs::write(root.join("vibrator/activate"), "0\n").unwrap();
        vibrate_with(&root, 80).unwrap();
        assert_eq!(
            fs::read_to_string(root.join("vibrator/duration")).unwrap(),
            "80\n"
        );
        assert_eq!(
            fs::read_to_string(root.join("vibrator/activate")).unwrap(),
            "1\n"
        );
        let _ = fs::remove_dir_all(root);
    }

    #[test]
    fn missing_hardware_is_a_clean_error() {
        let root = fake_tree("empty");
        fs::create_dir_all(&root).unwrap();
        assert!(set_torch_with(&root, true, None).is_err());
        assert!(vibrate_with(&root, 10).is_err());
        let _ = fs::remove_dir_all(root);
    }
}
