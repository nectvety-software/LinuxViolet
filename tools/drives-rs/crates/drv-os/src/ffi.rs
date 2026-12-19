//! Stable C ABI for language runtimes, C/C++ system components and
//! distributed services.
//!
//! All functions are panic-free at the boundary, accept caller buffers and
//! return written byte counts (or a negative error).  `qeaf_drives_api()`
//! implements the read-only census table documented by VQEAFEngine's
//! `qeaf_drives_api.h` (`tools/qeaf/include/qeaf_drives_api.h`).

use core::ffi::c_char;
use std::ptr;
use std::slice;

use crate::{firmware, hal, json, models, protocols};

pub const NOVA_DRIVES_API_VERSION: u32 = 1;

#[repr(C)]
pub struct QeafDriveInfo {
    pub name: [u8; 48],
    pub state: [u8; 16],
    pub device_class: u32,
    pub last_error: i32,
    pub attempts: u32,
}

#[repr(C)]
pub struct QeafDrivesApiV1 {
    pub size: u32,
    pub abi_version: u32,
    pub count: Option<extern "C" fn() -> u32>,
    pub info: Option<extern "C" fn(u32, *mut QeafDriveInfo) -> i32>,
    pub report: Option<extern "C" fn(*mut c_char, u32) -> i32>,
}

static API: QeafDrivesApiV1 = QeafDrivesApiV1 {
    size: std::mem::size_of::<QeafDrivesApiV1>() as u32,
    abi_version: NOVA_DRIVES_API_VERSION,
    count: Some(qeaf_count),
    info: Some(qeaf_info),
    report: Some(qeaf_report),
};

unsafe fn write_cstr(dst: *mut c_char, cap: usize, text: &str) -> i32 {
    if dst.is_null() || cap == 0 {
        return -1;
    }
    let bytes = text.as_bytes();
    let n = bytes.len().min(cap - 1);
    unsafe {
        ptr::copy_nonoverlapping(bytes.as_ptr(), dst as *mut u8, n);
        *dst.add(n) = 0;
    }
    n as i32
}

unsafe fn read_cstr<'a>(src: *const c_char) -> Option<&'a str> {
    if src.is_null() {
        return None;
    }
    unsafe { std::ffi::CStr::from_ptr(src).to_str().ok() }
}

fn copy_field(dst: &mut [u8], src: &str) {
    dst.fill(0);
    let b = src.as_bytes();
    let n = b.len().min(dst.len() - 1);
    dst[..n].copy_from_slice(&b[..n]);
}

extern "C" fn qeaf_count() -> u32 {
    hal::census().len() as u32
}

extern "C" fn qeaf_info(index: u32, out: *mut QeafDriveInfo) -> i32 {
    if out.is_null() {
        return -1;
    }
    let census = hal::census();
    let entry = match census.get(index as usize) {
        Some(e) => e,
        None => return -1,
    };
    let info = QeafDriveInfo {
        name: [0u8; 48],
        state: [0u8; 16],
        device_class: entry.device_class,
        last_error: entry.last_error,
        attempts: entry.attempts,
    };
    let mut info = info;
    copy_field(&mut info.name, entry.driver);
    copy_field(&mut info.state, entry.state);
    unsafe {
        *out = info;
    }
    0
}

extern "C" fn qeaf_report(buf: *mut c_char, capacity: u32) -> i32 {
    let text = hal::report_text(&hal::census());
    unsafe { write_cstr(buf, capacity as usize, &text) }
}

#[no_mangle]
pub extern "C" fn qeaf_drives_api() -> *const QeafDrivesApiV1 {
    &API
}

