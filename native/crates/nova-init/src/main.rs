//! `nova-init` - PID 1 supervisor for LinuxViolet.
//!
//! Phase C implements the real init core in a safe, testable way:
//! API filesystem mounts, dependency-ordered services, restart policy with
//! backoff, `SIGCHLD`/orphan reaping, orderly shutdown and a recovery hook.
//! It still refuses to become the device's PID 1 by default: the current
//! Alpine `/init` stays in place until the `nova-native` initramfs boots in a
//! later phase.
//!
//! Modes:
//!   nova-init --check [--config PATH]   read-only diagnostics
//!   nova-init --test ...               supervise as a normal process and
//!                                      exit after --exit-after MS
//!   nova-init --allow-pid1 ...         real PID 1 (mounts, power off on exit)

mod bootlog;
mod fb;
mod hardening;
mod hardware;
mod mount;
mod signals;
mod supervisor;
mod usb;

use std::time::Duration;

use nova_config::Config;
use nova_logging::{Level, Logger};
use supervisor::Supervisor;

const DEFAULT_CONFIG: &str = "/etc/nova/init.toml";

struct Options {
    check: bool,
    test: bool,
    allow_pid1: bool,
    no_mount: bool,
    force_mount: bool,
    config: String,
    exit_after: Option<Duration>,
}

fn usage() -> &'static str {
    "nova-init 0.1.0\n\
     usage: nova-init [--check] [--test] [--exit-after MS] [--config PATH]\n\
     \n\
     --check           print read-only diagnostics and exit\n\
     --test            supervise as a normal process (no PID 1 duties)\n\
     --exit-after MS  stop the test supervisor after MS milliseconds\n\
     --config PATH     init config (default /etc/nova/init.toml)\n\
     --no-mount        skip API filesystem mounts\n\
     --mount           mount even outside PID 1 (use a mount namespace)\n\
     --allow-pid1      permit real PID 1 mode\n"
}

fn parse_args() -> Result<Options, String> {
    let mut o = Options {
        check: false,
        test: false,
        allow_pid1: false,
        no_mount: false,
        force_mount: false,
        config: DEFAULT_CONFIG.to_string(),
        exit_after: None,
    };
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--check" => o.check = true,
            "--test" => o.test = true,
            "--allow-pid1" => o.allow_pid1 = true,
            "--no-mount" => o.no_mount = true,
            "--mount" => o.force_mount = true,
            "--config" => {
                i += 1;
                o.config = args.get(i).ok_or("--config needs a path")?.clone();
            }
            "--exit-after" => {
                i += 1;
                let ms: u64 = args
                    .get(i)
                    .ok_or("--exit-after needs milliseconds")?
                    .parse()
                    .map_err(|_| "--exit-after: not a number")?;
                o.exit_after = Some(Duration::from_millis(ms));
            }
            "--version" | "-V" => {
                println!("nova-init {}", env!("CARGO_PKG_VERSION"));
                std::process::exit(0);
            }
            "--help" | "-h" => {
                print!("{}", usage());
                std::process::exit(0);
            }
            other => return Err(format!("unknown argument: {other}")),
        }
        i += 1;
    }
    Ok(o)
}

fn check(config: &str) -> i32 {
    let logger = Logger::new(Level::Info);
    logger.info("nova-init --check (read-only)");
    println!("pid={}", std::process::id());
    println!("pid1={}", nova_process::is_pid1());
    println!(
        "proc={}",
        std::path::Path::new("/proc/self/mountinfo").exists()
    );
    println!("sys={}", std::path::Path::new("/sys").exists());
    println!("dev={}", std::path::Path::new("/dev").exists());
    match nova_mount::mountinfo() {
        Ok(m) => println!("mounts={}", m.len()),
        Err(e) => println!("mounts=error({e})"),
    }
    match Config::load(config) {
        Ok(c) => {
            println!("config={config}");
            for key in ["logging.level", "init.hostname", "init.recovery"] {
                if let Some((section, name)) = key.split_once('.') {
                    if let Some(v) = c.get(section, name) {
                        println!("{key}={v}");
                    }
                }
            }
            match supervisor::load_specs(&c) {
                Ok(specs) => {
                    println!("services={}", specs.len());
                    match supervisor::order(&specs) {
                        Ok(order) => println!(
                            "order={:?}",
                            order
                                .iter()
                                .map(|&i| specs[i].name.clone())
                                .collect::<Vec<_>>()
                        ),
                        Err(e) => println!("order=error({e})"),
                    }
                }
                Err(e) => println!("services=error({e})"),
            }
        }
        Err(e) => println!("config=absent({e})"),
    }
    match nova_process::cmdline(std::process::id()) {
        Ok(argv) => println!("argv={argv:?}"),
        Err(e) => println!("argv=error({e})"),
    }
    0
}

