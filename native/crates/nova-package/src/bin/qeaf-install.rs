//! Native compatibility installer for Nova Files' line-oriented QEAF protocol.
//!
//! Files invokes `/usr/bin/qeaf-install <package>` and expects VERIFY, STAGE,
//! ERROR, and INSTALL-OK lines. This replaces the legacy shell installer in
//! Nova Native without unzip/awk/Alpine tools.

use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::process::Command;

use nova_package::app::AppManifest;
use nova_package::crypto::{hex, sha256};
use nova_package::json::{self, Json};
use nova_package::zip::{Zip, DEV_KEY, SIG_HEADER};
use nova_package::{AppInstaller, PublisherSignature};

const VQEA_SIG_HEADER: &[u8] = b"VQEAF-VQEA-V1";

fn json_str<'a>(obj: &'a Json, key: &str) -> Option<&'a str> {
    obj.get(key).and_then(Json::as_str)
}

struct Failure {
    code: String,
    message: String,
}

fn failure(code: impl Into<String>, message: impl Into<String>) -> Failure {
    Failure {
        code: code.into(),
        message: message.into().replace(['\n', '\r'], " "),
    }
}

fn verify_qeapp(path: &Path) -> Result<AppManifest, Failure> {
    let data = fs::read(path)
        .map_err(|e| failure("PACKAGE_NOT_FOUND", format!("{}: {e}", path.display())))?;
    let zip = Zip::read(&data).map_err(|e| failure("PACKAGE_INVALID", e))?;
    zip.verify_signature(DEV_KEY, SIG_HEADER)
        .map_err(|e| failure("SIGNATURE_INVALID", e))?;
    let entry = zip
        .find("manifest.json")
        .ok_or_else(|| failure("MANIFEST_MISSING", "Gói không có manifest.json"))?;
    let json = zip
        .read_entry(entry)
        .map_err(|e| failure("PACKAGE_INVALID", e))?;
    let manifest = AppManifest::from_json(&String::from_utf8_lossy(&json))
        .map_err(|e| failure("MANIFEST_INVALID", e))?;
    manifest.validate().map_err(|e| {
        if e.contains("architecture") {
            failure("ARCH_UNSUPPORTED", e)
        } else {
            failure("MANIFEST_INVALID", e)
        }
    })?;
    if zip.find(&manifest.entry).is_none() {
        return Err(failure(
            "ENTRY_MISSING",
            format!("entry not in package: {}", manifest.entry),
        ));
    }
    if let Some(icon) = &manifest.icon {
        if zip.find(icon).is_none() {
            return Err(failure(
                "ICON_MISSING",
                format!("icon not in package: {icon}"),
            ));
        }
    }
    Ok(manifest)
}

