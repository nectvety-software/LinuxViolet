//! Firmware image parsing and verification built on `drv-fw`.
//!
//! The drivers never redistribute firmware blobs; they inspect the slices
//! found on the phone's firmware partitions.  The same parsers are exposed to
//! the OS CLI, the C ABI and Rust services so firmware checks are identical
//! across kernel bring-up, runtime tools and distributed diagnostics.

use std::fs;
use std::path::{Path, PathBuf};

use drv_fw::bdf::BoardData;
use drv_fw::elf::Elf;
use drv_fw::manifest::{mount_point, FirmwareSource, VIOLET_FIRMWARE};
use drv_fw::mdt::{Mdt, SegmentKind};

#[derive(Debug, Clone)]
pub struct SegmentInfo {
    pub index: usize,
    pub kind: &'static str,
    pub file: Option<String>,
    pub file_size: u64,
    pub mem_size: u64,
    pub vaddr: u64,
}

#[derive(Debug, Clone)]
pub struct FirmwareInfo {
    pub path: String,
    pub kind: &'static str,
    pub size: usize,
    pub class: Option<&'static str>,
    pub machine: Option<u16>,
    pub entry: Option<u64>,
    pub relocatable: Option<bool>,
    pub total_mem_size: Option<u64>,
    pub address_range: Option<(u64, u64)>,
    pub version: Option<u32>,
    pub segments: Vec<SegmentInfo>,
}

#[derive(Debug, Clone)]
pub struct ManifestItem {
    pub name: &'static str,
    pub source: &'static str,
    pub mount: &'static str,
    pub required: bool,
    pub purpose: &'static str,
}

#[derive(Debug, Clone)]
pub struct VerifyReport {
    pub path: String,
    pub ok: bool,
    pub segments: usize,
    pub issues: Vec<String>,
}

fn kind_name(k: SegmentKind) -> &'static str {
    match k {
        SegmentKind::Header => "header",
        SegmentKind::Hash => "hash",
        SegmentKind::Load => "load",
        SegmentKind::ZeroFill => "zerofill",
    }
}

fn class_name(c: drv_fw::elf::Class) -> &'static str {
    match c {
        drv_fw::elf::Class::Elf32 => "elf32",
        drv_fw::elf::Class::Elf64 => "elf64",
    }
}

fn err(e: drv_core::Error) -> String {
    format!("{e:?}")
}

/// Inspect a firmware image held in memory. `name` is used only to decide
/// whether an ELF file is a Qualcomm split `.mdt` image.
pub fn inspect_bytes(name: &str, data: &[u8]) -> Result<FirmwareInfo, String> {
    if data.len() >= 4 && data[..4] == drv_fw::elf::ELF_MAGIC {
        let elf = Elf::parse(data).map_err(err)?;
        let mut info = FirmwareInfo {
            path: name.to_string(),
            kind: if name.ends_with(".mdt") { "mdt" } else { "elf" },
            size: data.len(),
            class: Some(class_name(elf.class())),
            machine: Some(elf.machine()),
            entry: Some(elf.entry()),
            relocatable: None,
            total_mem_size: None,
            address_range: None,
            version: None,
            segments: Vec::new(),
        };
        if name.ends_with(".mdt") {
            let mdt = Mdt::parse(data).map_err(err)?;
            info.relocatable = Some(mdt.is_relocatable());
            info.total_mem_size = mdt.total_mem_size().ok();
            info.address_range = mdt.address_range().ok();
            for i in 0..mdt.segment_count() {
                let kind = mdt.segment_kind(i).map_err(err)?;
                let seg = mdt.elf().program_header_metadata(i).map_err(err)?;
                let file = mdt.segment_file(i).map_err(err)?.map(|f| f.to_string());
                info.segments.push(SegmentInfo {
                    index: i,
                    kind: kind_name(kind),
                    file,
                    file_size: seg.file_size,
                    mem_size: seg.mem_size,
                    vaddr: seg.vaddr,
                });
            }
        }
        return Ok(info);
    }
    if let Ok(bd) = BoardData::parse(data) {
        return Ok(FirmwareInfo {
            path: name.to_string(),
            kind: "bdwlan",
            size: data.len(),
            class: None,
            machine: None,
            entry: None,
            relocatable: None,
            total_mem_size: None,
            address_range: None,
            version: Some(bd.version()),
            segments: Vec::new(),
        });
    }
    Err("not a recognized ELF/MDT or WCN3990 board-data image".to_string())
}

