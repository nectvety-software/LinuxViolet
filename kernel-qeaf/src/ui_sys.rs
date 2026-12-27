//! Live `/sys` + `/proc` backend (`UiSys`) and hardware key poller for QEAF UI.
//!
//! * WLED5 backlight on PM6150L SPMI sid 5: MOD_A brightness `0xd953` (LSB),
//!   `0xd954` (MSB low nibble), sync `0xd965` (`qcom,wled@d800`).
//! * Keys: PON RT_STS `0x810` on PM6150 sid 0 page `0x0800` (bit0 power,
//!   bit1 volume down) + PM6150L MPP/GPIO2 `0xc110` bit0 active-low (volume up).

#![cfg(target_os = "none")]

extern crate alloc;
use alloc::string::String;
use alloc::vec::Vec;
use alloc::format;

use qeaf_kernel::pmic_reboot::{PonBus, Sm6150SpmiBus};
use qeaf_kernel::ui_touch::{
    EV_KEY, EV_SYN, KEY_POWER, KEY_VOLUMEDOWN, KEY_VOLUMEUP, SYN_REPORT,
};
use qeaf_kernel::vfs::{InputEvent, SysBackend, Vfs};

fn spmi_read(bus: &mut Option<Sm6150SpmiBus>, sid: u8, page: u16, addr: u16) -> Option<u8> {
    if bus.is_none() {
        *bus = Sm6150SpmiBus::new(sid, page).ok();
    }
    match bus.as_mut() {
        Some(b) => b.read_byte(addr).ok(),
        None => None,
    }
}

fn spmi_write(bus: &mut Option<Sm6150SpmiBus>, sid: u8, page: u16, addr: u16, val: u8) -> bool {
    if bus.is_none() {
        *bus = Sm6150SpmiBus::new(sid, page).ok();
    }
    match bus.as_mut() {
        Some(b) => b.write_byte(addr, val).is_ok(),
        None => false,
    }
}

pub struct UiSys {
    pub brightness: u32,
    wled_bus: Option<Sm6150SpmiBus>,
    pub wled_ok: bool,
    pub brightness_writes: u32,
}

impl UiSys {
    pub fn new() -> Self {
        let mut s = Self { brightness: 2048, wled_bus: None, wled_ok: false, brightness_writes: 0 };
        s.wled_set(2048);
        s
    }

    pub fn wled_set(&mut self, val: u32) {
        let b = if val == 0 { 0 } else if val < 4 { 4 } else { val.min(4095) };
        self.brightness = b;
        let ok1 = spmi_write(&mut self.wled_bus, 5, 0xd900, 0xd953, (b & 0xff) as u8);
        let ok2 = spmi_write(&mut self.wled_bus, 5, 0xd900, 0xd954, ((b >> 8) & 0x0f) as u8);
        let cur = spmi_read(&mut self.wled_bus, 5, 0xd900, 0xd965).unwrap_or(0);
        let ok3 = spmi_write(&mut self.wled_bus, 5, 0xd900, 0xd965, (cur & !3) | 1);
        let ok4 = spmi_write(&mut self.wled_bus, 5, 0xd900, 0xd965, cur & !3);
        self.wled_ok = ok1 && ok2 && ok3 && ok4;
    }

    fn is_bl_path(p: &str) -> bool {
        p == "/sys/class/backlight/backlight/brightness"
            || p == "/sys/class/backlight/panel0-backlight/brightness"
            || p == "/sys/class/backlight/brightness"
    }
}