fn verify_vqea(path: &Path) -> Result<(Zip, String), Failure> {
    let data = fs::read(path)
        .map_err(|e| failure("PACKAGE_NOT_FOUND", format!("{}: {e}", path.display())))?;
    let zip = Zip::read(&data).map_err(|e| failure("PACKAGE_INVALID", e))?;
    zip.verify_signature(DEV_KEY, VQEA_SIG_HEADER)
        .map_err(|e| failure("VQEA_SIGNATURE_INVALID", e))?;
    let entry = zip
        .find("manifest.vqea.json")
        .ok_or_else(|| failure("MANIFEST_MISSING", "Gói .vqea thiếu manifest.vqea.json"))?;
    let body = zip
        .read_entry(entry)
        .map_err(|e| failure("PACKAGE_INVALID", e))?;
    let text = String::from_utf8(body)
        .map_err(|_| failure("MANIFEST_INVALID", "manifest.vqea.json không phải UTF-8"))?;
    let manifest = json::parse(&text).map_err(|e| failure("MANIFEST_INVALID", e))?;
    if json_str(&manifest, "format") != Some("vqea")
        || manifest.get("format_version").and_then(Json::as_u64) != Some(1)
    {
        return Err(failure("MANIFEST_INVALID", "Định dạng .vqea không hợp lệ"));
    }
    let payload_path = json_str(&manifest, "entry")
        .ok_or_else(|| failure("MANIFEST_INVALID", "manifest.vqea.json thiếu entry"))?;
    let package = manifest
        .get("package")
        .ok_or_else(|| failure("MANIFEST_INVALID", "manifest.vqea.json thiếu package"))?;
    let package_path = json_str(package, "path")
        .ok_or_else(|| failure("MANIFEST_INVALID", "manifest.vqea.json thiếu package.path"))?;
    let want_sha = json_str(package, "sha256").ok_or_else(|| {
        failure(
            "MANIFEST_INVALID",
            "manifest.vqea.json thiếu package.sha256",
        )
    })?;
    let want_size = package
        .get("size")
        .and_then(Json::as_u64)
        .ok_or_else(|| failure("MANIFEST_INVALID", "manifest.vqea.json thiếu package.size"))?;
    if payload_path != package_path
        || payload_path.is_empty()
        || payload_path.starts_with('/')
        || payload_path.contains('\\')
        || payload_path.split('/').any(|part| part == "..")
    {
        return Err(failure(
            "MANIFEST_INVALID",
            "Đường dẫn payload .vqea không hợp lệ",
        ));
    }
    let payload = zip.find(payload_path).ok_or_else(|| {
        failure(
            "PAYLOAD_MISSING",
            format!("Không tìm thấy payload {payload_path}"),
        )
    })?;
    if payload.uncomp_size != want_size {
        return Err(failure(
            "PAYLOAD_SIZE_MISMATCH",
            "Kích thước payload không khớp manifest.vqea.json",
        ));
    }
    let bytes = zip
        .read_entry(payload)
        .map_err(|e| failure("PACKAGE_INVALID", e))?;
    if hex(&sha256(&bytes)) != want_sha {
        return Err(failure(
            "PAYLOAD_HASH_INVALID",
            "SHA-256 payload không khớp manifest.vqea.json",
        ));
    }
    Ok((zip, payload_path.to_string()))
}

fn extract_vqea_extras(zip: &Zip, app_dir: &Path) -> Result<(), Failure> {
    for entry in &zip.entries {
        if !(entry.name.starts_with("fonts/") || entry.name.starts_with("advanced/"))
            || entry.name.ends_with('/')
        {
            continue;
        }
        let rel = Path::new(&entry.name);
        if rel.is_absolute() || entry.name.split('/').any(|part| part == "..") {
            return Err(failure(
                "PACKAGE_INVALID",
                "Đường dẫn tệp bổ sung .vqea không hợp lệ",
            ));
        }
        let target = app_dir.join(rel);
        if let Some(parent) = target.parent() {
            fs::create_dir_all(parent).map_err(|e| failure("INSTALL_FAILED", e.to_string()))?;
        }
        let bytes = zip
            .read_entry(entry)
            .map_err(|e| failure("PACKAGE_INVALID", e))?;
        fs::write(&target, bytes).map_err(|e| failure("INSTALL_FAILED", e.to_string()))?;
    }
    Ok(())
}

fn verifier(root: &Path) -> Option<PathBuf> {
    if let Some(path) = std::env::var_os("QEAF_VERIFY_BIN") {
        return Some(path.into());
    }
    let path = root.join("usr/bin/qeaf-verify");
    path.is_file().then_some(path)
}

fn verify_with_helper(path: &Path, root: &Path) -> Result<Option<Vec<String>>, Failure> {
    let Some(bin) = verifier(root) else {
        return Ok(None);
    };
    let output = Command::new(&bin)
        .arg(path)
        .output()
        .map_err(|e| failure("VERIFIER_FAILED", format!("{}: {e}", bin.display())))?;
    let stdout = String::from_utf8_lossy(&output.stdout);
    let lines: Vec<String> = stdout.lines().map(str::to_string).collect();
    if !output.status.success() {
        if let Some(line) = lines.iter().find(|line| line.starts_with("ERROR ")) {
            let mut fields = line.splitn(3, ' ');
            let _ = fields.next();
            let code = fields.next().unwrap_or("VERIFY_FAILED");
            let message = fields.next().unwrap_or("Xác minh gói thất bại");
            return Err(failure(code, message));
        }
        return Err(failure("VERIFY_FAILED", "Xác minh gói thất bại"));
    }
    Ok(Some(lines))
}

