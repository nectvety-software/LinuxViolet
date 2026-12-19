//! Userspace models and Linux sysfs bridges for power, CPU and storage.
//!
//! The Linux kernel owns the actual hardware registers; these helpers keep
//! the portable `drives` policies close to the real measurements (battery
//! voltage/current, cpufreq requests, the eMMC CID/CSD registers, suspend
//! state) so other OS layers can reason about them deterministically.

use std::fs;
use std::path::{Path, PathBuf};

use drv_core::bus::Spmi;
use drv_core::Result as DrvResult;
use drv_cpufreq::CpuFreqPolicy;
use drv_power::battery::{BatteryModel, LIPO_4V4};
use drv_power::charger::{Charger, JeitaAction, UsbType, THERMAL_MITIGATION_MA};
use drv_power::keys::RestartReason;
use drv_sensors::rotation::{Orientation, OrientationPolicy};
use drv_soc::opp::Cluster;
use drv_storage::{csd_capacity_bytes, Cid};

fn sys_root() -> PathBuf {
    match std::env::var_os("NOVA_DRIVES_ROOT") {
        Some(v) if !v.is_empty() => PathBuf::from(v),
        _ => PathBuf::from("/"),
    }
}

fn at(root: &Path, rel: &str) -> PathBuf {
    if root == Path::new("/") {
        PathBuf::from("/").join(rel.trim_start_matches('/'))
    } else {
        root.join(rel.trim_start_matches('/'))
    }
}

fn read_i64(root: &Path, rel: &str) -> Option<i64> {
    fs::read_to_string(at(root, rel))
        .ok()
        .and_then(|s| s.trim().parse::<i64>().ok())
}

#[derive(Debug, Clone)]
pub struct BatteryReport {
    pub percent: u8,
    pub soc_milli: i32,
    pub charging: bool,
    pub full: bool,
    pub voltage_mv: u16,
    pub current_ma: i32,
    pub capacity_mah: u32,
    pub sysfs_capacity: Option<i64>,
    pub sysfs_status: Option<String>,
    pub source: &'static str,
}

pub fn battery_from_measurement(
    voltage_mv: u16,
    current_ma: i32,
    dt_ms: u32,
    capacity_mah: u32,
) -> BatteryReport {
    let cap = if capacity_mah == 0 { 4000 } else { capacity_mah };
    let mut model = BatteryModel::new(cap, LIPO_4V4, voltage_mv);
    let soc = model.update(voltage_mv, current_ma, dt_ms);
    BatteryReport {
        percent: model.percent(),
        soc_milli: soc,
        charging: model.is_charging(),
        full: model.is_full(),
        voltage_mv,
        current_ma,
        capacity_mah: cap,
        sysfs_capacity: None,
        sysfs_status: None,
        source: "model",
    }
}

pub fn battery_from_sysfs() -> Result<BatteryReport, String> {
    let root = sys_root();
    let mv_uv = read_i64(&root, "sys/class/power_supply/battery/voltage_now")
        .ok_or_else(|| "missing sys/class/power_supply/battery/voltage_now".to_string())?;
    let mv = ((mv_uv / 1000).clamp(0, u16::MAX as i64)) as u16;
    let ma = read_i64(&root, "sys/class/power_supply/battery/current_now")
        .map(|v| (v / 1000).clamp(i32::MIN as i64, i32::MAX as i64) as i32)
        .unwrap_or(0);
    let sysfs_capacity = read_i64(&root, "sys/class/power_supply/battery/capacity");
    let sysfs_status = fs::read_to_string(at(&root, "sys/class/power_supply/battery/status"))
        .ok()
        .map(|s| s.trim().to_string());
    let mut r = battery_from_measurement(mv, ma, 1000, 4000);
    r.sysfs_capacity = sysfs_capacity;
    r.sysfs_status = sysfs_status;
    r.source = "sysfs";
    Ok(r)
}

pub fn battery_json(r: &BatteryReport) -> String {
    use crate::json::{b, s};
    let sc = r
        .sysfs_capacity
        .map(|v| v.to_string())
        .unwrap_or_else(|| "null".into());
    let st = r
        .sysfs_status
        .as_deref()
        .map(s)
        .unwrap_or_else(|| "null".into());
    format!(
        "{{\"percent\":{},\"soc_milli\":{},\"charging\":{},\"full\":{},\"voltage_mv\":{},\"current_ma\":{},\"capacity_mah\":{},\"sysfs_capacity\":{},\"sysfs_status\":{},\"source\":{}}}",
        r.percent, r.soc_milli, b(r.charging), b(r.full), r.voltage_mv, r.current_ma,
        r.capacity_mah, sc, st, s(r.source)
    )
}