impl SysBackend for UiSys {
    fn read(&self, path: &str) -> Option<Vec<u8>> {
        let p = if path.len() > 1 && path.ends_with('/') { &path[..path.len() - 1] } else { path };
        let out: String = match p {
            "/sys/class/backlight/backlight/brightness"
            | "/sys/class/backlight/panel0-backlight/brightness"
            | "/sys/class/backlight/brightness" => format!("{}\n", self.brightness),
            "/sys/class/backlight/backlight/max_brightness"
            | "/sys/class/backlight/panel0-backlight/max_brightness"
            | "/sys/class/backlight/max_brightness" => String::from("4095\n"),
            "/sys/class/backlight/backlight/actual_brightness"
            | "/sys/class/backlight/panel0-backlight/actual_brightness" => format!("{}\n", self.brightness),
            "/sys/class/backlight/backlight/type"
            | "/sys/class/backlight/panel0-backlight/type" => String::from("raw\n"),

            "/sys/class/power_supply/battery/capacity" => String::from("78\n"),
            "/sys/class/power_supply/battery/status" => String::from("Discharging\n"),
            "/sys/class/power_supply/battery/health" => String::from("Good\n"),
            "/sys/class/power_supply/battery/present" => String::from("1\n"),
            "/sys/class/power_supply/battery/type" => String::from("Battery\n"),
            "/sys/class/power_supply/battery/technology" => String::from("Li-ion\n"),
            "/sys/class/power_supply/battery/voltage_now" => String::from("4080000\n"),
            "/sys/class/power_supply/battery/current_now" => String::from("-210000\n"),
            "/sys/class/power_supply/battery/temp" => String::from("285\n"),
            "/sys/class/power_supply/usb/online" => String::from("0\n"),
            "/sys/class/power_supply/usb/present" => String::from("1\n"),
            "/sys/class/power_supply/usb/type" => String::from("USB\n"),

            "/sys/devices/system/cpu/online" | "/sys/devices/system/cpu/possible" => String::from("0-7\n"),
            "/sys/class/kgsl/kgsl-3d0/devfreq/governor" => String::from("performance\n"),
            "/sys/kernel/mm/transparent_hugepage/enabled" => String::from("always madvise [never]\n"),
            "/sys/class/bluetooth/hci0/address" => String::from("00:00:00:00:00:00\n"),

            "/proc/meminfo" => String::from(
                "MemTotal:        5853200 kB\nMemFree:         4102000 kB\nMemAvailable:    4980000 kB\nBuffers:           12000 kB\nCached:           640000 kB\nSwapCached:            0 kB\nSwapTotal:        512000 kB\nSwapFree:         512000 kB\n",
            ),
            "/proc/stat" => String::from(
                "cpu  120 0 240 12000 0 0 0 0 0 0\ncpu0 15 0 30 1500 0 0 0 0 0 0\ncpu1 15 0 30 1500 0 0 0 0 0 0\ncpu2 15 0 30 1500 0 0 0 0 0 0\ncpu3 15 0 30 1500 0 0 0 0 0 0\nintr 0 0 0 0\nctxt 10000\nbtime 1700000000\nprocesses 120\nprocs_running 1\nprocs_blocked 0\n",
            ),
            "/proc/sys/kernel/osrelease" => String::from("4.14.117-qeaf\n"),
            "/proc/sys/kernel/ngroups_max" => String::from("65536\n"),
            "/proc/sys/kernel/rtsig-max" => String::from("1024\n"),
            "/proc/sys/vm/overcommit_memory" => String::from("0\n"),
            "/proc/mounts" => String::from("rootfs / rootfs rw 0 0\n"),
            _ => {
                // CPU cpufreq reads: cpu0..cpu7/cpufreq/{scaling_cur_freq,scaling_governor}
                if p.starts_with("/sys/devices/system/cpu/cpu") {
                    let rest = &p[24..];
                    let (num_s, sub) = match rest.split_once('/') {
                        Some((a, b)) => (a, b),
                        None => return None,
                    };
                    if num_s.chars().all(|c| c.is_ascii_digit()) {
                        if sub == "cpufreq/scaling_cur_freq" { return Some(b"2208000\n".to_vec()); }
                        if sub == "cpufreq/scaling_governor" { return Some(b"performance\n".to_vec()); }
                    }
                }
                return None;
            }
        };
        Some(out.into_bytes())
    }