fn rust_verify_lines(m: &AppManifest) -> Vec<String> {
    vec![
        "VERIFY type=QEAPP".into(),
        format!("VERIFY id={}", m.id),
        format!("VERIFY name={}", m.name.replace(['\n', '\r', ' '], "_")),
        format!("VERIFY version={}", m.version),
        format!("VERIFY entry={}", m.entry),
        format!("VERIFY abi={}", m.abi_version),
        "VERIFY arch=arm64".into(),
        "VERIFY signed=1".into(),
        "VERIFY signature=hmac-sha256".into(),
        "VERIFY publisher_signed=0".into(),
        "VERIFY publisher_fingerprint=".into(),
        "VERIFY publisher_trusted=0".into(),
        format!("VERIFY permissions={}", m.permissions.join(",")),
        "OK".into(),
    ]
}

fn verify_value(lines: &[String], key: &str) -> String {
    let prefix = format!("VERIFY {key}=");
    lines
        .iter()
        .find_map(|line| line.strip_prefix(&prefix).map(str::to_string))
        .unwrap_or_default()
}

fn publisher_signature(lines: &[String]) -> PublisherSignature {
    PublisherSignature {
        signed: verify_value(lines, "publisher_signed") == "1",
        key_id: verify_value(lines, "publisher_key_id"),
        name: verify_value(lines, "publisher_name"),
        fingerprint: verify_value(lines, "publisher_fingerprint"),
        trusted: verify_value(lines, "publisher_trusted") == "1",
    }
}

