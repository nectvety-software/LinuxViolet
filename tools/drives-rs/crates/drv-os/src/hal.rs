//! Read-only census of the violet driver features on NovaLinux.
//!
//! The Linux kernel remains the owner of registers, interrupts and device
//! probing.  This module connects the bare-metal `drv-hal` feature registry
//! with the interfaces the kernel actually exposes under `/sys`, `/dev` and
//! `/proc`, so user-space tools, language runtimes and QEAF apps get one
//! stable, pointer-free view of the platform.

use std::fs;
use std::path::{Path, PathBuf};

use drv_hal::{stage_of, violet_registry, Feature, InitStage};

#[derive(Debug, Clone)]
pub struct HalEntry {
    pub feature: &'static str,
    pub stage: &'static str,
    pub driver: &'static str,
    pub state: &'static str,
    pub device_class: u32,
    pub last_error: i32,
    pub attempts: u32,
    pub evidence: String,
}

fn root_dir() -> PathBuf {
    match std::env::var_os("NOVA_DRIVES_ROOT") {
        Some(v) if !v.is_empty() => PathBuf::from(v),
        _ => PathBuf::from("/"),
    }
}

fn at(root: &Path, rel: &str) -> PathBuf {
    let rel = rel.trim_start_matches('/');
    if root == Path::new("/") {
        PathBuf::from("/").join(rel)
    } else {
        root.join(rel)
    }
}

fn exists(root: &Path, rel: &str) -> bool {
    at(root, rel).exists()
}

fn read_trim(root: &Path, rel: &str) -> Option<String> {
    fs::read_to_string(at(root, rel)).ok().map(|s| s.trim().to_string())
}

fn dir_names(root: &Path, rel: &str) -> Vec<String> {
    let mut v = Vec::new();
    if let Ok(rd) = fs::read_dir(at(root, rel)) {
        for e in rd.flatten() {
            v.push(e.file_name().to_string_lossy().into_owned());
        }
    }
    v.sort();
    v
}

fn any_contains(names: &[String], needles: &[&str]) -> Option<String> {
    for n in names {
        let low = n.to_ascii_lowercase();
        if needles.iter().any(|k| low.contains(k)) {
            return Some(n.clone());
        }
    }
    None
}

fn input_names(root: &Path) -> Vec<String> {
    let mut out = Vec::new();
    for ev in dir_names(root, "sys/class/input") {
        if !ev.starts_with("event") {
            continue;
        }
        if let Some(name) = read_trim(root, &format!("sys/class/input/{ev}/device/name")) {
            out.push(name);
        }
    }
    out
}

fn asound_cards(root: &Path) -> Option<String> {
    read_trim(root, "proc/asound/cards")
}

fn stage_name(s: InitStage) -> &'static str {
    match s {
        InitStage::EarlyClock => "early-clock",
        InitStage::Storage => "storage",
        InitStage::Display => "display",
        InitStage::Touch => "touch",
        InitStage::Input => "input",
        InitStage::Power => "power",
        InitStage::Usb => "usb",
        InitStage::Connectivity => "connectivity",
        InitStage::Audio => "audio",
        InitStage::Camera => "camera",
        InitStage::Location => "location",
        InitStage::Telephony => "telephony",
        InitStage::Biometrics => "biometrics",
        InitStage::Infrared => "infrared",
        InitStage::Late => "late",
    }
}

