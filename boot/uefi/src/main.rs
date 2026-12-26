//! `qeaf-uefi` — PE32+ AArch64 UEFI application (`EFI\QEAF\kernel.bin`).
//!
//! Retail SM6150 Secure Boot verifies signed XBL and ABL; an unsigned image
//! can therefore NEVER replace `xbl` or `abl`. This app is chainloaded from
//! the UEFI shell / ABL fastboot boot flow, loads the QEAF kernel from the ESP,
//! builds `BootInfo` from `EfiConventionalMemory` + GOP, calls
//! `ExitBootServices`, and jumps with `x0` = DTB and `x1` = `BootInfo*`.
//!
//! Uses only raw UEFI ABI structs (no external crates) so the binary is
//! reproducible and auditable.

#![cfg_attr(target_os = "uefi", no_std)]
#![cfg_attr(target_os = "uefi", no_main)]

#[cfg(target_os = "uefi")]
extern crate alloc;

#[cfg(target_os = "uefi")]
use alloc::vec::Vec;

#[cfg(target_os = "uefi")]
use core::sync::atomic::{AtomicUsize, Ordering};
#[cfg(target_os = "uefi")]
use qeaf_boot_protocol::{
    BootInfo, FB_FORMAT_UEFI_BGRX8888, FB_FORMAT_UEFI_RGBX8888, FB_FORMAT_XRGB8888,
    BOOT_FLAG_FROM_UEFI, BOOT_FLAG_HAS_FRAMEBUFFER, BOOT_FLAG_HAS_INITRD, BOOT_REASON_UEFI,
};
#[cfg(target_os = "uefi")]
use qeaf_fdt::NodeRecord;

const EFI_SUCCESS: usize = 0;
const EFI_INVALID_PARAMETER: usize = 0x8000_0000_0000_0003;
const EFI_BUFFER_TOO_SMALL: usize = 0x8000_0000_0000_0005;
const EFI_LOADER_DATA: usize = 3;
const EFI_CONVENTIONAL_MEMORY: u32 = 7;
const EFI_ALLOCATE_ANY_PAGES: u32 = 0;
const EFI_FILE_MODE_READ: u64 = 1;
const EFI_FILE_POSITION_END: u64 = u64::MAX;

const DEFAULT_CMDLINE: &[u8] =
    b"console=ttyMSM0,115200n8 earlycon=msm_geni_serial,0x880000 qeaf.kernel=1 qeaf.uefi=1";
const DEFAULT_RAM_BASE: u64 = 0x8000_0000;

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct EfiGuid {
    pub data1: u32,
    pub data2: u16,
    pub data3: u16,
    pub data4: [u8; 8],
}

impl EfiGuid {
    pub const fn new(d1: u32, d2: u16, d3: u16, d4: [u8; 8]) -> Self {
        Self { data1: d1, data2: d2, data3: d3, data4: d4 }
    }
}

pub const EFI_LOADED_IMAGE_PROTOCOL_GUID: EfiGuid =
    EfiGuid::new(0x5b1b31a1, 0x9562, 0x11d2, [0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b]);
pub const EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID: EfiGuid =
    EfiGuid::new(0x964e5b22, 0x6459, 0x11d2, [0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b]);
pub const EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID: EfiGuid =
    EfiGuid::new(0x9042a9de, 0x23dc, 0x4a38, [0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a]);
pub const EFI_DTB_TABLE_GUID: EfiGuid =
    EfiGuid::new(0xb1b621d5, 0xf19c, 0x41a5, [0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0]);

#[repr(C)]
#[derive(Clone, Copy)]
pub struct EfiTableHeader {
    pub signature: u64,
    pub revision: u32,
    pub header_size: u32,
    pub crc32: u32,
    pub reserved: u32,
}

#[repr(C)]
pub struct EfiConfigurationTable {
    pub guid: EfiGuid,
    pub table: usize,
}