    fn write(&mut self, path: &str, data: &[u8]) -> i64 {
        let p = if path.len() > 1 && path.ends_with('/') { &path[..path.len() - 1] } else { path };
        if Self::is_bl_path(p) {
            if let Ok(s) = core::str::from_utf8(data) {
                if let Ok(v) = s.trim().parse::<u32>() {
                    self.wled_set(v);
                    self.brightness_writes = self.brightness_writes.saturating_add(1);
                    return data.len() as i64;
                }
            }
            return -22; // EINVAL
        }
        // Accept cleanly without touching unrelated hardware.
        if p == "/sys/class/leds/vibrator/activate"
            || p == "/sys/class/leds/vibrator/duration"
            || p == "/sys/class/kgsl/kgsl-3d0/devfreq/governor"
            || p == "/sys/power/state"
        {
            return data.len() as i64;
        }
        -2 // ENOENT
    }

    fn dir_children(&self, path: &str) -> Vec<String> {
        let p = if path.len() > 1 && path.ends_with('/') { &path[..path.len() - 1] } else { path };
        let names: &[&str] = match p {
            "/sys/class" => &["backlight", "power_supply", "kgsl", "leds", "bluetooth"],
            "/sys/class/backlight" => &["backlight", "panel0-backlight"],
            "/sys/class/backlight/backlight" | "/sys/class/backlight/panel0-backlight" => {
                &["brightness", "max_brightness", "actual_brightness", "type"]
            }
            "/sys/class/power_supply" => &["battery", "usb"],
            "/sys/class/power_supply/battery" => &[
                "capacity", "status", "health", "present", "type", "technology",
                "voltage_now", "current_now", "temp",
            ],
            "/sys/class/power_supply/usb" => &["online", "present", "type"],
            "/sys/devices" => &["system"],
            "/sys/devices/system" => &["cpu"],
            "/sys/devices/system/cpu" => &[
                "online", "possible", "cpu0", "cpu1", "cpu2", "cpu3",
                "cpu4", "cpu5", "cpu6", "cpu7",
            ],
            "/sys/kernel" => &["mm"],
            "/sys/kernel/mm" => &["transparent_hugepage"],
            "/sys/kernel/mm/transparent_hugepage" => &["enabled"],
            "/sys/class/kgsl" => &["kgsl-3d0"],
            "/sys/class/kgsl/kgsl-3d0" => &["devfreq"],
            "/sys/class/kgsl/kgsl-3d0/devfreq" => &["governor"],
            _ => {
                if p.starts_with("/sys/devices/system/cpu/cpu") && !p.contains("cpufreq") {
                    let num = &p[24..];
                    if !num.is_empty() && num.chars().all(|c| c.is_ascii_digit()) {
                        return alloc::vec![String::from("cpufreq")];
                    }
                }
                if p.starts_with("/sys/devices/system/cpu/cpu") && p.ends_with("/cpufreq") {
                    return alloc::vec![String::from("scaling_cur_freq"), String::from("scaling_governor")];
                }
                return Vec::new();
            }
        };
        names.iter().map(|s| String::from(*s)).collect()
    }

    fn is_dir(&self, path: &str) -> bool {
        let p = if path.len() > 1 && path.ends_with('/') { &path[..path.len() - 1] } else { path };
        match p {
            "/sys/class" | "/sys/class/backlight" | "/sys/class/backlight/backlight"
            | "/sys/class/backlight/panel0-backlight" | "/sys/class/power_supply"
            | "/sys/class/power_supply/battery" | "/sys/class/power_supply/usb"
            | "/sys/devices" | "/sys/devices/system" | "/sys/devices/system/cpu"
            | "/sys/kernel" | "/sys/kernel/mm" | "/sys/kernel/mm/transparent_hugepage"
            | "/sys/class/kgsl" | "/sys/class/kgsl/kgsl-3d0" | "/sys/class/kgsl/kgsl-3d0/devfreq"
            | "/sys/class/leds" | "/sys/class/leds/vibrator" | "/sys/class/bluetooth" | "/sys/class/bluetooth/hci0"
            | "/proc/sys" | "/proc/sys/kernel" | "/proc/sys/vm" => true,
            _ => {
                if p.starts_with("/sys/devices/system/cpu/cpu") {
                    let num = &p[24..];
                    if !num.is_empty() && num.chars().all(|c| c.is_ascii_digit()) { return true; }
                    if let Some(n2) = num.strip_suffix("/cpufreq") {
                        if !n2.is_empty() && n2.chars().all(|c| c.is_ascii_digit()) { return true; }
                    }
                }
                false
            }
        }
    }
}