/// Probe one feature under an explicit filesystem root (used by tests).
pub fn probe_at(feature: Feature, root: &Path) -> (&'static str, i32, String) {
    match feature {
        Feature::Screen => {
            if exists(root, "dev/dri/card0") {
                ("READY", 0, "dev/dri/card0".into())
            } else if exists(root, "sys/class/graphics/fb0") {
                ("READY", 0, "sys/class/graphics/fb0".into())
            } else {
                ("FAILED", -19, "missing dev/dri/card0".into())
            }
        }
        Feature::Touch => {
            let names = input_names(root);
            if let Some(n) = any_contains(&names, &["nvt", "touch", "fts", "nt36672"]) {
                ("READY", 0, format!("input:{n}"))
            } else {
                ("FAILED", -19, "no touch input device".into())
            }
        }
        Feature::Gpu => {
            if exists(root, "dev/kgsl-3d0") {
                ("DEGRADED", 0, "dev/kgsl-3d0 (no userspace ICD)".into())
            } else {
                ("FAILED", -19, "missing dev/kgsl-3d0".into())
            }
        }
        Feature::Charger => {
            let ps = dir_names(root, "sys/class/power_supply");
            if let Some(n) = any_contains(&ps, &["usb", "charger", "battery", "bms", "qpnp"]) {
                ("READY", 0, format!("sys/class/power_supply/{n}"))
            } else {
                ("FAILED", -19, "no power_supply charger".into())
            }
        }
        Feature::Battery => {
            if exists(root, "sys/class/power_supply/battery/capacity") {
                ("READY", 0, "sys/class/power_supply/battery".into())
            } else {
                ("FAILED", -19, "missing battery capacity".into())
            }
        }
        Feature::Usb => {
            let udc = dir_names(root, "sys/class/udc");
            if !udc.is_empty() {
                ("READY", 0, format!("sys/class/udc/{}", udc[0]))
            } else {
                ("FAILED", -19, "no UDC".into())
            }
        }
        Feature::Storage => {
            if exists(root, "sys/block/mmcblk0") {
                ("READY", 0, "sys/block/mmcblk0".into())
            } else {
                ("FAILED", -19, "missing mmcblk0".into())
            }
        }
        Feature::Sensors => {
            let devs = dir_names(root, "sys/bus/iio/devices");
            let mut found = None;
            for d in devs {
                if let Some(name) = read_trim(root, &format!("sys/bus/iio/devices/{d}/name")) {
                    let low = name.to_lowercase();
                    if ["accel", "gyro", "magn", "light", "prox", "lsm6", "stk"]
                        .iter()
                        .any(|k| low.contains(k))
                    {
                        found = Some(name);
                        break;
                    }
                }
            }
            if let Some(n) = found {
                ("READY", 0, format!("iio:{n}"))
            } else {
                ("FAILED", -19, "no sensor IIO device bound".into())
            }
        }
        Feature::Rotation => {
            let (_, _, ev) = probe_at(Feature::Sensors, root);
            if ev.starts_with("iio:") {
                ("READY", 0, ev)
            } else {
                ("DEGRADED", 0, "policy available; accelerometer absent".into())
            }
        }
        Feature::Flashlight => {
            if exists(root, "sys/class/leds/led:torch_0") {
                ("READY", 0, "sys/class/leds/led:torch_0".into())
            } else {
                ("FAILED", -19, "missing led:torch_0".into())
            }
        }
        Feature::PowerKey => {
            let names = input_names(root);
            if let Some(n) = any_contains(&names, &["gpio-keys", "qpnp_pon", "pmic", "pon"]) {
                ("READY", 0, format!("input:{n}"))
            } else {
                ("FAILED", -19, "no power-key input".into())
            }
        }
        Feature::VolumeKey => {
            let names = input_names(root);
            if let Some(n) = any_contains(&names, &["gpio-keys", "qpnp_pon", "pmic", "pon"]) {
                ("READY", 0, format!("input:{n}"))
            } else {
                ("FAILED", -19, "no volume-key input".into())
            }
        }
        Feature::Bluetooth => {
            if exists(root, "sys/class/bluetooth/hci0") {
                ("DEGRADED", 0, "sys/class/bluetooth/hci0 (controller not bound)".into())
            } else {
                ("FAILED", -19, "missing hci0".into())
            }
        }
        Feature::Wifi => {
            if exists(root, "sys/class/net/wlan0") {
                ("READY", 0, "sys/class/net/wlan0".into())
            } else if exists(root, "dev/wlan") || exists(root, "sys/module/wlan") {
                // The WCN3990 driver is bound and /dev/wlan exists while
                // wifi-up.sh downloads WLFW/BDF; wlan0 appears tens of
                // seconds later (observed ~41 s after wlan0 trigger).
                ("DEGRADED", 0, "dev/wlan bound; wlan0 still coming up".into())
            } else {
                ("FAILED", -19, "missing wlan0".into())
            }
        }
        Feature::Haptics => {
            if exists(root, "sys/class/leds/vibrator") {
                ("READY", 0, "sys/class/leds/vibrator".into())
            } else {
                ("FAILED", -19, "missing leds/vibrator".into())
            }
        }
        Feature::Audio => {
            if let Some(cards) = asound_cards(root) {
                if cards.to_lowercase().contains("sm6150") {
                    ("DEGRADED", 0, "proc/asound/cards sm6150 (speaker/ACDB partial)".into())
                } else {
                    ("DEGRADED", 0, "proc/asound/cards present".into())
                }
            } else {
                ("FAILED", -19, "no ALSA card".into())
            }
        }
        Feature::Camera => {
            let videos = dir_names(root, "dev").into_iter().filter(|n| n.starts_with("video")).count();
            if videos > 0 || exists(root, "dev/media0") {
                ("DEGRADED", 0, format!("dev video nodes={videos} (internal ISP capture partial)"))
            } else {
                ("FAILED", -19, "no camera video node".into())
            }
        }
        Feature::DeepSleep => {
            if let Some(states) = read_trim(root, "sys/power/state") {
                let fails = read_trim(root, "sys/power/suspend_stats/fail")
                    .and_then(|v| v.parse::<i64>().ok())
                    .unwrap_or(0);
                if states.contains("mem") || states.contains("freeze") {
                    if fails > 0 {
                        ("DEGRADED", 0, format!("sys/power/state ({states}); fail={fails}"))
                    } else {
                        ("READY", 0, format!("sys/power/state ({states})"))
                    }
                } else {
                    ("FAILED", -19, "no suspend state".into())
                }
            } else {
                ("FAILED", -19, "missing sys/power/state".into())
            }
        }
        Feature::Gps => {
            if exists(root, "dev/gnss0") {
                ("READY", 0, "dev/gnss0".into())
            } else {
                ("FAILED", -19, "missing dev/gnss0".into())
            }
        }
        Feature::Infrared => {
            ("DEFERRED", -19, "protocol+carrier model ready; kernel IR binding absent".into())
        }
        Feature::Headset => {
            if asound_cards(root).is_some() {
                ("DEGRADED", 0, "ALSA card present; jack detection in kernel".into())
            } else {
                ("FAILED", -19, "no ALSA card for MBHC".into())
            }
        }
        Feature::Calls | Feature::Sms | Feature::MobileData => {
            let (service, label) = match feature {
                Feature::Calls => (0x09u32, "voice"),
                Feature::Sms => (0x05u32, "wms"),
                _ => (0x01u32, "wds"),
            };
            match modem_services() {
                Some(services) if services.iter().any(|(svc, _, _)| *svc == service) => {
                    let id = imei();
                    let detail = if id.is_empty() {
                        format!("QMI service 0x{service:02x} ({label}) bound; no SIM")
                    } else {
                        format!("QMI service 0x{service:02x} ({label}) bound; IMEI {id}; no SIM")
                    };
                    ("DEGRADED", 0, detail)
                }
                Some(_) => {
                    ("DEGRADED", 0, format!("modem QMI reachable; service 0x{service:02x} ({label}) absent"))
                }
                None => ("FAILED", -19, "modem QMI node not reachable".into()),
            }
        }
        Feature::CpuFrequency => {
            if exists(root, "sys/devices/system/cpu/cpu0/cpufreq/scaling_governor") {
                ("READY", 0, "sys/devices/system/cpu/cpu0/cpufreq".into())
            } else {
                ("FAILED", -19, "missing cpufreq".into())
            }
        }
        Feature::Fingerprint => {
            if exists(root, "dev/fpc1020") || exists(root, "dev/goodix_fp") {
                ("READY", 0, "fingerprint device node".into())
            } else if exists(root, "sys/bus/platform/drivers/fpc1020") ||
                      exists(root, "sys/devices/platform/soc/soc:fpc1020") {
                // FPC1020 TEE driver probes and exposes sysfs controls
                // (irq/hw_reset/device_prepare) but no char device; userspace
                // still needs a TEE/HAL client.
                ("DEGRADED", 0, "fpc1020 driver bound; no TEE/HAL userspace".into())
            } else {
                ("FAILED", -19, "missing fingerprint device node".into())
            }
        }
        Feature::FmRadio => {
            if exists(root, "dev/radio0") {
                ("READY", 0, "dev/radio0".into())
            } else {
                ("FAILED", -19, "missing dev/radio0".into())
            }
        }
    }
}