#[repr(C)]
pub struct EfiSystemTable {
    pub hdr: EfiTableHeader,
    pub firmware_vendor: usize,
    pub firmware_revision: u32,
    pub console_in_handle: usize,
    pub con_in: usize,
    pub console_out_handle: usize,
    pub con_out: *mut EfiSimpleTextOutput,
    pub standard_error_handle: usize,
    pub std_err: *mut EfiSimpleTextOutput,
    pub runtime_services: usize,
    pub boot_services: *mut EfiBootServices,
    pub number_of_table_entries: usize,
    pub configuration_table: *mut EfiConfigurationTable,
}

#[repr(C)]
pub struct EfiSimpleTextOutput {
    pub reset: usize,
    pub output_string: usize,
    pub test_string: usize,
    pub query_mode: usize,
    pub set_mode: usize,
    pub clear_screen: usize,
    pub set_cursor_position: usize,
    pub enable_cursor: usize,
    pub mode: usize,
}

#[repr(C)]
pub struct EfiBootServices {
    pub hdr: EfiTableHeader,
    pub raise_tpl: usize,
    pub restore_tpl: usize,
    pub allocate_pages: usize,
    pub free_pages: usize,
    pub get_memory_map: usize,
    pub allocate_pool: usize,
    pub free_pool: usize,
    pub create_event: usize,
    pub set_timer: usize,
    pub wait_for_event: usize,
    pub signal_event: usize,
    pub close_event: usize,
    pub check_event: usize,
    pub install_protocol_interface: usize,
    pub reinstall_protocol_interface: usize,
    pub uninstall_protocol_interface: usize,
    pub handle_protocol: usize,
    pub reserved: usize,
    pub register_protocol_notify: usize,
    pub locate_handle: usize,
    pub locate_device_path: usize,
    pub install_configuration_table: usize,
    pub load_image: usize,
    pub start_image: usize,
    pub exit: usize,
    pub unload_image: usize,
    pub exit_boot_services: usize,
    pub get_next_monotonic_count: usize,
    pub stall: usize,
    pub set_watchdog_timer: usize,
    pub connect_controller: usize,
    pub disconnect_controller: usize,
    pub open_protocol: usize,
    pub close_protocol: usize,
    pub open_protocol_information: usize,
    pub protocols_per_handle: usize,
    pub locate_handle_buffer: usize,
    pub locate_protocol: usize,
    pub install_multiple_protocol_interfaces: usize,
    pub uninstall_multiple_protocol_interfaces: usize,
    pub calculate_crc32: usize,
    pub copy_mem: usize,
    pub set_mem: usize,
    pub create_event_ex: usize,
}

#[repr(C)]
pub struct EfiSimpleFileSystemProtocol {
    pub revision: u64,
    pub open_volume: usize,
}

#[repr(C)]
pub struct EfiFileProtocol {
    pub revision: u64,
    pub open: usize,
    pub close: usize,
    pub delete: usize,
    pub read: usize,
    pub write: usize,
    pub get_position: usize,
    pub set_position: usize,
    pub get_info: usize,
    pub set_info: usize,
    pub flush: usize,
}

#[repr(C)]
pub struct EfiGraphicsOutputMode {
    pub info: usize,
    pub size_of_info: usize,
    pub framebuffer_base: u64,
    pub framebuffer_size: usize,
    pub horizontal_resolution: u32,
    pub vertical_resolution: u32,
    pub pixels_per_scan_line: u32,
    pub pixel_format: u32,
}

#[repr(C)]
pub struct EfiGraphicsOutputProtocol {
    pub query_mode: usize,
    pub set_mode: usize,
    pub blt: usize,
    pub mode: *mut EfiGraphicsOutputMode,
}

#[repr(C)]
pub struct EfiLoadedImageProtocol {
    pub revision: u32,
    pub padding: u32,
    pub parent_handle: usize,
    pub system_table: usize,
    pub device_handle: usize,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct EfiMemoryDescriptor {
    pub mem_type: u32,
    pub padding: u32,
    pub physical_start: u64,
    pub virtual_start: u64,
    pub number_of_pages: u64,
    pub attribute: u64,
}

#[cfg(target_os = "uefi")]
static BS_PTR: AtomicUsize = AtomicUsize::new(0);

#[cfg(target_os = "uefi")]
struct UefiAllocator;

#[cfg(target_os = "uefi")]
unsafe impl core::alloc::GlobalAlloc for UefiAllocator {
    unsafe fn alloc(&self, layout: core::alloc::Layout) -> *mut u8 {
        let bs = BS_PTR.load(Ordering::Relaxed) as *const EfiBootServices;
        if bs.is_null() {
            return core::ptr::null_mut();
        }
        let f: unsafe extern "C" fn(usize, usize, *mut *mut u8) -> usize =
            core::mem::transmute((*bs).allocate_pool);
        let mut ptr = core::ptr::null_mut();
        if f(EFI_LOADER_DATA, layout.size(), &mut ptr) == EFI_SUCCESS {
            ptr
        } else {
            core::ptr::null_mut()
        }
    }

