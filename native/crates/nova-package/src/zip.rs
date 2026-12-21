//! Minimal ZIP reader (stored + deflate) for `.qeapp` / `.vqea` packages,
//! including the QEAF HMAC-SHA256 `SIGNATURE` check used by the SDK.

use crate::crypto::{hex, hmac_sha256};
use crate::inflate::inflate;

/// Development HMAC key compiled into the OS verifier (qeaf-verify.c).
pub const DEV_KEY: &[u8] = b"VQEAF-QEAPP-DEV-KEY-2026";
/// Header covered by the `.qeapp` SIGNATURE (NUL-terminated in the HMAC).
pub const SIG_HEADER: &[u8] = b"VQEAF-QEAPP-V1";

fn u16le(d: &[u8], o: usize) -> Option<u16> {
    Some(u16::from_le_bytes(d.get(o..o + 2)?.try_into().ok()?))
}

fn u32le(d: &[u8], o: usize) -> Option<u32> {
    Some(u32::from_le_bytes(d.get(o..o + 4)?.try_into().ok()?))
}

pub fn crc32(data: &[u8]) -> u32 {
    let mut table = [0u32; 256];
    for (i, slot) in table.iter_mut().enumerate() {
        let mut c = i as u32;
        for _ in 0..8 {
            c = if c & 1 != 0 {
                0xEDB88320 ^ (c >> 1)
            } else {
                c >> 1
            };
        }
        *slot = c;
    }
    let mut crc = 0xFFFF_FFFFu32;
    for b in data {
        crc = table[((crc ^ *b as u32) & 0xFF) as usize] ^ (crc >> 8);
    }
    crc ^ 0xFFFF_FFFF
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ZipEntry {
    pub name: String,
    pub method: u16,
    pub crc: u32,
    pub comp_size: u64,
    pub uncomp_size: u64,
    pub local_offset: u64,
}

pub struct Zip {
    pub entries: Vec<ZipEntry>,
    data: Vec<u8>,
}

impl Zip {
    pub fn read(data: &[u8]) -> Result<Self, String> {
        if data.len() < 22 {
            return Err("zip: too short".into());
        }
        let mut eocd = None;
        let lowest = data.len().saturating_sub(22 + 0xFFFF);
        for i in (lowest..=data.len() - 22).rev() {
            if u32le(data, i) == Some(0x06054b50) {
                eocd = Some(i);
                break;
            }
        }
        let eocd = eocd.ok_or("zip: end of central directory not found")?;
        let count = u16le(data, eocd + 10).ok_or("zip: truncated EOCD")? as usize;
        let cd_size = u32le(data, eocd + 12).ok_or("zip: truncated EOCD")? as usize;
        let cd_off = u32le(data, eocd + 16).ok_or("zip: truncated EOCD")? as usize;
        if count == 0xFFFF || cd_size == 0xFFFF_FFFF || cd_off == 0xFFFF_FFFF {
            return Err("zip: ZIP64 is not supported".into());
        }
        if cd_off
            .checked_add(cd_size)
            .map(|e| e > data.len())
            .unwrap_or(true)
        {
            return Err("zip: central directory outside the file".into());
        }
        let mut entries = Vec::with_capacity(count);
        let mut off = cd_off;
        for _ in 0..count {
            if u32le(data, off) != Some(0x02014b50) {
                return Err("zip: bad central directory header".into());
            }
            let method = u16le(data, off + 10).ok_or("zip: truncated entry")?;
            let crc = u32le(data, off + 16).ok_or("zip: truncated entry")?;
            let comp_size = u32le(data, off + 20).ok_or("zip: truncated entry")? as u64;
            let uncomp_size = u32le(data, off + 24).ok_or("zip: truncated entry")? as u64;
            let name_len = u16le(data, off + 28).ok_or("zip: truncated entry")? as usize;
            let extra_len = u16le(data, off + 30).ok_or("zip: truncated entry")? as usize;
            let comment_len = u16le(data, off + 32).ok_or("zip: truncated entry")? as usize;
            let local_offset = u32le(data, off + 42).ok_or("zip: truncated entry")? as u64;
            let name_bytes = data
                .get(off + 46..off + 46 + name_len)
                .ok_or("zip: truncated name")?;
            let name = String::from_utf8_lossy(name_bytes).into_owned();
            if name.is_empty()
                || name.contains('\u{FFFD}')
                || name.contains('\\')
                || name.starts_with('/')
                || name.split('/').any(|p| p == "..")
            {
                return Err(format!("zip: unsafe entry name {name:?}"));
            }
            entries.push(ZipEntry {
                name,
                method,
                crc,
                comp_size,
                uncomp_size,
                local_offset,
            });
            off += 46 + name_len + extra_len + comment_len;
        }
        Ok(Zip {
            entries,
            data: data.to_vec(),
        })
    }

    pub fn find(&self, name: &str) -> Option<&ZipEntry> {
        self.entries.iter().find(|e| e.name == name)
    }

    pub fn read_entry(&self, e: &ZipEntry) -> Result<Vec<u8>, String> {
        let off = e.local_offset as usize;
        if u32le(&self.data, off) != Some(0x04034b50) {
            return Err(format!("zip: bad local header for {}", e.name));
        }
        let name_len = u16le(&self.data, off + 26).ok_or("zip: truncated local header")? as usize;
        let extra_len = u16le(&self.data, off + 28).ok_or("zip: truncated local header")? as usize;
        let start = off + 30 + name_len + extra_len;
        let end = start
            .checked_add(e.comp_size as usize)
            .filter(|end| *end <= self.data.len())
            .ok_or("zip: entry data outside the file")?;
        let raw = &self.data[start..end];
        let out = match e.method {
            0 => raw.to_vec(),
            8 => inflate(raw, e.uncomp_size as usize)?,
            m => return Err(format!("zip: unsupported compression method {m}")),
        };
        if out.len() as u64 != e.uncomp_size {
            return Err(format!("zip: size mismatch for {}", e.name));
        }
        if crc32(&out) != e.crc {
            return Err(format!("zip: CRC mismatch for {}", e.name));
        }
        Ok(out)
    }

    /// HMAC-SHA256 `SIGNATURE`, byte-compatible with qeaf-verify.c: header +
    /// NUL, then every entry in central-directory order except SIGNATURE as
    /// `name + NUL + u32le(uncompressed size) + data`.
    pub fn verify_signature(&self, key: &[u8], header: &[u8]) -> Result<(), String> {
        let sig_entry = self.find("SIGNATURE").ok_or("SIGNATURE is missing")?;
        let sig_raw = self.read_entry(sig_entry)?;
        let sig_text = String::from_utf8(sig_raw).map_err(|_| "SIGNATURE is not UTF-8")?;
        let sig_text = sig_text.trim();
        if sig_text.len() != 64
            || !sig_text
                .chars()
                .all(|c| c.is_ascii_hexdigit() && !c.is_ascii_uppercase())
        {
            return Err("SIGNATURE must be 64 lowercase hex characters".into());
        }
        let mut blob = Vec::new();
        blob.extend_from_slice(header);
        blob.push(0);
        for e in &self.entries {
            if e.name == "SIGNATURE" {
                continue;
            }
            let data = self.read_entry(e)?;
            blob.extend_from_slice(e.name.as_bytes());
            blob.push(0);
            blob.extend_from_slice(&(data.len() as u32).to_le_bytes());
            blob.extend_from_slice(&data);
        }
        let want = hex(&hmac_sha256(key, &blob));
        if want == sig_text {
            Ok(())
        } else {
            Err("SIGNATURE is invalid or the package was modified".into())
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn stored_zip(files: &[(&str, &[u8])]) -> Vec<u8> {
        let mut out = Vec::new();
        let mut central = Vec::new();
        for (name, data) in files {
            let off = out.len() as u32;
            let crc = crc32(data);
            let mut local = Vec::new();
            local.extend_from_slice(&0x04034b50u32.to_le_bytes());
            local.extend_from_slice(&20u16.to_le_bytes());
            local.extend_from_slice(&0u16.to_le_bytes());
            local.extend_from_slice(&0u16.to_le_bytes());
            local.extend_from_slice(&0u16.to_le_bytes());
            local.extend_from_slice(&0u16.to_le_bytes());
            local.extend_from_slice(&crc.to_le_bytes());
            local.extend_from_slice(&(data.len() as u32).to_le_bytes());
            local.extend_from_slice(&(data.len() as u32).to_le_bytes());
            local.extend_from_slice(&(name.len() as u16).to_le_bytes());
            local.extend_from_slice(&0u16.to_le_bytes());
            local.extend_from_slice(name.as_bytes());
            local.extend_from_slice(data);
            out.extend_from_slice(&local);

            central.extend_from_slice(&0x02014b50u32.to_le_bytes());
            central.extend_from_slice(&20u16.to_le_bytes());
            central.extend_from_slice(&20u16.to_le_bytes());
            central.extend_from_slice(&0u16.to_le_bytes());
            central.extend_from_slice(&0u16.to_le_bytes());
            central.extend_from_slice(&0u16.to_le_bytes());
            central.extend_from_slice(&0u16.to_le_bytes());
            central.extend_from_slice(&crc.to_le_bytes());
            central.extend_from_slice(&(data.len() as u32).to_le_bytes());
            central.extend_from_slice(&(data.len() as u32).to_le_bytes());
            central.extend_from_slice(&(name.len() as u16).to_le_bytes());
            central.extend_from_slice(&0u16.to_le_bytes());
            central.extend_from_slice(&0u16.to_le_bytes());
            central.extend_from_slice(&0u16.to_le_bytes());
            central.extend_from_slice(&0u16.to_le_bytes());
            central.extend_from_slice(&0u32.to_le_bytes());
            central.extend_from_slice(&off.to_le_bytes());
            central.extend_from_slice(name.as_bytes());
        }
        let cd_off = out.len() as u32;
        out.extend_from_slice(&central);
        out.extend_from_slice(&0x06054b50u32.to_le_bytes());
        out.extend_from_slice(&0u16.to_le_bytes());
        out.extend_from_slice(&0u16.to_le_bytes());
        out.extend_from_slice(&(files.len() as u16).to_le_bytes());
        out.extend_from_slice(&(files.len() as u16).to_le_bytes());
        out.extend_from_slice(&(central.len() as u32).to_le_bytes());
        out.extend_from_slice(&cd_off.to_le_bytes());
        out.extend_from_slice(&0u16.to_le_bytes());
        out
    }

    #[test]
    fn crc_vector() {
        assert_eq!(crc32(b"123456789"), 0xCBF43926);
    }

    #[test]
    fn reads_stored_entries() {
        let blob = stored_zip(&[("a.txt", b"hello"), ("dir/b.bin", &[0, 1, 2])]);
        let z = Zip::read(&blob).unwrap();
        assert_eq!(z.entries.len(), 2);
        assert_eq!(z.read_entry(z.find("a.txt").unwrap()).unwrap(), b"hello");
        assert_eq!(
            z.read_entry(z.find("dir/b.bin").unwrap()).unwrap(),
            vec![0, 1, 2]
        );
    }

    #[test]
    fn rejects_corruption_and_traversal_names() {
        let mut blob = stored_zip(&[("a.txt", b"hello")]);
        let pos = blob.windows(5).position(|w| w == b"hello").unwrap();
        blob[pos] = b'x';
        let z = Zip::read(&blob).unwrap();
        assert!(z.read_entry(z.find("a.txt").unwrap()).is_err());
        let blob = stored_zip(&[("../evil", b"x")]);
        assert!(Zip::read(&blob).is_err());
        assert!(Zip::read(b"not a zip").is_err());
        let zip64 = stored_zip(&[("a", b"x")]);
        let mut z64 = zip64.clone();
        let eocd = z64
            .windows(4)
            .rposition(|w| w == [0x50, 0x4b, 0x05, 0x06])
            .unwrap();
        z64[eocd + 10] = 0xff;
        z64[eocd + 11] = 0xff;
        assert!(Zip::read(&z64).is_err());
    }

    /// Real signed package from the repo: exercises deflate, CRC and HMAC.
    #[test]
    fn real_qeapp_signature_and_entries() {
        let path = concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/../../rootfs-overlay/usr/share/qeaf/preload/vqeaf-store.qeapp"
        );
        let Ok(data) = std::fs::read(path) else {
            eprintln!("skipping: {path} not present");
            return;
        };
        let z = Zip::read(&data).unwrap();
        z.verify_signature(DEV_KEY, SIG_HEADER).unwrap();
        assert!(z.verify_signature(b"wrong", SIG_HEADER).is_err());
        let manifest = z.read_entry(z.find("manifest.json").unwrap()).unwrap();
        let text = String::from_utf8(manifest).unwrap();
        assert!(text.contains("\"id\": \"org.vqeaf.store\""), "{text}");
        for e in &z.entries {
            if e.name == "SIGNATURE" {
                continue;
            }
            z.read_entry(e).unwrap();
        }
    }
}