fn modem_services() -> Option<Vec<(u32, u32, u32)>> {
    use std::sync::OnceLock;
    static CACHE: OnceLock<Option<Vec<(u32, u32, u32)>>> = OnceLock::new();
    CACHE
        .get_or_init(|| {
            crate::modem::announce(std::time::Duration::from_millis(250))
                .ok()
                .map(|found| {
                    found
                        .into_iter()
                        .map(|(svc, instance, server)| (svc, instance, server.node))
                        .collect()
                })
        })
        .clone()
}

fn imei() -> String {
    use std::sync::OnceLock;
    static CACHE: OnceLock<String> = OnceLock::new();
    CACHE
        .get_or_init(|| {
            let read = || -> Option<String> {
                let mut client = crate::modem::Client::open(
                    crate::modem::DMS,
                    1,
                    std::time::Duration::from_millis(400),
                )
                .ok()?;
                let response = client.request(0x0025, &[]).ok()?;
                crate::modem::device_info_strings(&response)
                    .into_iter()
                    .find(|(kind, _)| *kind == 0x11)
                    .map(|(_, value)| value)
            };
            read().unwrap_or_default()
        })
        .clone()
}

fn driver_name(feature: Feature) -> &'static str {
    match violet_registry() {
        Ok(reg) => match reg.status(feature) {
            drv_hal::FeatureStatus::Ready(name) => name,
            _ => "unregistered",
        },
        Err(_) => "unregistered",
    }
}