    unsafe fn dealloc(&self, ptr: *mut u8, _layout: core::alloc::Layout) {
        let bs = BS_PTR.load(Ordering::Relaxed) as *const EfiBootServices;
        if bs.is_null() {
            return;
        }
        let f: unsafe extern "C" fn(*mut u8) -> usize = core::mem::transmute((*bs).free_pool);
        let _ = f(ptr);
    }
}

#[cfg(target_os = "uefi")]
#[global_allocator]
static ALLOC: UefiAllocator = UefiAllocator;

#[cfg(target_os = "uefi")]
static mut BOOT_INFO: BootInfo = BootInfo::new();

#[cfg(not(target_os = "uefi"))]
fn main() {}

fn ucs2(s: &str) -> ([u16; 128], usize) {
    let mut out = [0u16; 128];
    let n = s.len().min(127);
    for (i, b) in s.bytes().take(n).enumerate() {
        out[i] = b as u16;
    }
    (out, n)
}

unsafe fn print(st: &EfiSystemTable, s: &str) {
    let con = st.con_out;
    if con.is_null() || (*con).output_string == 0 {
        return;
    }
    let f: unsafe extern "C" fn(*mut EfiSimpleTextOutput, *const u16) -> usize =
        core::mem::transmute((*con).output_string);
    let (text, _n) = ucs2(s);
    let _ = f(con, text.as_ptr());
}

fn handle_protocol(bs: *mut EfiBootServices, handle: usize, guid: *const EfiGuid) -> Option<usize> {
    unsafe {
        let f: unsafe extern "C" fn(usize, *const EfiGuid, *mut *mut u8) -> usize =
            core::mem::transmute((*bs).handle_protocol);
        let mut out = core::ptr::null_mut();
        if f(handle, guid, &mut out) == EFI_SUCCESS {
            Some(out as usize)
        } else {
            None
        }
    }
}

fn locate_protocol(bs: *mut EfiBootServices, guid: *const EfiGuid) -> Option<usize> {
    unsafe {
        let f: unsafe extern "C" fn(*const EfiGuid, *mut u8, *mut *mut u8) -> usize =
            core::mem::transmute((*bs).locate_protocol);
        let mut out = core::ptr::null_mut();
        if f(guid, core::ptr::null_mut(), &mut out) == EFI_SUCCESS {
            Some(out as usize)
        } else {
            None
        }
    }
}

#[cfg(target_os = "uefi")]
unsafe fn file_size(file: *mut EfiFileProtocol) -> Option<u64> {
    let f_set: unsafe extern "C" fn(*mut EfiFileProtocol, u64) -> usize =
        core::mem::transmute((*file).set_position);
    let f_get: unsafe extern "C" fn(*mut EfiFileProtocol, *mut u64) -> usize =
        core::mem::transmute((*file).get_position);
    if f_set(file, EFI_FILE_POSITION_END) != EFI_SUCCESS {
        return None;
    }
    let mut sz = 0u64;
    if f_get(file, &mut sz) != EFI_SUCCESS {
        return None;
    }
    if f_set(file, 0) != EFI_SUCCESS {
        return None;
    }
    Some(sz)
}

#[cfg(target_os = "uefi")]
unsafe fn read_file(root: *mut EfiFileProtocol, path: &str) -> Option<Vec<u8>> {
    let (name, _) = ucs2(path);
    let f_open: unsafe extern "C" fn(*mut EfiFileProtocol, *mut *mut EfiFileProtocol, *const u16, u64, u64) -> usize =
        core::mem::transmute((*root).open);
    let mut file: *mut EfiFileProtocol = core::ptr::null_mut();
    if f_open(root, &mut file, name.as_ptr(), EFI_FILE_MODE_READ, 0) != EFI_SUCCESS {
        return None;
    }
    let sz = file_size(file)?;
    let mut out = Vec::new();
    out.try_reserve_exact(sz as usize).ok()?;
    let f_read: unsafe extern "C" fn(*mut EfiFileProtocol, *mut usize, *mut u8) -> usize =
        core::mem::transmute((*file).read);
    loop {
        let mut chunk = [0u8; 8192];
        let mut want = chunk.len();
        let rc = f_read(file, &mut want, chunk.as_mut_ptr());
        if rc != EFI_SUCCESS {
            break;
        }
        if want == 0 {
            break;
        }
        out.extend_from_slice(&chunk[..want]);
    }
    let f_close: unsafe extern "C" fn(*mut EfiFileProtocol) -> usize =
        core::mem::transmute((*file).close);
    let _ = f_close(file);
    Some(out)
}

#[cfg(target_os = "uefi")]
fn arm64_image_size(image: &[u8]) -> Option<usize> {
    if image.len() < 64 || &image[0x38..0x3c] != b"ARM\x64" {
        return None;
    }
    let sz = u64::from_le_bytes(image[0x10..0x18].try_into().ok()?) as usize;
    if sz < image.len() { return None; }
    Some(sz)
}

#[cfg(target_os = "uefi")]
unsafe fn clean_dcache(mut addr: usize, end: usize) {
    addr &= !63;
    while addr < end {
        core::arch::asm!("dc cvac, {0}", in(reg) addr, options(nostack, preserves_flags));
        addr += 64;
    }
    core::arch::asm!("dsb sy", options(nostack, preserves_flags));
}

#[cfg(target_arch = "aarch64")]
core::arch::global_asm!(
    r#"
    .global jump_to_kernel
jump_to_kernel:
    /* x0 = kernel entry, x1 = dtb phys, x2 = BootInfo phys */
    msr     daifset, #0xf
    mov     x3, x0
    mov     x0, x1
    mov     x1, x2
    mrs     x2, sctlr_el1
    movz    x3, #5
    bic     x2, x2, x3              /* clear M (MMU) and C (D-cache) */
    msr     sctlr_el1, x2
    dsb     sy
    tlbi    vmalle1
    dsb     ish
    isb
    br      x3
    "#
);

#[cfg(target_arch = "aarch64")]
extern "C" {
    fn jump_to_kernel(entry: u64, dtb: u64, info: u64) -> !;
}

#[cfg(target_os = "uefi")]
#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    loop {
        unsafe { core::arch::asm!("wfi", options(nostack, preserves_flags)); }
    }
}