pub fn inspect_path(path: &Path) -> Result<FirmwareInfo, String> {
    let data = fs::read(path).map_err(|e| e.to_string())?;
    let name = path.file_name().and_then(|n| n.to_str()).unwrap_or("firmware");
    let mut info = inspect_bytes(name, &data)?;
    info.path = path.display().to_string();
    Ok(info)
}

pub fn manifest_entries() -> Vec<ManifestItem> {
    VIOLET_FIRMWARE
        .iter()
        .map(|e| ManifestItem {
            name: e.name,
            source: match e.source {
                FirmwareSource::FirmwareImage => "firmware_mnt",
                FirmwareSource::VendorFirmware => "vendor_firmware",
            },
            mount: mount_point(e.source),
            required: e.required,
            purpose: e.purpose,
        })
        .collect()
}

/// Verify a split `.mdt` image and the sibling `.bNN` segment files.
pub fn verify_mdt_path(path: &Path) -> Result<VerifyReport, String> {
    let data = fs::read(path).map_err(|e| e.to_string())?;
    let mdt = Mdt::parse(&data).map_err(err)?;
    let parent = path.parent().unwrap_or_else(|| Path::new("."));
    let stem = path
        .file_stem()
        .and_then(|s| s.to_str())
        .ok_or_else(|| "invalid MDT file name".to_string())?;
    let mut issues = Vec::new();
    let mut segments = 0usize;
    for i in 0..mdt.segment_count() {
        let seg = mdt.elf().program_header_metadata(i).map_err(err)?;
        if let Some(fname) = mdt.segment_file(i).map_err(err)? {
            segments += 1;
            let p: PathBuf = parent.join(format!("{stem}.{fname}"));
            match fs::metadata(&p) {
                Ok(md) => {
                    if md.len() != seg.file_size {
                        issues.push(format!(
                            "{}: size {} != expected {}",
                            p.display(),
                            md.len(),
                            seg.file_size
                        ));
                    }
                }
                Err(_) => issues.push(format!("missing {}", p.display())),
            }
        }
    }
    Ok(VerifyReport {
        path: path.display().to_string(),
        ok: issues.is_empty(),
        segments,
        issues,
    })
}

pub fn info_json(info: &FirmwareInfo) -> String {
    use crate::json::{b, s};
    let mut out = String::from("{");
    out.push_str(&format!("\"path\":{},\"kind\":{},\"size\":{}", s(&info.path), s(info.kind), info.size));
    if let Some(c) = info.class {
        out.push_str(&format!(",\"class\":{}", s(c)));
    }
    if let Some(m) = info.machine {
        out.push_str(&format!(",\"machine\":{m}"));
    }
    if let Some(e) = info.entry {
        out.push_str(&format!(",\"entry\":{e}"));
    }
    if let Some(r) = info.relocatable {
        out.push_str(&format!(",\"relocatable\":{}", b(r)));
    }
    if let Some(m) = info.total_mem_size {
        out.push_str(&format!(",\"total_mem_size\":{m}"));
    }
    if let Some((lo, hi)) = info.address_range {
        out.push_str(&format!(",\"address_range\":[{lo},{hi}]"));
    }
    if let Some(v) = info.version {
        out.push_str(&format!(",\"version\":{v}"));
    }
    out.push_str(",\"segments\":[");
    for (i, seg) in info.segments.iter().enumerate() {
        if i > 0 {
            out.push(',');
        }
        out.push_str(&format!(
            "{{\"index\":{},\"kind\":{},\"file\":{},\"file_size\":{},\"mem_size\":{},\"vaddr\":{}}}",
            seg.index,
            s(seg.kind),
            seg.file.as_deref().map(s).unwrap_or_else(|| "null".into()),
            seg.file_size,
            seg.mem_size,
            seg.vaddr
        ));
    }
    out.push_str("]}");
    out
}