/// Build the 27-feature census for an explicit root.
pub fn census_at(root: &Path) -> Vec<HalEntry> {
    Feature::ALL
        .iter()
        .map(|&f| {
            let (state, last_error, evidence) = probe_at(f, root);
            HalEntry {
                feature: f.name(),
                stage: stage_name(stage_of(f)),
                driver: driver_name(f),
                state,
                device_class: (f.index() as u32) + 1,
                last_error,
                attempts: 1,
                evidence,
            }
        })
        .collect()
}

pub fn census() -> Vec<HalEntry> {
    census_at(&root_dir())
}

pub fn report_text(entries: &[HalEntry]) -> String {
    let mut out = String::new();
    out.push_str("feature\tstage\tstate\tdriver\tevidence\n");
    for e in entries {
        out.push_str(&format!(
            "{}\t{}\t{}\t{}\t{}\n",
            e.feature, e.stage, e.state, e.driver, e.evidence
        ));
    }
    out
}

pub fn report_json(entries: &[HalEntry]) -> String {
    let mut out = String::from("{\"ok\":true,\"count\":");
    out.push_str(&entries.len().to_string());
    out.push_str(",\"drivers\":[");
    for (i, e) in entries.iter().enumerate() {
        if i > 0 {
            out.push(',');
        }
        out.push_str(&format!(
            "{{\"feature\":{},\"stage\":{},\"driver\":{},\"state\":{},\"device_class\":{},\"last_error\":{},\"attempts\":{},\"evidence\":{}}}",
            crate::json::s(e.feature),
            crate::json::s(e.stage),
            crate::json::s(e.driver),
            crate::json::s(e.state),
            e.device_class,
            e.last_error,
            e.attempts,
            crate::json::s(&e.evidence)
        ));
    }
    out.push_str("]}");
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{SystemTime, UNIX_EPOCH};

    fn temp_root(tag: &str) -> PathBuf {
        let n = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
        let p = std::env::temp_dir().join(format!("nova-drives-hal-{tag}-{n}"));
        fs::create_dir_all(&p).unwrap();
        p
    }

    #[test]
    fn census_has_all_features_and_states() {
        let root = temp_root("all");
        fs::create_dir_all(root.join("dev/dri")).unwrap();
        fs::write(root.join("dev/dri/card0"), b"").unwrap();
        fs::create_dir_all(root.join("sys/class/leds/led:torch_0")).unwrap();
        let entries = census_at(&root);
        assert_eq!(entries.len(), Feature::COUNT);
        assert_eq!(entries.iter().find(|e| e.feature == "screen").unwrap().state, "READY");
        assert_eq!(entries.iter().find(|e| e.feature == "flashlight").unwrap().state, "READY");
        assert_eq!(entries.iter().find(|e| e.feature == "infrared").unwrap().state, "DEFERRED");
        assert!(entries.iter().all(|e| e.attempts == 1));
        let _ = fs::remove_dir_all(root);
    }

    #[test]
    fn degraded_states_are_reported() {
        let root = temp_root("degraded");
        fs::create_dir_all(root.join("sys/class/net/wlan0")).unwrap();
        fs::create_dir_all(root.join("sys/class/bluetooth")).unwrap();
        fs::write(root.join("sys/class/bluetooth/hci0"), b"").unwrap();
        fs::create_dir_all(root.join("sys/bus/iio/devices/iio:device0")).unwrap();
        fs::write(root.join("sys/bus/iio/devices/iio:device0/name"), "lsm6ds3_accel\n").unwrap();
        let entries = census_at(&root);
        assert_eq!(entries.iter().find(|e| e.feature == "wifi").unwrap().state, "READY");
        assert_eq!(entries.iter().find(|e| e.feature == "bluetooth").unwrap().state, "DEGRADED");
        assert_eq!(entries.iter().find(|e| e.feature == "sensors").unwrap().state, "READY");
        assert_eq!(entries.iter().find(|e| e.feature == "rotation").unwrap().state, "READY");
        let _ = fs::remove_dir_all(root);

        // Wi-Fi before wlan0 exists (WLFW/BDF load in progress) and FPC1020
        // bound in TEE mode without a char device are DEGRADED, not FAILED.
        let root = temp_root("degraded2");
        fs::create_dir_all(root.join("dev")).unwrap();
        fs::write(root.join("dev/wlan"), b"").unwrap();
        fs::create_dir_all(root.join("sys/bus/platform/drivers/fpc1020")).unwrap();
        let entries = census_at(&root);
        assert_eq!(entries.iter().find(|e| e.feature == "wifi").unwrap().state, "DEGRADED");
        assert_eq!(entries.iter().find(|e| e.feature == "fingerprint").unwrap().state, "DEGRADED");
        let _ = fs::remove_dir_all(root);
    }
}
