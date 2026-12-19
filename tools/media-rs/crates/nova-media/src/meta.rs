//! ID3v2 metadata reader for local audio files (title/artist/album and
//! embedded cover art bytes). Port of the metadata half of the C music
//! player UI. Cover *decoding* is left to the caller (the UI feeds the
//! bytes to stb_image through nova-ui-rs).

use std::fs::File;
use std::io::Read;

#[derive(Default, Clone)]
pub struct Meta {
    pub title: String,
    pub artist: String,
    pub album: String,
    /// Raw encoded cover image (JPEG/PNG bytes from APIC).
    pub cover: Option<Vec<u8>>,
}

fn utf8_putc(out: &mut Vec<u8>, cp: u32) {
    if cp < 0x80 {
        out.push(cp as u8);
    } else if cp < 0x800 {
        out.push(0xC0 as u8 | (cp >> 6) as u8);
        out.push(0x80 | (cp & 0x3F) as u8);
    } else if cp < 0x10000 {
        out.push(0xE0 | (cp >> 12) as u8);
        out.push(0x80 | ((cp >> 6) & 0x3F) as u8);
        out.push(0x80 | (cp & 0x3F) as u8);
    } else {
        out.push(0xF0 | (cp >> 18) as u8);
        out.push(0x80 | ((cp >> 12) & 0x3F) as u8);
        out.push(0x80 | ((cp >> 6) & 0x3F) as u8);
        out.push(0x80 | (cp & 0x3F) as u8);
    }
}

fn decode_text(data: &[u8], enc: u8) -> String {
    let mut out: Vec<u8> = Vec::new();
    if enc == 1 || enc == 2 {
        let mut le = true;
        let mut i = 0usize;
        if enc == 1 && data.len() >= 2 {
            if data[0] == 0xFE && data[1] == 0xFF {
                le = false;
            }
            i = 2;
        }
        while i + 1 < data.len() {
            let mut cp = if le {
                data[i] as u32 | ((data[i + 1] as u32) << 8)
            } else {
                ((data[i] as u32) << 8) | data[i + 1] as u32
            };
            if (0xD800..0xDC00).contains(&cp) && i + 3 < data.len() {
                let lo = if le {
                    data[i + 2] as u32 | ((data[i + 3] as u32) << 8)
                } else {
                    ((data[i + 2] as u32) << 8) | data[i + 3] as u32
                };
                if (0xDC00..0xE000).contains(&lo) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    i += 2;
                }
            }
            if cp == 0 {
                break;
            }
            utf8_putc(&mut out, cp);
            i += 2;
        }
    } else {
        for &b in data {
            if b == 0 {
                break;
            }
            if enc == 0 && b >= 0x80 {
                utf8_putc(&mut out, b as u32);
            } else {
                out.push(b);
            }
        }
    }
    let mut s = String::from_utf8_lossy(&out).into_owned();
    while s.ends_with(' ') {
        s.pop();
    }
    s
}

pub fn read_meta(path: &str) -> Meta {
    let mut meta = Meta::default();
    let mut f = match File::open(path) {
        Ok(f) => f,
        Err(_) => return meta,
    };
    let mut buf = vec![0u8; 1 << 20];
    let len = match f.read(&mut buf) {
        Ok(n) => n,
        Err(_) => return meta,
    };
    buf.truncate(len);
    if len < 10 || &buf[0..3] != b"ID3" {
        return meta;
    }
    let ver = buf[3];
    let tag_size = ((buf[6] & 0x7F) as usize) << 21
        | ((buf[7] & 0x7F) as usize) << 14
        | ((buf[8] & 0x7F) as usize) << 7
        | (buf[9] & 0x7F) as usize;
    let mut off = 10usize;
    let end = (off + tag_size).min(len);
    if buf[5] & 0x40 != 0 {
        if ver == 4 && off + 4 <= end {
            let eh = ((buf[off] & 0x7F) as usize) << 21
                | ((buf[off + 1] & 0x7F) as usize) << 14
                | ((buf[off + 2] & 0x7F) as usize) << 7
                | (buf[off + 3] & 0x7F) as usize;
            off += eh;
        } else if off + 4 <= end {
            off += 4 + (((buf[off] as usize) << 24)
                | ((buf[off + 1] as usize) << 16)
                | ((buf[off + 2] as usize) << 8)
                | buf[off + 3] as usize);
        }
    }
    while off + 10 <= end {
        let fh = &buf[off..off + 10];
        if fh[0] == 0 || fh[0] == 0xFF {
            break;
        }
        let id = std::str::from_utf8(&fh[0..4]).unwrap_or("");
        let fsize = if ver == 4 {
            (((fh[4] & 0x7F) as usize) << 21)
                | (((fh[5] & 0x7F) as usize) << 14)
                | (((fh[6] & 0x7F) as usize) << 7)
                | (fh[7] & 0x7F) as usize
        } else {
            ((fh[4] as usize) << 24)
                | ((fh[5] as usize) << 16)
                | ((fh[6] as usize) << 8)
                | fh[7] as usize
        };
        off += 10;
        if fsize == 0 {
            break;
        }
        let dlen = fsize.min(end.saturating_sub(off));
        let data = &buf[off..off + dlen];
        match id {
            "TIT2" if dlen > 1 => meta.title = decode_text(&data[1..], data[0]),
            "TPE1" if dlen > 1 => meta.artist = decode_text(&data[1..], data[0]),
            "TALB" if dlen > 1 => meta.album = decode_text(&data[1..], data[0]),
            "APIC" if dlen > 4 && meta.cover.is_none() => {
                let enc = data[0];
                let mut i = 1usize;
                while i < dlen && data[i] != 0 {
                    i += 1;
                }
                i += 1; // mime NUL
                if i < dlen {
                    i += 1; // picture type
                }
                if enc == 1 || enc == 2 {
                    while i + 1 < dlen && !(data[i] == 0 && data[i + 1] == 0) {
                        i += 2;
                    }
                    i += 2;
                } else {
                    while i < dlen && data[i] != 0 {
                        i += 1;
                    }
                    i += 1;
                }
                if i < dlen {
                    meta.cover = Some(data[i..].to_vec());
                }
            }
            _ => {}
        }
        off += fsize;
    }
    meta
}
