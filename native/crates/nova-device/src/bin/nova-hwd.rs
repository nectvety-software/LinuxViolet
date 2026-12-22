//! `nova-hwd` - userspace hardware controls over Linux interfaces.
//!
//!   nova-hwd torch on|off [level]   LED class (torch + switch companions)
//!   nova-hwd vibrate [ms]          haptics LED (duration/activate)
//!   nova-hwd ir nec <addr> <cmd>   LIRC pulse output on /dev/lirc0
//!   nova-hwd fm <MHz|status>       V4L2 radio on /dev/radio0
//!   nova-hwd leds                 list /sys/class/leds

use nova_device::fm::FmRadio;
use nova_device::ir::{nec_durations, LircSender};
use nova_device::led;

fn usage() -> &'static str {
    "nova-hwd 0.1.0\n\
     usage: nova-hwd <command>\n\
     \n\
       torch on|off [level]     torch/flashlight\n\
       vibrate [ms]            vibrator pulse (default 120)\n\
       ir nec <addr> <cmd>     send NEC frame over /dev/lirc0\n\
       fm <MHz|status>         tune or read the FM radio\n\
       leds                    list LED class devices\n\
       jack                    headset jack switches (evdev EV_SW)\n\
       sleep [suspend --yes]   power states / suspend\n"
}

fn parse_u8(v: Option<&String>) -> Result<u8, String> {
    let s = v.ok_or("missing argument")?;
    if let Some(hex) = s.strip_prefix("0x") {
        u8::from_str_radix(hex, 16)
    } else {
        s.parse()
    }
    .map_err(|_| format!("bad number: {s}"))
}

fn run(args: &[String]) -> Result<(), String> {
    match args.first().map(String::as_str) {
        Some("torch") => {
            let on = match args.get(1).map(String::as_str) {
                Some("on") => true,
                Some("off") => false,
                _ => return Err("usage: nova-hwd torch on|off [level]".into()),
            };
            let level = args.get(2).and_then(|s| s.parse().ok());
            let path = led::set_torch(on, level).map_err(|e| e.to_string())?;
            println!(
                "torch {} -> {}",
                if on { "on" } else { "off" },
                path.display()
            );
        }
        Some("vibrate") => {
            let ms: u32 = args.get(1).and_then(|s| s.parse().ok()).unwrap_or(120);
            led::vibrate(ms).map_err(|e| e.to_string())?;
            println!("vibrated {ms} ms");
        }
        Some("ir") => {
            if args.get(1).map(String::as_str) != Some("nec") {
                return Err("usage: nova-hwd ir nec <addr> <cmd>".into());
            }
            let addr = parse_u8(args.get(2))?;
            let cmd = parse_u8(args.get(3))?;
            let sender = LircSender::open("/dev/lirc0").map_err(|e| e.to_string())?;
            sender
                .send(&nec_durations(addr, cmd))
                .map_err(|e| e.to_string())?;
            println!("sent NEC addr=0x{addr:02x} cmd=0x{cmd:02x}");
        }
        Some("fm") => match args.get(1).map(String::as_str) {
            Some("status") => {
                let radio = FmRadio::open("/dev/radio0").map_err(|e| e.to_string())?;
                let (signal, stereo) = radio.status().map_err(|e| e.to_string())?;
                println!(
                    "{} {:.1} MHz signal={} {}",
                    radio.card,
                    radio.get_khz().map_err(|e| e.to_string())? as f64 / 1000.0,
                    signal,
                    if stereo { "stereo" } else { "mono" }
                );
            }
            Some(mhz) => {
                let mhz: f32 = mhz.parse().map_err(|_| "bad frequency".to_string())?;
                if !(60.0..=120.0).contains(&mhz) {
                    return Err("FM frequency out of range".into());
                }
                let radio = FmRadio::open("/dev/radio0").map_err(|e| e.to_string())?;
                radio
                    .set_khz((mhz * 1000.0) as u32)
                    .map_err(|e| e.to_string())?;
                println!("tuned to {mhz:.1} MHz");
            }
            None => return Err("usage: nova-hwd fm <MHz|status>".into()),
        },
        Some("leds") => {
            for name in led::list_leds().map_err(|e| e.to_string())? {
                println!("{name}");
            }
        }
        Some("jack") => {
            let devices = nova_device::input::switch_devices().map_err(|e| e.to_string())?;
            if devices.is_empty() {
                println!("no EV_SW input devices");
            }
            for d in devices {
                println!(
                    "{}: {:?} (0x{:x})",
                    d.name,
                    nova_device::input::switch_names(d.bits),
                    d.bits
                );
            }
            // WCD937x MBHC also exposes the detected headset through mixer
            // controls (HPH Type / impedances).
            if let Ok(mixer) = nova_device::audio::Mixer::open_default() {
                for name in ["HPH Type", "HPHL Impedance", "HPHR Impedance"] {
                    if let Ok(values) = mixer.get(name) {
                        println!("{name} = {values:?}");
                    }
                }
            }
        }
        Some("sleep") => {
            let states = nova_device::input::power_states().map_err(|e| e.to_string())?;
            println!("power states: {states:?}");
            if let Ok(entries) = std::fs::read_dir("/sys/class/wakeup") {
                let mut armed = 0;
                for e in entries.filter_map(Result::ok) {
                    let name = std::fs::read_to_string(e.path().join("name"))
                        .unwrap_or_default()
                        .trim()
                        .to_string();
                    let count = std::fs::read_to_string(e.path().join("event_count"))
                        .unwrap_or_default()
                        .trim()
                        .to_string();
                    if !name.is_empty() {
                        println!("wakeup {} events={count}", name);
                        armed += 1;
                    }
                }
                println!("wakeup sources: {armed}");
            }
            if args.get(1).map(String::as_str) == Some("suspend") {
                if args.get(2).map(String::as_str) != Some("--yes") {
                    return Err("suspend blanks the device; pass --yes".into());
                }
                std::fs::write("/sys/power/state", "mem").map_err(|e| e.to_string())?;
                println!("resumed");
            }
        }
        _ => print!("{}", usage()),
    }
    Ok(())
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-hwd {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if let Err(e) = run(&args) {
        eprintln!("nova-hwd: {e}");
        std::process::exit(1);
    }
}