pub fn battery_text(r: &BatteryReport) -> String {
    let mut out = format!(
        "percent={} soc_milli={} charging={} full={} voltage_mv={} current_ma={} capacity_mah={} source={}\n",
        r.percent, r.soc_milli, r.charging, r.full, r.voltage_mv, r.current_ma, r.capacity_mah, r.source
    );
    if let Some(c) = r.sysfs_capacity {
        out.push_str(&format!("sysfs_capacity={c}\n"));
    }
    if let Some(st) = &r.sysfs_status {
        out.push_str(&format!("sysfs_status={st}\n"));
    }
    out
}

struct DummySpmi;

impl Spmi for DummySpmi {
    fn read(&mut self, _slave: u8, _address: u16, _register: u8, out: &mut [u8]) -> DrvResult<()> {
        for b in out {
            *b = 0;
        }
        Ok(())
    }

    fn write(&mut self, _slave: u8, _address: u16, _register: u8, _bytes: &[u8]) -> DrvResult<()> {
        Ok(())
    }
}

fn usb_type_name(t: UsbType) -> &'static str {
    match t {
        UsbType::None => "none",
        UsbType::Sdp => "sdp",
        UsbType::Cdp => "cdp",
        UsbType::Dcp => "dcp",
        UsbType::Hvdcp2 => "hvdcp2",
        UsbType::Hvdcp3 => "hvdcp3",
        UsbType::Unknown => "unknown",
    }
}

fn usb_type_from_name(s: &str) -> UsbType {
    match s.to_ascii_lowercase().as_str() {
        "none" => UsbType::None,
        "sdp" => UsbType::Sdp,
        "cdp" => UsbType::Cdp,
        "dcp" => UsbType::Dcp,
        "hvdcp2" | "qc2" => UsbType::Hvdcp2,
        "hvdcp3" | "qc3" => UsbType::Hvdcp3,
        _ => UsbType::Unknown,
    }
}

#[derive(Debug, Clone)]
pub struct ChargerReport {
    pub temp_c: i32,
    pub usb_type: &'static str,
    pub default_input_ma: u32,
    pub jeita: &'static str,
    pub limit_ma: Option<u32>,
    pub thermal_table_ma: [u32; 10],
}

pub fn charger_policy(temp_c: i32, usb: &str) -> ChargerReport {
    let mut bus = DummySpmi;
    let mut chg: Charger<'_, DummySpmi> = Charger::new(&mut bus);
    let fcc_max = <Charger<'_, DummySpmi>>::FCC_MAX_MA;
    let _ = chg.set_fast_charge_current(fcc_max);
    let action = chg.jeita_action(temp_c);
    let (jeita, limit) = match action {
        JeitaAction::Normal => ("normal", Some(fcc_max)),
        JeitaAction::ReduceCurrent(ma) => ("reduce", Some(ma)),
        JeitaAction::Suspend => ("suspend", None),
    };
    let ut = usb_type_from_name(usb);
    ChargerReport {
        temp_c,
        usb_type: usb_type_name(ut),
        default_input_ma: ut.default_input_ma(),
        jeita,
        limit_ma: limit,
        thermal_table_ma: THERMAL_MITIGATION_MA,
    }
}

pub fn charger_json(r: &ChargerReport) -> String {
    use crate::json::s;
    let table: Vec<String> = r.thermal_table_ma.iter().map(|v| v.to_string()).collect();
    format!(
        "{{\"temp_c\":{},\"usb_type\":{},\"default_input_ma\":{},\"jeita\":{},\"limit_ma\":{},\"thermal_mitigation_ma\":[{}]}}",
        r.temp_c, s(r.usb_type), r.default_input_ma, s(r.jeita),
        r.limit_ma.map(|v| v.to_string()).unwrap_or_else(|| "null".into()),
        table.join(",")
    )
}

pub fn charger_text(r: &ChargerReport) -> String {
    format!(
        "temp_c={} usb_type={} default_input_ma={} jeita={} limit_ma={} thermal_table={:?}\n",
        r.temp_c, r.usb_type, r.default_input_ma, r.jeita,
        r.limit_ma.map(|v| v.to_string()).unwrap_or_else(|| "-".into()),
        r.thermal_table_ma
    )
}

#[derive(Debug, Clone)]
pub struct RotationReport {
    pub gx: i32,
    pub gy: i32,
    pub auto_rotate: bool,
    pub orientation: &'static str,
    pub degrees: u16,
    pub changed: bool,
}

pub fn rotation_decide(gx: i32, gy: i32, auto_rotate: bool) -> RotationReport {
    let mut p = OrientationPolicy::new();
    p.set_auto_rotate(auto_rotate);
    p.feed(gx, gy);
    let changed = p.poll().is_some();
    let o: Orientation = p.orientation();
    RotationReport {
        gx,
        gy,
        auto_rotate,
        orientation: o.name(),
        degrees: o.degrees(),
        changed,
    }
}