#[cfg(target_os = "uefi")]
#[no_mangle]
pub extern "C" fn efi_main(image_handle: usize, st: *mut EfiSystemTable) -> usize {
    unsafe {
        if st.is_null() || (*st).boot_services.is_null() {
            return EFI_INVALID_PARAMETER;
        }
        let bs = (*st).boot_services;
        BS_PTR.store(bs as usize, Ordering::Relaxed);
        print(&*st, "QEAF UEFI 0.1 (PE32+ AArch64, no Linux)\r\n");

        // 1. LoadedImage -> DeviceHandle -> SimpleFileSystem -> root volume.
        let Some(loaded) = handle_protocol(bs, image_handle, &EFI_LOADED_IMAGE_PROTOCOL_GUID) else {
            print(&*st, "FAIL: EFI_LOADED_IMAGE_PROTOCOL not found\r\n");
            return EFI_INVALID_PARAMETER;
        };
        let dev = (*(loaded as *const EfiLoadedImageProtocol)).device_handle;
        let Some(fs) = handle_protocol(bs, dev, &EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID) else {
            print(&*st, "FAIL: EFI_SIMPLE_FILE_SYSTEM_PROTOCOL not found\r\n");
            return EFI_INVALID_PARAMETER;
        };
        let open_volume: unsafe extern "C" fn(usize, *mut *mut EfiFileProtocol) -> usize =
            core::mem::transmute((*(fs as *const EfiSimpleFileSystemProtocol)).open_volume);
        let mut root: *mut EfiFileProtocol = core::ptr::null_mut();
        if open_volume(fs, &mut root) != EFI_SUCCESS || root.is_null() {
            print(&*st, "FAIL: OpenVolume failed\r\n");
            return EFI_INVALID_PARAMETER;
        }

        // 2. Read kernel + optional manifest / bootargs from \EFI\QEAF\.
        let Some(kernel) = read_file(root, "\\EFI\\QEAF\\kernel.bin") else {
            print(&*st, "FAIL: \\EFI\\QEAF\\kernel.bin missing\r\n");
            return EFI_INVALID_PARAMETER;
        };
        let Some(image_size) = arm64_image_size(&kernel) else {
            print(&*st, "FAIL: kernel.bin is not an ARM64 Image\r\n");
            return EFI_INVALID_PARAMETER;
        };
        if let Some(manifest) = read_file(root, "\\EFI\\QEAF\\MANIFEST.SHA256") {
            let text = core::str::from_utf8(&manifest).unwrap_or("");
            let hex = qeaf_sha256::to_hex(&qeaf_sha256::sha256(&kernel));
            let ok = text.lines().any(|line| {
                let mut it = line.split_whitespace();
                matches!((it.next(), it.next()), (Some(h), Some(n))
                    if h.eq_ignore_ascii_case(core::str::from_utf8(&hex).unwrap_or(""))
                       && n.trim_start_matches('*') == "kernel.bin")
            });
            if !ok {
                print(&*st, "FAIL: kernel.bin SHA256 mismatch\r\n");
                return EFI_INVALID_PARAMETER;
            }
            print(&*st, "SHA256 kernel.bin: OK\r\n");
        }
        let cmdline = read_file(root, "\\EFI\\QEAF\\bootargs.txt");
        let mut initrd = read_file(root, "\\EFI\\QEAF\\initramfs.cpio");

        // 3. Locate FDT: UEFI DTB config table first, else \EFI\QEAF\violet.dtb.
        let dtb_file = read_file(root, "\\EFI\\QEAF\\violet.dtb");
        let mut dtb_ptr: usize = 0;
        let mut dtb_len: usize = 0;
        let mut _dtb_owned: Option<Vec<u8>> = None;
        if (*st).number_of_table_entries > 0 && !(*st).configuration_table.is_null() {
            let n = (*st).number_of_table_entries;
            for i in 0..n {
                let e = &*(*st).configuration_table.add(i);
                if e.guid == EFI_DTB_TABLE_GUID && e.table != 0 {
                    dtb_ptr = e.table;
                    let hdr = core::slice::from_raw_parts(e.table as *const u8, 8);
                    dtb_len = u32::from_be_bytes(hdr[4..8].try_into().unwrap_or([0; 4])) as usize;
                    break;
                }
            }
        }
        if dtb_ptr == 0 {
            if let Some(d) = dtb_file {
                dtb_ptr = d.as_ptr() as usize;
                dtb_len = d.len();
                _dtb_owned = Some(d);
            }
        }
        if dtb_ptr == 0 || dtb_len < 40 {
            print(&*st, "FAIL: no DTB (EFI_DTB_TABLE_GUID or \\EFI\\QEAF\\violet.dtb)\r\n");
            return EFI_INVALID_PARAMETER;
        }

        // 4. Read memory map, find largest conventional region for RAM info.
        let get_map: unsafe extern "C" fn(*mut usize, *mut EfiMemoryDescriptor, *mut usize, *mut usize, *mut u32) -> usize =
            core::mem::transmute((*bs).get_memory_map);
        let mut map_size = 0usize;
        let _ = get_map(&mut map_size, core::ptr::null_mut(), &mut 0, &mut 0, &mut 0);
        let mut map_buf: Vec<u8> = Vec::new();
        let mut map_key = 0usize;
        let mut desc_size = 0usize;
        let mut desc_ver = 0u32;
        let mut largest = (0u64, 0u64);
        let mut ram_start = u64::MAX;
        let mut ram_end = 0u64;
        loop {
            map_buf.clear();
            if map_buf.try_reserve_exact(map_size + 16 * core::mem::size_of::<EfiMemoryDescriptor>()).is_err() {
                print(&*st, "FAIL: out of memory for UEFI map\r\n");
                return EFI_INVALID_PARAMETER;
            }
            map_buf.resize(map_size + 16 * core::mem::size_of::<EfiMemoryDescriptor>(), 0);
            let rc = get_map(
                &mut map_size,
                map_buf.as_mut_ptr() as *mut EfiMemoryDescriptor,
                &mut map_key,
                &mut desc_size,
                &mut desc_ver,
            );
            if rc == EFI_BUFFER_TOO_SMALL {
                continue;
            }
            if rc != EFI_SUCCESS || desc_size < core::mem::size_of::<EfiMemoryDescriptor>() {
                print(&*st, "FAIL: GetMemoryMap error\r\n");
                return EFI_INVALID_PARAMETER;
            }
            let count = map_size / desc_size;
            for i in 0..count {
                let d = &*(map_buf.as_ptr().add(i * desc_size) as *const EfiMemoryDescriptor);
                if d.mem_type == EFI_CONVENTIONAL_MEMORY {
                    let start = d.physical_start;
                    let end = start.saturating_add(d.number_of_pages * 4096);
                    if end - start > largest.1 - largest.0 {
                        largest = (start, end);
                    }
                    ram_start = ram_start.min(start);
                    ram_end = ram_end.max(end);
                }
            }
            break;
        }
        let ram_base = if largest.0 > 0 { largest.0 } else { DEFAULT_RAM_BASE };
        let ram_size = if ram_end > ram_base { ram_end - ram_base } else { 0x8000_0000 };

        // 5. Patch FDT /memory if OTA placeholder zeros remain.
        let mut fdt_slots = alloc::vec![NodeRecord::EMPTY; 4096];
        if let Ok(fdt) = qeaf_fdt::Fdt::parse(core::slice::from_raw_parts(dtb_ptr as *const u8, dtb_len), &mut fdt_slots) {
            if fdt.ram().map_or(true, |(_, sz)| sz == 0) {
                if let Some(mem) = fdt.child_unit(0, "memory") {
                    let parent = fdt.parent(mem).unwrap_or(0);
                    let ac = fdt.prop_u32(parent, "#address-cells").unwrap_or(2) as usize;
                    let sc = fdt.prop_u32(parent, "#size-cells").unwrap_or(1) as usize;
                    if ac == 2 && sc == 2 {
                        if let Some(off) = fdt.prop_value_offset(mem, "reg") {
                            let w = |o: usize, v: u32| {
                                let b = v.to_be_bytes();
                                core::ptr::copy_nonoverlapping(b.as_ptr(), (dtb_ptr + o) as *mut u8, 4);
                            };
                            w(off + 4, (ram_base >> 32) as u32);
                            w(off + 8, ram_base as u32);
                            w(off + 12, (ram_size >> 32) as u32);
                            w(off + 16, ram_size as u32);
                            print(&*st, "DTB /memory patched from UEFI map\r\n");
                        }
                    }
                }
            }
        }

        // 6. Resolve kernel staging pages via AllocatePages (never stomp firmware).
        let pages = (image_size + 4095) / 4096;
        let alloc_pages: unsafe extern "C" fn(u32, usize, usize, *mut u64) -> usize =
            core::mem::transmute((*bs).allocate_pages);
        let mut dst = (ram_base + 0x0400_0000) & !0xfff;
        if alloc_pages(EFI_ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, pages, &mut dst) != EFI_SUCCESS {
            print(&*st, "FAIL: AllocatePages for kernel failed\r\n");
            return EFI_INVALID_PARAMETER;
        }
        let dst = dst as usize;
        core::ptr::copy_nonoverlapping(kernel.as_ptr(), dst as *mut u8, kernel.len());
        core::ptr::write_bytes((dst + kernel.len()) as *mut u8, 0, image_size - kernel.len());
        clean_dcache(dst, dst + image_size);
        clean_dcache(dtb_ptr, dtb_ptr + dtb_len);

        // 7. GOP framebuffer (optional).
        let mut fb = qeaf_boot_protocol::FramebufferInfo::NONE;
        if let Some(gop) = locate_protocol(bs, &EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID) {
            let mode = (*(gop as *const EfiGraphicsOutputProtocol)).mode;
            if !mode.is_null() {
                let m = &*mode;
                if m.framebuffer_base != 0 && m.horizontal_resolution > 0 && m.vertical_resolution > 0 {
                    fb.addr = m.framebuffer_base;
                    fb.width = m.horizontal_resolution;
                    fb.height = m.vertical_resolution;
                    fb.stride = if m.pixels_per_scan_line > 0 { m.pixels_per_scan_line } else { m.horizontal_resolution };
                    fb.bpp = 32;
                    fb.format = match m.pixel_format {
                        0 => FB_FORMAT_UEFI_RGBX8888,
                        1 => FB_FORMAT_UEFI_BGRX8888,
                        _ => FB_FORMAT_XRGB8888,
                    };
                }
            }
        }

        // 8. Fill BootInfo in static loader memory (survives ExitBootServices).
        let info = core::ptr::addr_of_mut!(BOOT_INFO);
        *info = BootInfo::new();
        (*info).flags = BOOT_FLAG_FROM_UEFI;
        (*info).boot_reason = BOOT_REASON_UEFI;
        (*info).kernel_addr = dst as u64;
        (*info).kernel_size = image_size as u64;
        (*info).dtb_addr = dtb_ptr as u64;
        (*info).dtb_size = dtb_len as u64;
        (*info).ram_base = ram_base;
        (*info).ram_size = ram_size;
        (*info).framebuffer = fb;
        if fb.is_valid() {
            (*info).flags |= BOOT_FLAG_HAS_FRAMEBUFFER;
        }
        if let Some(cpio) = initrd.take() {
            // Keep the cpio buffer alive until after ExitBootServices; we only
            // record its address, so leak the Vec deliberately.
            let p = cpio.as_ptr() as u64;
            (*info).cpio_addr = p;
            (*info).cpio_size = cpio.len() as u64;
            (*info).initrd_addr = p;
            (*info).initrd_size = cpio.len() as u64;
            (*info).flags |= BOOT_FLAG_HAS_INITRD;
            core::mem::forget(cpio);
        }
        if let Some(ref b) = cmdline {
            (*info).set_cmdline(b);
        } else {
            (*info).set_cmdline(DEFAULT_CMDLINE);
        }
        (*info).set_bootloader_name(b"qeaf-uefi");

        // 9. ExitBootServices (retry once with a fresh map per UEFI spec).
        let exit_bs: unsafe extern "C" fn(usize, usize) -> usize =
            core::mem::transmute((*bs).exit_boot_services);
        let mut rc = exit_bs(image_handle, map_key);
        if rc == EFI_INVALID_PARAMETER {
            map_size = 0;
            let _ = get_map(&mut map_size, core::ptr::null_mut(), &mut map_key, &mut desc_size, &mut desc_ver);
            map_buf.clear();
            map_buf.resize(map_size + 16 * desc_size, 0);
            rc = get_map(
                &mut map_size,
                map_buf.as_mut_ptr() as *mut EfiMemoryDescriptor,
                &mut map_key,
                &mut desc_size,
                &mut desc_ver,
            );
            if rc == EFI_SUCCESS {
                rc = exit_bs(image_handle, map_key);
            }
        }
        if rc != EFI_SUCCESS {
            print(&*st, "FAIL: ExitBootServices failed\r\n");
            return rc;
        }

        jump_to_kernel(dst as u64, dtb_ptr as u64, info as u64);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn guid_values_and_layout() {
        assert_eq!(core::mem::size_of::<EfiGuid>(), 16);
        assert_eq!(core::mem::size_of::<EfiMemoryDescriptor>(), 40);
        assert_eq!(EFI_LOADED_IMAGE_PROTOCOL_GUID.data1, 0x5b1b31a1);
        assert_eq!(EFI_DTB_TABLE_GUID.data1, 0xb1b621d5);
    }

    #[test]
    fn ucs2_encodes_ascii_paths() {
        let (s, n) = ucs2("\\EFI\\QEAF\\kernel.bin");
        assert_eq!(n, "\\EFI\\QEAF\\kernel.bin".len());
        assert_eq!(s[n], 0);
        assert_eq!(s[0], b'\\' as u16);
    }
}
