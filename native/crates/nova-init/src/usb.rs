//! USB gadget setup for the native initramfs.
//!
//! Creates a configfs ACM (serial) function so the phone exposes a COM port
//! to the PC. This is kernel/configfs configuration only - no driver is
//! rewritten - and it gives the native initramfs an observable console.

use std::fs;
use std::io;
use std::path::Path;

use nova_logging::Logger;

const GADGET: &str = "/sys/kernel/config/usb_gadget/nova";

fn put(path: &Path, value: &str) -> io::Result<()> {
    fs::write(path, value)
}

fn put_num(path: &Path, value: &str) -> io::Result<()> {
    fs::write(path, format!("{value}\n"))
}

/// Creates the ACM gadget on first call; subsequent calls are no-ops.
pub fn acm_console(logger: &Logger) -> io::Result<()> {
    if Path::new(GADGET).exists() {
        logger.info("usb acm gadget already present");
        return Ok(());
    }
    if !nova_mount::is_mounted("/sys/kernel/config") {
        nova_mount::mount("none", "/sys/kernel/config", "configfs", 0, None)?;
    }
    let g = Path::new(GADGET);
    fs::create_dir_all(g)?;
    put_num(&g.join("idVendor"), "0x1d6b")?;
    put_num(&g.join("idProduct"), "0x0104")?;
    put_num(&g.join("bcdDevice"), "0x0100")?;
    put_num(&g.join("bcdUSB"), "0x0200")?;
    let s = g.join("strings/0x409");
    fs::create_dir_all(&s)?;
    put(&s.join("serialnumber"), "NovaLinux-native")?;
    put(&s.join("manufacturer"), "NovaLinux")?;
    put(&s.join("product"), "NovaLinux native console")?;
    let c = g.join("configs/c.1");
    fs::create_dir_all(&c)?;
    let cs = c.join("strings/0x409");
    fs::create_dir_all(&cs)?;
    put(&cs.join("configuration"), "NovaLinux")?;
    let f = g.join("functions/acm.usb0");
    fs::create_dir_all(&f)?;
    let link = c.join("acm.usb0");
    if !link.exists() {
        std::os::unix::fs::symlink(&f, &link)?;
    }
    let udc = fs::read_dir("/sys/class/udc")?
        .filter_map(Result::ok)
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .next();
    match udc {
        Some(udc) => {
            put_num(&g.join("UDC"), &udc)?;
            logger.info(&format!("usb acm console ready (UDC {udc})"));
        }
        None => logger.warn("usb acm: no UDC available"),
    }
    Ok(())
}