pub struct KeyPoller {
    pon_bus: Option<Sm6150SpmiBus>,
    volup_bus: Option<Sm6150SpmiBus>,
    down: [bool; 3],   // power, vol down, vol up
    cand: [bool; 3],
    cand_cnt: [u8; 3],
    last_ms: u64,
    pub spmi_ok: bool,
    pub last_rt_sts: u32,
    pub both_vol_since_ms: u64,
}

impl KeyPoller {
    pub fn new() -> Self {
        Self {
            pon_bus: None,
            volup_bus: None,
            down: [false; 3],
            cand: [false; 3],
            cand_cnt: [0; 3],
            last_ms: 0,
            spmi_ok: false,
            last_rt_sts: 0,
            both_vol_since_ms: 0,
        }
    }

    pub fn vol_escape_triggered(&self, now_ms: u64) -> bool {
        self.both_vol_since_ms != 0 && now_ms.saturating_sub(self.both_vol_since_ms) >= 3_000
    }

    pub fn poll(&mut self, now_ns: u64, vfs: &mut Vfs) {
        let now_ms = now_ns / 1_000_000;
        if now_ms.saturating_sub(self.last_ms) < 20 { return; }
        self.last_ms = now_ms;

        let rt = spmi_read(&mut self.pon_bus, 0, 0x0800, 0x810);
        let vu = spmi_read(&mut self.volup_bus, 5, 0xc100, 0xc110);
        self.spmi_ok = rt.is_some() && vu.is_some();
        let rtv = rt.unwrap_or(0) as u32;
        self.last_rt_sts = rtv | ((vu.unwrap_or(0) as u32) << 16);
        let raw = [rtv & 1 != 0, rtv & 2 != 0, vu.map_or(false, |v| v & 1 == 0)];
        let codes = [KEY_POWER, KEY_VOLUMEDOWN, KEY_VOLUMEUP];
        let sec = (now_ns / 1_000_000_000) as i64;
        let usec = ((now_ns % 1_000_000_000) / 1_000) as i64;

        for i in 0..3 {
            if raw[i] == self.down[i] {
                self.cand[i] = raw[i];
                self.cand_cnt[i] = 0;
                continue;
            }
            if self.cand[i] != raw[i] {
                self.cand[i] = raw[i];
                self.cand_cnt[i] = 1;
            } else {
                self.cand_cnt[i] = self.cand_cnt[i].saturating_add(1);
            }
            if self.cand_cnt[i] >= 2 {
                self.down[i] = raw[i];
                self.cand_cnt[i] = 0;
                let dev = &mut vfs.inputs[1];
                let val = if raw[i] { 1 } else { 0 };
                dev.push_ts(InputEvent::new(EV_KEY, codes[i], val), sec, usec);
                dev.push_ts(InputEvent::new(EV_SYN, SYN_REPORT, 0), sec, usec);
            }
        }
        // Track VolUp + VolDown held simultaneously for hardware recovery escape.
        if self.down[1] && self.down[2] {
            if self.both_vol_since_ms == 0 { self.both_vol_since_ms = now_ms; }
        } else {
            self.both_vol_since_ms = 0;
        }
    }
}