pub fn info_text(info: &FirmwareInfo) -> String {
    let mut out = String::new();
    out.push_str(&format!(
        "path: {}\nkind: {}\nsize: {}\n",
        info.path, info.kind, info.size
    ));
    if let Some(c) = info.class {
        out.push_str(&format!("class: {c}\n"));
    }
    if let Some(m) = info.machine {
        out.push_str(&format!("machine: {m}\n"));
    }
    if let Some(e) = info.entry {
        out.push_str(&format!("entry: 0x{e:x}\n"));
    }
    if let Some(r) = info.relocatable {
        out.push_str(&format!("relocatable: {r}\n"));
    }
    if let Some(m) = info.total_mem_size {
        out.push_str(&format!("total_mem_size: {m}\n"));
    }
    if let Some((lo, hi)) = info.address_range {
        out.push_str(&format!("address_range: 0x{lo:x}..0x{hi:x}\n"));
    }
    if let Some(v) = info.version {
        out.push_str(&format!("version: 0x{v:08x}\n"));
    }
    for seg in &info.segments {
        out.push_str(&format!(
            "seg {:02} {:9} vaddr=0x{:x} file={:>8} mem={:>8} {}\n",
            seg.index,
            seg.kind,
            seg.vaddr,
            seg.file_size,
            seg.mem_size,
            seg.file.as_deref().unwrap_or("-")
        ));
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn manifest_lists_all_known_firmware() {
        let m = manifest_entries();
        assert!(m.iter().any(|e| e.name == "adsp.mdt" && e.required));
        assert!(m.iter().any(|e| e.name == "bdwlan.bin"));
        assert!(m.iter().any(|e| e.name == "tas2563_uCDSP.bin" && !e.required));
    }

    #[test]
    fn parses_synthetic_elf_and_bdwlan() {
        let segs: [(u32, u64, u64, &[u8]); 2] = [
            (1, 0, 0x1000, b"data"),
            (1, 0x1000, 0, b""),
        ];
        let elf = drv_fw::elf::build_elf32(0x1000, &segs);
        let info = inspect_bytes("wlanmdsp.mbn", &elf).unwrap();
        assert_eq!(info.kind, "elf");
        assert_eq!(info.class, Some("elf32"));
        assert!(info.machine.is_some());

        let mut bd = 0x0404_0001u32.to_le_bytes().to_vec();
        bd.resize(64, 0x5a);
        let info = inspect_bytes("bdwlan.bin", &bd).unwrap();
        assert_eq!(info.kind, "bdwlan");
        assert_eq!(info.version, Some(0x0404_0001));
    }

    #[test]
    fn rejects_unknown_image() {
        assert!(inspect_bytes("nope.bin", b"not firmware").is_err());
    }

    #[test]
    fn verifies_mdt_segment_files() {
        let n = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("nova-drives-mdt-{n}"));
        fs::create_dir_all(&dir).unwrap();
        let segs: [(u32, u64, u64, &[u8]); 2] = [
            (1, 0, 0, b"abc"),
            (1, 0x1000, 0x2 << 24, b"de"),
        ];
        let mdt = drv_fw::elf::build_elf32(0, &segs);
        let path = dir.join("adsp.mdt");
        fs::write(&path, &mdt).unwrap();
        fs::write(dir.join("adsp.b00"), b"abc").unwrap();
        fs::write(dir.join("adsp.b01"), b"de").unwrap();
        let rep = verify_mdt_path(&path).unwrap();
        assert!(rep.ok, "{:?}", rep.issues);
        assert_eq!(rep.segments, 2);

        fs::remove_file(dir.join("adsp.b01")).unwrap();
        let rep = verify_mdt_path(&path).unwrap();
        assert!(!rep.ok);
        assert!(rep.issues.iter().any(|i| i.contains("adsp.b01")));
        let _ = fs::remove_dir_all(dir);
    }

    #[test]
    fn inspects_split_mdt_with_offsets_outside_the_header_file() {
        let mut img = drv_fw::elf::build_elf32(
            0,
            &[
                (0, 0, 0x0700_0000, &[0; 4]),
                (1, 0x95a0_1000, 0, &[0; 4]),
            ],
        );
        let phoff = u32::from_le_bytes(img[28..32].try_into().unwrap()) as usize;
        // segment 1 is stored in adsp.b01 at offset 4096 of the combined image
        img[phoff + 32 + 4..phoff + 32 + 8].copy_from_slice(&4096u32.to_le_bytes());
        let info = inspect_bytes("adsp.mdt", &img).unwrap();
        assert_eq!(info.kind, "mdt");
        assert_eq!(info.segments.len(), 2);
        assert_eq!(info.segments[1].kind, "load");
        assert_eq!(info.segments[1].file.as_deref(), Some("b01"));
        assert_eq!(info.segments[1].file_size, 4);
    }
}
