//! Minimal POSIX ustar reader/writer (no external crates).
//!
//! Supports regular files and directories, the ustar prefix field for long
//! names, and rejects anything malformed instead of guessing.

const BLOCK: usize = 512;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TarEntry {
    pub name: String,
    pub mode: u32,
    pub data: Vec<u8>,
    pub dir: bool,
}

impl TarEntry {
    pub fn file(name: impl Into<String>, data: Vec<u8>, mode: u32) -> Self {
        TarEntry {
            name: name.into(),
            mode,
            data,
            dir: false,
        }
    }

    pub fn dir(name: impl Into<String>, mode: u32) -> Self {
        TarEntry {
            name: name.into(),
            mode,
            data: Vec::new(),
            dir: true,
        }
    }
}

fn oct_field(buf: &[u8]) -> Result<u64, String> {
    let end = buf.iter().position(|b| *b == 0).unwrap_or(buf.len());
    let text = std::str::from_utf8(&buf[..end])
        .map_err(|_| "non-ASCII octal field".to_string())?
        .trim();
    if text.is_empty() {
        return Ok(0);
    }
    u64::from_str_radix(text, 8).map_err(|_| format!("bad octal field: {text:?}"))
}

fn put_oct(dst: &mut [u8], value: u64) {
    let text = format!("{:0width$o}", value, width = dst.len() - 1);
    let bytes = text.as_bytes();
    let n = bytes.len().min(dst.len() - 1);
    dst[..n].copy_from_slice(&bytes[..n]);
    dst[n] = 0;
}

fn checksum(header: &[u8]) -> u32 {
    header
        .iter()
        .enumerate()
        .map(|(i, b)| {
            if (148..156).contains(&i) {
                b' ' as u32
            } else {
                *b as u32
            }
        })
        .sum()
}

fn split_name(name: &str) -> Result<(&str, &str), String> {
    if name.len() <= 100 {
        return Ok(("", name));
    }
    // ustar prefix (<=155) + name (<=100), split at a slash.
    for i in (0..name.len()).rev() {
        if name.as_bytes()[i] != b'/' {
            continue;
        }
        let (prefix, rest) = (&name[..i], &name[i + 1..]);
        if !rest.is_empty() && rest.len() <= 100 && prefix.len() <= 155 {
            return Ok((prefix, rest));
        }
    }
    Err(format!("tar path too long for ustar: {name}"))
}

pub fn tar_write(entries: &[TarEntry]) -> Vec<u8> {
    let mut out = Vec::new();
    for e in entries {
        let name = if e.dir && !e.name.ends_with('/') {
            format!("{}/", e.name)
        } else {
            e.name.clone()
        };
        let (prefix, short) = split_name(&name).unwrap_or(("", name.as_str()));
        let mut h = [0u8; BLOCK];
        h[..short.len()].copy_from_slice(short.as_bytes());
        put_oct(&mut h[100..108], e.mode as u64);
        put_oct(&mut h[108..116], 0);
        put_oct(&mut h[116..124], 0);
        put_oct(&mut h[124..136], e.data.len() as u64);
        put_oct(&mut h[136..148], 0);
        h[148..156].fill(b' ');
        h[156] = if e.dir { b'5' } else { b'0' };
        h[257..263].copy_from_slice(b"ustar\0");
        h[263..265].copy_from_slice(b"00");
        if !prefix.is_empty() {
            h[345..345 + prefix.len()].copy_from_slice(prefix.as_bytes());
        }
        let sum = checksum(&h);
        let text = format!("{sum:06o}\0 ");
        h[148..156].copy_from_slice(text.as_bytes());
        out.extend_from_slice(&h);
        out.extend_from_slice(&e.data);
        let pad = (BLOCK - e.data.len() % BLOCK) % BLOCK;
        out.extend(std::iter::repeat(0u8).take(pad));
    }
    out.extend(std::iter::repeat(0u8).take(2 * BLOCK));
    out
}

pub fn tar_read(data: &[u8]) -> Result<Vec<TarEntry>, String> {
    let mut out = Vec::new();
    let mut off = 0usize;
    let mut terminated = false;
    while off + BLOCK <= data.len() {
        let h = &data[off..off + BLOCK];
        if h.iter().all(|b| *b == 0) {
            terminated = true;
            break;
        }
        let stored = oct_field(&h[148..156])? as u32;
        if stored != checksum(h) {
            return Err("tar header checksum mismatch".into());
        }
        let size = oct_field(&h[124..136])? as usize;
        let mode = oct_field(&h[100..108])? as u32;
        let kind = h[156];
        let end = h.iter().position(|b| *b == 0).unwrap_or(100);
        let name = String::from_utf8_lossy(&h[..end]).into_owned();
        let pend = h[345..].iter().position(|b| *b == 0).unwrap_or(155);
        let prefix = String::from_utf8_lossy(&h[345..345 + pend]).into_owned();
        let full = if prefix.is_empty() {
            name
        } else {
            format!("{prefix}/{name}")
        };
        let start = off + BLOCK;
        if start + size > data.len() {
            return Err(format!("tar entry truncated: {full}"));
        }
        let body = data[start..start + size].to_vec();
        match kind {
            b'0' | 0 => out.push(TarEntry {
                name: full,
                mode,
                data: body,
                dir: false,
            }),
            b'5' => out.push(TarEntry {
                name: full.trim_end_matches('/').to_string(),
                mode,
                data: Vec::new(),
                dir: true,
            }),
            _ => { /* skip metadata entries we never write */ }
        }
        off = start + size.div_ceil(BLOCK) * BLOCK;
    }
    if !terminated {
        return Err("tar archive is not terminated".into());
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn roundtrips_files_and_dirs() {
        let entries = vec![
            TarEntry::dir("payload", 0o755),
            TarEntry::file("payload/a.txt", b"hello".to_vec(), 0o644),
            TarEntry::file("payload/empty", Vec::new(), 0o600),
        ];
        let blob = tar_write(&entries);
        assert_eq!(blob.len() % BLOCK, 0);
        let back = tar_read(&blob).unwrap();
        assert_eq!(back.len(), 3);
        assert!(back[0].dir);
        assert_eq!(back[1].data, b"hello");
        assert_eq!(back[1].mode, 0o644);
        assert_eq!(back[2].data, Vec::<u8>::new());
    }

    #[test]
    fn long_names_use_the_prefix_field() {
        let name = format!("payload/{}/deep/file.txt", "x".repeat(90));
        let blob = tar_write(&[TarEntry::file(&name, b"z".to_vec(), 0o644)]);
        let back = tar_read(&blob).unwrap();
        assert_eq!(back[0].name, name);
    }

    #[test]
    fn rejects_truncated_and_corrupt_headers() {
        let blob = tar_write(&[TarEntry::file("a", b"1234".to_vec(), 0o644)]);
        assert!(tar_read(&blob[..600]).is_err());
        let mut bad = blob.clone();
        bad[0] ^= 0xFF;
        assert!(tar_read(&bad).is_err());
    }
}
