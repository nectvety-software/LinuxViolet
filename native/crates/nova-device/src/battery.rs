//! Battery reading and the OCV-corrected percentage shown in the UI.
//!
//! The violet fuel gauge can stay pinned at 2% while the pack is near 4.4 V
//! (its SDAM shutdown record survives reboots). The shell has corrected this
//! for the status bar for a long time; this module ports the same policy so
//! the serial console and any Rust tool report the same number.

use std::io;

pub const BATT_DIR: &str = "/sys/class/power_supply/battery";

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct BatteryReading {
    pub gauge_pct: i32,
    pub voltage_uv: i64,
    pub current_ua: i64,
    pub status: String,
    pub charge_uah: i64,
    pub full_uah: i64,
}

fn read_i64(path: &str, def: i64) -> i64 {
    std::fs::read_to_string(path)
        .ok()
        .and_then(|s| s.trim().parse().ok())
        .unwrap_or(def)
}

pub fn read() -> io::Result<BatteryReading> {
    if !std::path::Path::new(BATT_DIR).is_dir() {
        return Err(io::Error::new(io::ErrorKind::NotFound, "no battery"));
    }
    Ok(BatteryReading {
        gauge_pct: read_i64(&format!("{BATT_DIR}/capacity"), -1) as i32,
        voltage_uv: read_i64(&format!("{BATT_DIR}/voltage_now"), -1),
        current_ua: read_i64(&format!("{BATT_DIR}/current_now"), 0),
        status: std::fs::read_to_string(format!("{BATT_DIR}/status"))
            .unwrap_or_default()
            .trim()
            .to_string(),
        charge_uah: read_i64(&format!("{BATT_DIR}/charge_counter"), 0),
        full_uah: read_i64(&format!("{BATT_DIR}/charge_full"), 0),
    })
}

/// SOC from relaxed OCV (mV), same curve as the shell (`nova-status.c`,
/// violet LC_M6300_ATL4000mAh profile). The curve is flat in the middle, so
/// it is only trusted for gross gauge errors.
pub fn soc_from_ocv_mv(mv: i32) -> i32 {
    const TABLE: &[(i32, i32)] = &[
        (4386, 100), (4268, 90), (4154, 80), (4050, 70), (3964, 60),
        (3869, 50), (3830, 40), (3804, 30), (3771, 20), (3708, 10),
        (3669, 5), (3000, 0),
    ];
    if mv >= TABLE[0].0 {
        return 100;
    }
    for pair in TABLE.windows(2) {
        let (hi_mv, hi_soc) = pair[0];
        let (lo_mv, lo_soc) = pair[1];
        if mv >= lo_mv {
            return lo_soc + (mv - lo_mv) * (hi_soc - lo_soc) / (hi_mv - lo_mv);
        }
    }
    0
}

/// The percentage the UI should show: the gauge, corrected when it clearly
/// conflicts with the IR-compensated OCV estimate.
pub fn display_percent(r: &BatteryReading) -> i32 {
    let mut cap = r.gauge_pct;
    if cap > 100 {
        cap = 100;
    }
    if cap < 0 {
        cap = -1;
    }
    if r.status.starts_with("Full") {
        return 100;
    }
    if r.voltage_uv <= 0 {
        return cap;
    }
    let mv = (r.voltage_uv / 1000) as i32;
    // negative current_now = charging on this gauge; ~150 mOhm pack.
    let adj = (r.current_ua * 150 / 1_000_000) as i32;
    let est = soc_from_ocv_mv((mv + adj).clamp(3000, 4400));
    if cap < 0 {
        return est;
    }
    if cap <= 5 && est > cap + 2 {
        return est;
    }
    if cap >= 98 && est < cap - 5 {
        return est;
    }
    if est >= 95 && cap <= 80 {
        return est;
    }
    if est <= 15 && cap >= 60 {
        return est;
    }
    cap
}

#[cfg(test)]
mod tests {
    use super::*;

    fn reading(cap: i32, mv: i64, ua: i64, status: &str) -> BatteryReading {
        BatteryReading {
            gauge_pct: cap,
            voltage_uv: mv * 1000,
            current_ua: ua,
            status: status.into(),
            charge_uah: 0,
            full_uah: 0,
        }
    }

    #[test]
    fn ocv_curve_key_points() {
        assert_eq!(soc_from_ocv_mv(4400), 100);
        assert_eq!(soc_from_ocv_mv(4386), 100);
        assert_eq!(soc_from_ocv_mv(3869), 50);
        assert_eq!(soc_from_ocv_mv(3708), 10);
        assert_eq!(soc_from_ocv_mv(2800), 0);
        let mid = soc_from_ocv_mv(4000);
        assert!((60..=70).contains(&mid), "{mid}");
    }

    #[test]
    fn stuck_low_gauge_uses_ocv() {
        // Real violet reading: gauge 2%, 4.427 V while charging at -219 mA.
        let r = reading(2, 4427, -219_116, "Charging");
        assert_eq!(display_percent(&r), 100);
    }

    #[test]
    fn plausible_gauge_is_kept() {
        let r = reading(50, 3869, 0, "Discharging");
        assert_eq!(display_percent(&r), 50);
    }

    #[test]
    fn full_status_wins() {
        let r = reading(2, 4300, 0, "Full");
        assert_eq!(display_percent(&r), 100);
    }

    #[test]
    fn high_gauge_with_low_ocv_is_corrected() {
        let r = reading(99, 3750, 0, "Discharging");
        assert!(display_percent(&r) < 50);
    }

    #[test]
    fn missing_battery_is_a_clean_error_on_host() {
        // On the x86 host there is no /sys/class/power_supply/battery.
        if !std::path::Path::new(BATT_DIR).is_dir() {
            assert!(read().is_err());
        }
    }
}