pub fn rotation_json(r: &RotationReport) -> String {
    use crate::json::{b, s};
    format!(
        "{{\"gx\":{},\"gy\":{},\"auto_rotate\":{},\"orientation\":{},\"degrees\":{},\"changed\":{}}}",
        r.gx, r.gy, b(r.auto_rotate), s(r.orientation), r.degrees, b(r.changed)
    )
}

pub fn rotation_text(r: &RotationReport) -> String {
    format!(
        "gx={} gy={} auto_rotate={} orientation={} degrees={} changed={}\n",
        r.gx, r.gy, r.auto_rotate, r.orientation, r.degrees, r.changed
    )
}

#[derive(Debug, Clone)]
pub struct CpuFreqReport {
    pub cluster: &'static str,
    pub want_khz: u32,
    pub selected_khz: u32,
    pub thermal_c: Option<i32>,
    pub ceiling_khz: Option<u32>,
    pub opps_khz: &'static [u32],
}

pub fn cpufreq_pick(big: bool, want_khz: u32, thermal_c: Option<i32>) -> CpuFreqReport {
    let cluster = if big { Cluster::Big } else { Cluster::Little };
    let mut p = CpuFreqPolicy::new(cluster);
    let ceiling = thermal_c.map(|t| p.thermal_limit(t));
    let selected = p.request(want_khz).unwrap_or_else(|_| p.current_khz());
    CpuFreqReport {
        cluster: if big { "big" } else { "little" },
        want_khz,
        selected_khz: selected,
        thermal_c,
        ceiling_khz: ceiling,
        opps_khz: cluster.opps_khz(),
    }
}

pub fn cpufreq_json(r: &CpuFreqReport) -> String {
    use crate::json::s;
    let opps: Vec<String> = r.opps_khz.iter().map(|v| v.to_string()).collect();
    format!(
        "{{\"cluster\":{},\"want_khz\":{},\"selected_khz\":{},\"thermal_c\":{},\"ceiling_khz\":{},\"opps_khz\":[{}]}}",
        s(r.cluster), r.want_khz, r.selected_khz,
        r.thermal_c.map(|v| v.to_string()).unwrap_or_else(|| "null".into()),
        r.ceiling_khz.map(|v| v.to_string()).unwrap_or_else(|| "null".into()),
        opps.join(",")
    )
}

pub fn cpufreq_text(r: &CpuFreqReport) -> String {
    format!(
        "cluster={} want_khz={} selected_khz={} thermal_c={} ceiling_khz={} opps={:?}\n",
        r.cluster, r.want_khz, r.selected_khz,
        r.thermal_c.map(|v| v.to_string()).unwrap_or_else(|| "-".into()),
        r.ceiling_khz.map(|v| v.to_string()).unwrap_or_else(|| "-".into()),
        r.opps_khz
    )
}

#[derive(Debug, Clone)]
pub struct StorageReport {
    pub device: String,
    pub manufacturer_id: u8,
    pub product_name: String,
    pub serial: u32,
    pub month: u8,
    pub year: u16,
    pub csd_capacity_bytes: u64,
    pub sysfs_size_bytes: Option<u64>,
}

fn parse_u32_hex_file(path: &Path) -> Option<[u32; 4]> {
    let s = fs::read_to_string(path).ok()?;
    let b = crate::protocols::parse_hex(s.trim()).ok()?;
    if b.len() != 16 {
        return None;
    }
    let mut w = [0u32; 4];
    for i in 0..4 {
        w[i] = u32::from_be_bytes([b[i * 4], b[i * 4 + 1], b[i * 4 + 2], b[i * 4 + 3]]);
    }
    Some(w)
}

pub fn storage_from_sysfs() -> Result<StorageReport, String> {
    let root = sys_root();
    let dev = "mmcblk0";
    let cid_path = at(&root, &format!("sys/block/{dev}/device/cid"));
    let csd_path = at(&root, &format!("sys/block/{dev}/device/csd"));
    let cid_words = parse_u32_hex_file(&cid_path)
        .ok_or_else(|| format!("missing or invalid {}", cid_path.display()))?;
    let cid = Cid::from_words(cid_words);
    let csd_capacity_bytes = parse_u32_hex_file(&csd_path)
        .map(csd_capacity_bytes)
        .unwrap_or(0);
    let sysfs_size_bytes = fs::read_to_string(at(&root, &format!("sys/block/{dev}/size")))
        .ok()
        .and_then(|s| s.trim().parse::<u64>().ok())
        .map(|sectors| sectors * 512);
    Ok(StorageReport {
        device: dev.to_string(),
        manufacturer_id: cid.manufacturer_id,
        product_name: cid.product_name_str().to_string(),
        serial: cid.serial,
        month: cid.month,
        year: cid.year,
        csd_capacity_bytes,
        sysfs_size_bytes,
    })
}