fn set_hostname(name: &str, logger: &Logger) {
    let Ok(c) = std::ffi::CString::new(name) else {
        logger.warn("hostname contains NUL, ignored");
        return;
    };
    // SAFETY: valid C string; the kernel copies the name.
    let rc = unsafe { libc::sethostname(c.as_ptr(), name.len()) };
    if rc == 0 {
        logger.info(&format!("hostname={name}"));
    } else {
        logger.warn(&format!(
            "sethostname failed: {}",
            std::io::Error::last_os_error()
        ));
    }
}

fn run(o: Options, pid1: bool) -> Result<i32, String> {
    let cfg = Config::load(&o.config).map_err(|e| format!("{}: {e}", o.config))?;
    let level = cfg
        .get("logging", "level")
        .and_then(Level::parse)
        .unwrap_or(Level::Info);
    let mut logger = match cfg.get("init", "log") {
        Some(path) => Logger::to_file(level, path).unwrap_or_else(|_| Logger::new(level)),
        None => Logger::new(level),
    };
    logger.info(&format!(
        "nova-init start pid={} pid1={pid1} test={}",
        std::process::id(),
        o.test
    ));

    let want_mount =
        !o.no_mount && cfg.get_bool("init", "mount").unwrap_or(pid1) && (pid1 || o.force_mount);
    let mut mount_failed = 0;
    if want_mount {
        mount_failed = mount::api_filesystems(&logger);
        if mount_failed > 0 {
            logger.warn(&format!("{mount_failed} API filesystem mount(s) failed"));
        }
    } else {
        logger.info("API filesystem mounts skipped");
    }

    let harden = !o.test && cfg.get_bool("init", "hardening").unwrap_or(true);
    if harden {
        let report = hardening::apply(&logger);
        if report.failed > 0 {
            logger.warn(&format!(
                "hardening: {} applied, {} skipped, {} failed",
                report.applied, report.skipped, report.failed
            ));
        } else {
            logger.info(&format!(
                "hardening: {} applied, {} skipped",
                report.applied, report.skipped
            ));
        }
    }

    /* Boot logo + terminal log, like the old nova-boot screen. */
    let boot_log_on = cfg.get_bool("init", "boot_log").unwrap_or(false);
    let mut blog = if boot_log_on {
        Some(bootlog::BootLog::open(&logger))
    } else {
        None
    };
    if let Some(b) = blog.as_mut() {
        let logo_ms = cfg
            .get_i64("init", "boot_logo_ms")
            .unwrap_or(0)
            .clamp(0, 5000) as u64;
        if logo_ms > 0 {
            b.logo();
            b.present();
            bootlog::BootLog::hold(logo_ms);
        }
        if mount_failed > 0 {
            b.warn(&format!("{mount_failed} API filesystem mount(s) failed"));
        } else {
            b.ok("mount /proc /sys /dev /dev/pts /run /tmp");
        }
    }

    if cfg.get_bool("init", "userdata").unwrap_or(false) {
        match nova_storage::mount_userdata() {
            Ok(Some(dev)) => {
                logger.info(&format!("userdata mounted at /opt ({dev})"));
                if let Some(b) = blog.as_mut() {
                    b.ok(&format!("userdata /opt ({dev})"));
                }
                match logger.set_file("/opt/state/nova-init.log") {
                    Ok(()) => logger.info("boot log now persisted on /opt"),
                    Err(e) => logger.warn(&format!("cannot persist boot log: {e}")),
                }
            }
            Ok(None) => {
                logger.info("userdata already mounted at /opt");
                if let Some(b) = blog.as_mut() {
                    b.info("userdata already mounted");
                }
            }
            Err(e) => {
                logger.warn(&format!("userdata mount failed: {e}"));
                if let Some(b) = blog.as_mut() {
                    b.fail(&format!("userdata: {e}"));
                }
            }
        }
    }

    if let Ok(tz) = std::fs::read_to_string("/opt/state/tz") {
        let tz = tz.trim();
        if !tz.is_empty() {
            std::env::set_var("TZ", tz);
            logger.info(&format!("timezone TZ={tz}"));
        }
    }

    if let Some(host) = cfg.get("init", "hostname") {
        if !host.is_empty() {
            set_hostname(host, &logger);
        }
    }

    if cfg.get_bool("init", "splash").unwrap_or(false) && !boot_log_on {
        fb::splash(
            if mount_failed > 0 {
                fb::Status::Degraded
            } else {
                fb::Status::Running
            },
            &logger,
        );
    }
    if cfg.get_bool("init", "usb_console").unwrap_or(false) {
        let configured = cfg
            .get("init", "usb_mode")
            .and_then(nova_device::usb::UsbMode::parse)
            .unwrap_or(nova_device::usb::UsbMode::Tether);
        // Userdata is already mounted here: honour the mode saved by
        // `/usr/bin/usb-mode` (MTP/PTP/tether/...) like the legacy boot path.
        let mode = nova_device::usb::boot_mode(configured);
        usb::apply_mode(mode, true, &logger);
        if let Some(b) = blog.as_mut() {
            b.ok(&format!(
                "usb {} cable={}",
                mode.as_str(),
                if nova_device::usb::cable_present() {
                    "yes"
                } else {
                    "no"
                }
            ));
        }
    }
    if cfg.get_bool("init", "hardware").unwrap_or(false) {
        let lines = hardware::bringup(&logger, "/dev/mmcblk0");
        if let Some(b) = blog.as_mut() {
            for l in lines {
                match l.status {
                    hardware::Status::Ok => b.ok(&l.text),
                    hardware::Status::Warn => b.warn(&l.text),
                    hardware::Status::Info => b.info(&l.text),
                }
            }
        }
    }
    if let Some(b) = blog.as_mut() {
        for (ok, line) in bootlog::subsystem_lines() {
            if ok {
                b.ok(&line);
            } else {
                b.deferred(&line);
            }
        }
        // Driver/firmware census from the Rust HAL, like the old boot
        // terminal's driver check lines.
        if std::path::Path::new("/usr/bin/nova-drives").exists() {
            match std::process::Command::new("/usr/bin/nova-drives")
                .arg("hal")
                .output()
            {
                Ok(o) if o.status.success() => {
                    for l in String::from_utf8_lossy(&o.stdout).lines().take(30) {
                        let f: Vec<&str> = l.split('\t').collect();
                        if f.len() < 4 {
                            continue;
                        }
                        match f[2] {
                            "READY" => b.ok(&format!("{} {}", f[0], f[3])),
                            "FAILED" => b.warn(&format!("{} FAILED {}", f[0], f[3])),
                            s => b.info(&format!("{} {} {}", f[0], s, f[3])),
                        }
                    }
                }
                _ => b.info("hal: nova-drives không chạy được"),
            }
        }
        // Firmware presence, like the old boot terminal's firmware check.
        for (file, label) in [
            ("adsp.mdt", "ADSP"),
            ("modem.mdt", "modem"),
            ("cdsp.mdt", "CDSP"),
            ("wlanmdsp.mbn", "WLAN"),
            ("bdwlan.bin", "WLAN BDF"),
            ("tas2563_uCDSP.bin", "TAS2563"),
            ("a612_zap.mdt", "ZAP"),
            ("ipa_fws.mdt", "IPA"),
            ("CAMERA_ICP.elf", "Camera ICP"),
        ] {
            if std::path::Path::new(&format!("/lib/firmware/{file}")).exists() {
                b.ok(&format!("firmware {label}"));
            } else {
                b.warn(&format!("firmware {label} missing"));
            }
        }
        let qca = std::fs::read_dir("/lib/firmware/qca")
            .map(|d| d.filter_map(Result::ok).count())
            .unwrap_or(0);
        if qca > 0 {
            b.ok(&format!("firmware Bluetooth QCA ({qca} file)"));
        } else {
            b.warn("firmware Bluetooth QCA missing");
        }
    }

    // States shown in the boot terminal footer (like /run/boot-st.* of the
    // old nova-boot: mobile, wifi, firmware).
    {
        let mut modem = false;
        for i in 0..8 {
            let base = format!("/sys/bus/msm_subsys/devices/subsys{i}");
            let name = std::fs::read_to_string(format!("{base}/name")).unwrap_or_default();
            let state = std::fs::read_to_string(format!("{base}/state")).unwrap_or_default();
            if name.trim() == "modem" && state.trim() == "ONLINE" {
                modem = true;
            }
        }
        let wifi = std::path::Path::new("/sys/class/net/wlan0").exists();
        let fw = std::path::Path::new("/lib/firmware/modem.mdt").exists();
        let _ = std::fs::create_dir_all("/run");
        for (name, ok) in [("mobile", modem), ("wifi", wifi), ("fw", fw)] {
            let _ = std::fs::write(
                format!("/run/boot-st.{name}"),
                if ok { "ok\n" } else { "warn\n" },
            );
        }
    }

    signals::install().map_err(|e| format!("signal setup: {e}"))?;

    let specs = supervisor::load_specs(&cfg)?;
    let order = supervisor::order(&specs)?;
    logger.info(&format!(
        "service order: {:?}",
        order
            .iter()
            .map(|&i| specs[i].name.clone())
            .collect::<Vec<_>>()
    ));
    if let Some(b) = blog.as_mut() {
        let names = order
            .iter()
            .map(|&i| specs[i].name.clone())
            .collect::<Vec<_>>()
            .join(", ");
        b.info(&format!("services: {names}"));
        b.log_screen_animated(
            cfg.get_i64("init", "boot_log_char_ms")
                .unwrap_or(1)
                .clamp(0, 100) as u64,
            cfg.get_i64("init", "boot_log_line_ms")
                .unwrap_or(25)
                .clamp(0, 1000) as u64,
        );
        bootlog::BootLog::hold(
            cfg.get_i64("init", "boot_log_ms")
                .unwrap_or(1200)
                .clamp(0, 10000) as u64,
        );
        // The shell service takes over the panel next.
        b.handoff();
    }
    drop(blog);
    let recovery = cfg
        .get("init", "recovery")
        .filter(|s| !s.is_empty())
        .map(str::to_string);
    let timeout = Duration::from_millis(
        cfg.get_i64("init", "shutdown_timeout_ms")
            .unwrap_or(3000)
            .clamp(0, 60000) as u64,
    );
    let mut sup = Supervisor::new(logger, specs, recovery, timeout)?;
    let code = sup.run(o.exit_after);

    if pid1 && !o.test {
        // Real PID 1: the machine cannot continue without init.
        const POWER_OFF: libc::c_int = libc::RB_POWER_OFF;
        // SAFETY: reboot(2) with RB_POWER_OFF; only reached in real PID 1 mode.
        unsafe {
            libc::reboot(POWER_OFF);
        }
    }
    Ok(code)
}

fn main() {
    let o = match parse_args() {
        Ok(o) => o,
        Err(e) => {
            eprintln!("nova-init: {e}");
            eprintln!("{}", usage());
            std::process::exit(2);
        }
    };
    if o.check {
        std::process::exit(check(&o.config));
    }
    let pid1 = nova_process::is_pid1();
    let pid1_ok = o.allow_pid1
        || std::path::Path::new("/etc/nova/allow-pid1").exists()
        || std::env::var("NOVA_INIT_ALLOW_PID1").ok().as_deref() == Some("1");
    if pid1 && !pid1_ok {
        eprintln!("nova-init: refusing to take over PID 1 without --allow-pid1");
        eprintln!("(the current Alpine /init stays in place; see docs/NOVA_INIT.md)");
        std::process::exit(2);
    }
    if !pid1 && !o.test {
        eprintln!("nova-init: not PID 1; use --test to supervise as a normal process");
        std::process::exit(2);
    }
    match run(o, pid1) {
        Ok(code) => std::process::exit(code),
        Err(e) => {
            eprintln!("nova-init: {e}");
            std::process::exit(1);
        }
    }
}