#[no_mangle]
pub extern "C" fn nova_drives_version() -> u32 {
    NOVA_DRIVES_API_VERSION
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_hal_report(out: *mut c_char, cap: usize) -> i32 {
    let text = hal::report_text(&hal::census());
    unsafe { write_cstr(out, cap, &text) }
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_hal_json(out: *mut c_char, cap: usize) -> i32 {
    let text = hal::report_json(&hal::census());
    unsafe { write_cstr(out, cap, &text) }
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_fw_manifest(out: *mut c_char, cap: usize) -> i32 {
    let mut s = String::from("{\"firmware\":[");
    for (i, e) in firmware::manifest_entries().iter().enumerate() {
        if i > 0 {
            s.push(',');
        }
        s.push_str(&format!(
            "{{\"name\":{},\"source\":{},\"mount\":{},\"required\":{},\"purpose\":{}}}",
            json::s(e.name),
            json::s(e.source),
            json::s(e.mount),
            json::b(e.required),
            json::s(e.purpose)
        ));
    }
    s.push_str("]}");
    unsafe { write_cstr(out, cap, &s) }
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_fw_inspect(
    data: *const u8,
    len: usize,
    out: *mut c_char,
    cap: usize,
) -> i32 {
    if data.is_null() && len != 0 {
        return -1;
    }
    let bytes = if len == 0 {
        &[][..]
    } else {
        unsafe { slice::from_raw_parts(data, len) }
    };
    let info = match firmware::inspect_bytes("firmware", bytes) {
        Ok(i) => i,
        Err(_) => return -2,
    };
    let text = firmware::info_json(&info);
    unsafe { write_cstr(out, cap, &text) }
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_fw_verify_mdt(
    path: *const c_char,
    out: *mut c_char,
    cap: usize,
) -> i32 {
    let p = match unsafe { read_cstr(path) } {
        Some(p) => p,
        None => return -1,
    };
    let rep = match firmware::verify_mdt_path(std::path::Path::new(p)) {
        Ok(r) => r,
        Err(_) => return -2,
    };
    let issues: Vec<String> = rep.issues.iter().map(|v| json::s(v)).collect();
    let text = format!(
        "{{\"ok\":{},\"segments\":{},\"issues\":[{}]}}",
        json::b(rep.ok),
        rep.segments,
        issues.join(",")
    );
    unsafe { write_cstr(out, cap, &text) }
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_gnss_parse(
    line: *const c_char,
    out: *mut c_char,
    cap: usize,
) -> i32 {
    let line = match unsafe { read_cstr(line) } {
        Some(l) => l,
        None => return -1,
    };
    let r = match protocols::gnss_parse(&[line.to_string()]) {
        Ok(r) => r,
        Err(_) => return -2,
    };
    let text = protocols::gnss_json(&r);
    unsafe { write_cstr(out, cap, &text) }
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_sms_decode(
    pdu: *const u8,
    len: usize,
    out: *mut c_char,
    cap: usize,
) -> i32 {
    if pdu.is_null() || len == 0 {
        return -1;
    }
    let bytes = unsafe { slice::from_raw_parts(pdu, len) };
    let r = match protocols::sms_decode_bytes(bytes) {
        Ok(r) => r,
        Err(_) => return -2,
    };
    let text = protocols::sms_json(&r);
    unsafe { write_cstr(out, cap, &text) }
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_sms_encode(
    dest: *const c_char,
    text: *const c_char,
    reference: u8,
    out: *mut u8,
    cap: usize,
) -> i32 {
    let (dest, text) = match (unsafe { read_cstr(dest) }, unsafe { read_cstr(text) }) {
        (Some(d), Some(t)) => (d, t),
        _ => return -1,
    };
    let bytes = match protocols::sms_encode_bytes(dest, text, reference) {
        Ok(b) => b,
        Err(_) => return -2,
    };
    if out.is_null() || cap < bytes.len() {
        return -3;
    }
    unsafe {
        ptr::copy_nonoverlapping(bytes.as_ptr(), out, bytes.len());
    }
    bytes.len() as i32
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_ir_encode(
    protocol: i32,
    addr: u8,
    cmd: u8,
    toggle: i32,
    durations_us: *mut u32,
    cap: usize,
) -> i32 {
    let name = match protocol {
        0 => "nec",
        1 => "rc5",
        2 => "samsung",
        _ => return -1,
    };
    let r = match protocols::ir_encode(name, addr, cmd, toggle != 0) {
        Ok(r) => r,
        Err(_) => return -2,
    };
    if durations_us.is_null() || cap < r.durations_us.len() {
        return -3;
    }
    for (i, v) in r.durations_us.iter().enumerate() {
        unsafe {
            *durations_us.add(i) = *v;
        }
    }
    r.durations_us.len() as i32
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_battery_estimate(
    voltage_mv: u16,
    current_ma: i32,
    dt_ms: u32,
    capacity_mah: u32,
    soc_milli: *mut i32,
    percent: *mut u8,
) -> i32 {
    let r = models::battery_from_measurement(voltage_mv, current_ma, dt_ms, capacity_mah);
    unsafe {
        if !soc_milli.is_null() {
            *soc_milli = r.soc_milli;
        }
        if !percent.is_null() {
            *percent = r.percent;
        }
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_rotation_decide(
    gx: i32,
    gy: i32,
    auto_rotate: i32,
    degrees: *mut i32,
    name: *mut c_char,
    name_cap: usize,
) -> i32 {
    let r = models::rotation_decide(gx, gy, auto_rotate != 0);
    unsafe {
        if !degrees.is_null() {
            *degrees = r.degrees as i32;
        }
        if !name.is_null() && name_cap > 0 {
            let _ = write_cstr(name, name_cap, r.orientation);
        }
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_cpufreq_pick(
    big: i32,
    want_khz: u32,
    khz: *mut u32,
) -> i32 {
    let r = models::cpufreq_pick(big != 0, want_khz, None);
    unsafe {
        if !khz.is_null() {
            *khz = r.selected_khz;
        }
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_charger_jeita(
    temp_c: i32,
    usb_type: *const c_char,
    out: *mut c_char,
    cap: usize,
) -> i32 {
    let usb = unsafe { read_cstr(usb_type) }.unwrap_or("unknown");
    let r = models::charger_policy(temp_c, usb);
    let text = models::charger_json(&r);
    unsafe { write_cstr(out, cap, &text) }
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_qmi_inspect(
    data: *const u8,
    len: usize,
    out: *mut c_char,
    cap: usize,
) -> i32 {
    if data.is_null() || len == 0 {
        return -1;
    }
    let bytes = unsafe { slice::from_raw_parts(data, len) };
    let r = match protocols::qmi_inspect_bytes(bytes) {
        Ok(r) => r,
        Err(_) => return -2,
    };
    let text = protocols::qmi_json(&r);
    unsafe { write_cstr(out, cap, &text) }
}

#[no_mangle]
pub unsafe extern "C" fn nova_drives_storage_sysfs(out: *mut c_char, cap: usize) -> i32 {
    match models::storage_from_sysfs() {
        Ok(r) => {
            let text = models::storage_json(&r);
            unsafe { write_cstr(out, cap, &text) }
        }
        Err(_) => -2,
    }
}