fn main() {
    let mut root = PathBuf::from(std::env::var_os("NOVA_ROOT").unwrap_or_else(|| "/".into()));
    let mut allow_downgrade = false;
    let mut verify_only = false;
    let mut package = None;
    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--root" => match args.next() {
                Some(path) => root = path.into(),
                None => {
                    println!("ERROR ARG --root cần đường dẫn");
                    std::process::exit(1);
                }
            },
            "--allow-downgrade" => allow_downgrade = true,
            "--verify-only" => verify_only = true,
            "--help" | "-h" => {
                println!("usage: qeaf-install [--verify-only] [--allow-downgrade] [--root ROOT] <package.qeapp|package.vqea>");
                return;
            }
            value if value.starts_with('-') => {
                println!("ERROR ARG Tùy chọn không hợp lệ: {value}");
                std::process::exit(1);
            }
            value if package.is_none() => package = Some(PathBuf::from(value)),
            _ => {
                println!("ERROR ARG Chỉ nhận một tệp gói");
                std::process::exit(1);
            }
        }
    }
    let Some(package) = package else {
        println!("ERROR ARG usage: qeaf-install <package.qeapp|package.vqea>");
        std::process::exit(1);
    };
    let package_type = package
        .extension()
        .and_then(|s| s.to_str())
        .unwrap_or("")
        .to_ascii_lowercase();
    if package_type != "qeapp" && package_type != "vqea" {
        println!("ERROR FORMAT_UNSUPPORTED Nova Native installer nhận gói .qeapp hoặc .vqea");
        std::process::exit(1);
    }
    let path_text = package.to_string_lossy();
    if path_text.contains("/Downloads/")
        && fs::read_to_string(root.join("opt/state/unknown_sources"))
            .unwrap_or_else(|_| "1".into())
            .trim()
            == "0"
    {
        println!(
            "ERROR UNKNOWN_SOURCES_DISABLED Cài đặt từ nguồn không xác định đang tắt trong Cài đặt"
        );
        std::process::exit(1);
    }

    let Some(name) = package.file_name().and_then(|s| s.to_str()) else {
        println!("ERROR PACKAGE_INVALID Tên tệp gói không hợp lệ");
        std::process::exit(1);
    };
    let size = fs::metadata(&package).map(|m| m.len()).unwrap_or(0);
    let type_name = if package_type == "vqea" {
        "VQEA"
    } else {
        "QEAPP"
    };
    println!("META name={name} version=? size={size} type={type_name}");
    println!("STAGE verify");
    let _ = io::stdout().flush();

    let outer_lines = match verify_with_helper(&package, &root) {
        Ok(lines) => lines,
        Err(e) => {
            println!("ERROR {} {}", e.code, e.message);
            std::process::exit(1);
        }
    };
    let (install_package, outer_zip, temp_package) = if package_type == "vqea" {
        let (zip, payload_path) = match verify_vqea(&package) {
            Ok(v) => v,
            Err(e) => {
                println!("ERROR {} {}", e.code, e.message);
                std::process::exit(1);
            }
        };
        let payload = match zip
            .find(&payload_path)
            .and_then(|entry| zip.read_entry(entry).ok())
        {
            Some(bytes) => bytes,
            None => {
                println!("ERROR PAYLOAD_MISSING Không đọc được payload .vqea");
                std::process::exit(1);
            }
        };
        let temp = root.join(format!(
            "opt/state/.qeaf-inner-{}.qeapp",
            std::process::id()
        ));
        if let Some(parent) = temp.parent() {
            if let Err(e) = fs::create_dir_all(parent) {
                println!("ERROR INSTALL_FAILED {e}");
                std::process::exit(1);
            }
        }
        if let Err(e) = fs::write(&temp, payload) {
            println!("ERROR INSTALL_FAILED {e}");
            std::process::exit(1);
        }
        (temp.clone(), Some(zip), Some(temp))
    } else {
        (package.clone(), None, None)
    };

    let verified_lines = if package_type == "vqea" {
        match verify_with_helper(&install_package, &root) {
            Ok(lines) => lines,
            Err(e) => {
                if let Some(temp) = &temp_package {
                    let _ = fs::remove_file(temp);
                }
                println!("ERROR {} {}", e.code, e.message);
                std::process::exit(1);
            }
        }
    } else {
        outer_lines
    };
    let manifest = match verify_qeapp(&install_package) {
        Ok(m) => m,
        Err(e) => {
            if let Some(temp) = &temp_package {
                let _ = fs::remove_file(temp);
            }
            println!("ERROR {} {}", e.code, e.message);
            std::process::exit(1);
        }
    };
    let lines = verified_lines.unwrap_or_else(|| rust_verify_lines(&manifest));
    let publisher = publisher_signature(&lines);
    for line in lines {
        println!("{line}");
    }
    println!(
        "META name={name} version={} size={size} type={type_name}",
        manifest.version
    );
    if verify_only {
        if let Some(temp) = &temp_package {
            let _ = fs::remove_file(temp);
        }
        println!(
            "VERIFY-ONLY {} {} hmac-sha256",
            manifest.id, manifest.version
        );
        return;
    }

    println!("STAGE structure");
    println!("STAGE extract");
    let _ = io::stdout().flush();
    match AppInstaller::new(&root).install_with_publisher(
        &install_package,
        allow_downgrade,
        &publisher,
    ) {
        Ok(report) => {
            println!("STAGE register");
            if let Some(zip) = &outer_zip {
                if let Err(e) =
                    extract_vqea_extras(zip, &root.join("opt/apps").join(&report.manifest.id))
                {
                    if let Some(temp) = &temp_package {
                        let _ = fs::remove_file(temp);
                    }
                    println!("ERROR {} {}", e.code, e.message);
                    std::process::exit(1);
                }
            }
            if let Some(temp) = &temp_package {
                let _ = fs::remove_file(temp);
            }
            println!("STAGE finalize");
            println!("INSTALL-OK {}", report.manifest.id);
        }
        Err(e) => {
            if let Some(temp) = &temp_package {
                let _ = fs::remove_file(temp);
            }
            let code = if e.contains("version downgrade") {
                "VERSION_DOWNGRADE"
            } else if e.contains("unsupported architecture") {
                "ARCH_UNSUPPORTED"
            } else if e.to_ascii_lowercase().contains("signature") {
                "SIGNATURE_MISMATCH"
            } else {
                "INSTALL_FAILED"
            };
            println!("ERROR {code} {e}");
            std::process::exit(1);
        }
    }
}