pub fn storage_json(r: &StorageReport) -> String {
    use crate::json::s;
    format!(
        "{{\"device\":{},\"manufacturer_id\":{},\"product_name\":{},\"serial\":{},\"month\":{},\"year\":{},\"csd_capacity_bytes\":{},\"sysfs_size_bytes\":{}}}",
        s(&r.device), r.manufacturer_id, s(&r.product_name), r.serial, r.month, r.year,
        r.csd_capacity_bytes,
        r.sysfs_size_bytes.map(|v| v.to_string()).unwrap_or_else(|| "null".into())
    )
}

pub fn storage_text(r: &StorageReport) -> String {
    format!(
        "device={} manufacturer_id=0x{:02x} product={} serial=0x{:08x} mdt={:04}-{:02} csd_capacity_bytes={} sysfs_size_bytes={}\n",
        r.device, r.manufacturer_id, r.product_name, r.serial, r.year, r.month,
        r.csd_capacity_bytes,
        r.sysfs_size_bytes.map(|v| v.to_string()).unwrap_or_else(|| "-".into())
    )
}

pub fn restart_reason(magic: u32) -> &'static str {
    match RestartReason::from_imem(magic) {
        RestartReason::Normal => "normal",
        RestartReason::PowerKey => "power-key",
        RestartReason::VolumeDownKey => "volume-down",
        RestartReason::Charger => "charger",
        RestartReason::Bootloader => "bootloader",
        RestartReason::Recovery => "recovery",
        RestartReason::Fastboot => "fastboot",
        RestartReason::Watchdog => "watchdog",
        RestartReason::HardReset => "hard-reset",
        RestartReason::Panic => "panic",
        RestartReason::Alarm => "alarm",
        RestartReason::Unknown(_) => "unknown",
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{SystemTime, UNIX_EPOCH};

    #[test]
    fn battery_model_uses_ocv_and_coulomb_counting() {
        let r = battery_from_measurement(4000, -300, 1000, 4000);
        assert!(r.percent > 0 && r.percent <= 100);
        assert!(r.charging == false);
        let full = battery_from_measurement(4400, 100, 1000, 4000);
        assert_eq!(full.percent, 100);
    }

    #[test]
    fn charger_jeita_policy_thresholds() {
        assert_eq!(charger_policy(25, "sdp").jeita, "normal");
        assert_eq!(charger_policy(5, "dcp").jeita, "reduce");
        assert_eq!(charger_policy(50, "dcp").jeita, "reduce");
        assert_eq!(charger_policy(-1, "dcp").jeita, "suspend");
        assert_eq!(charger_policy(70, "dcp").jeita, "suspend");
        assert_eq!(charger_policy(25, "sdp").default_input_ma, 500);
    }

    #[test]
    fn rotation_policy_and_cpufreq_selection() {
        let r = rotation_decide(0, 900, true);
        assert_eq!(r.orientation, "portrait");
        assert_eq!(r.degrees, 0);
        let l = rotation_decide(900, 0, true);
        assert_eq!(l.orientation, "landscape");
        assert_eq!(l.degrees, 90);
        let off = rotation_decide(900, 0, false);
        assert_eq!(off.orientation, "portrait");

        let c = cpufreq_pick(true, 1_500_000, None);
        assert_eq!(c.selected_khz, 1_363_200);
        let hot = cpufreq_pick(true, 2_014_400, Some(75));
        assert_eq!(hot.ceiling_khz, Some(1_363_200));
        assert_eq!(hot.selected_khz, 1_363_200);
    }

    #[test]
    fn storage_cid_and_restart_reason() {
        let n = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
        let root = std::env::temp_dir().join(format!("nova-drives-storage-{n}"));
        let dev = root.join("sys/block/mmcblk0/device");
        fs::create_dir_all(&dev).unwrap();
        fs::write(dev.join("cid"), "15010044533643304d4212a1bcde0100\n").unwrap();
        fs::write(dev.join("csd"), "d0ffffff8f5903ffffffef7fc01a4000\n").unwrap();
        let old = sys_root();
        std::env::set_var("NOVA_DRIVES_ROOT", &root);
        let r = storage_from_sysfs().unwrap();
        if old.as_os_str().is_empty() {
            std::env::remove_var("NOVA_DRIVES_ROOT");
        } else {
            std::env::set_var("NOVA_DRIVES_ROOT", old);
        }
        assert_eq!(r.manufacturer_id, 0x15);
        assert_eq!(r.product_name, "DS6C0M");
        assert_eq!(restart_reason(0x7766_5502), "recovery");
        assert_eq!(restart_reason(0), "normal");
        let _ = fs::remove_dir_all(root);
    }
}
