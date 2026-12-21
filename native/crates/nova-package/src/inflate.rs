//! Raw DEFLATE (RFC 1951) decoder, used by the ZIP reader.
//!
//! Supports stored, fixed-Huffman and dynamic-Huffman blocks. The canonical
//! Huffman decode follows the classic puff.c algorithm; output is bounded by
//! the caller's declared uncompressed size.

struct Bits<'a> {
    data: &'a [u8],
    pos: usize, // bit position
}

impl<'a> Bits<'a> {
    fn new(data: &'a [u8]) -> Self {
        Bits { data, pos: 0 }
    }

    fn bit(&mut self) -> Result<u32, String> {
        let byte = *self.data.get(self.pos / 8).ok_or("deflate: out of input")?;
        let b = (byte >> (self.pos % 8)) & 1;
        self.pos += 1;
        Ok(b as u32)
    }

    fn bits(&mut self, n: u32) -> Result<u32, String> {
        let mut v = 0u32;
        for i in 0..n {
            v |= self.bit()? << i;
        }
        Ok(v)
    }

    fn align(&mut self) {
        self.pos = (self.pos + 7) & !7;
    }

    fn take(&mut self, n: usize) -> Result<&'a [u8], String> {
        self.align();
        let start = self.pos / 8;
        let end = start.checked_add(n).ok_or("deflate: length overflow")?;
        if end > self.data.len() {
            return Err("deflate: out of input".into());
        }
        self.pos = end * 8;
        Ok(&self.data[start..end])
    }
}

struct Huffman {
    counts: [u16; 16],
    symbols: Vec<u16>,
}

impl Huffman {
    fn from_lengths(lengths: &[u8]) -> Result<Self, String> {
        let mut counts = [0u16; 16];
        for &l in lengths {
            counts[l as usize] += 1;
        }
        if counts[0] as usize == lengths.len() {
            // No codes at all: legal for an empty distance tree.
            return Ok(Huffman {
                counts,
                symbols: Vec::new(),
            });
        }
        counts[0] = 0;
        let mut offsets = [0u16; 16];
        for i in 1..16 {
            offsets[i] = offsets[i - 1] + counts[i - 1];
        }
        let mut symbols = vec![0u16; lengths.len()];
        for (sym, &l) in lengths.iter().enumerate() {
            if l != 0 {
                symbols[offsets[l as usize] as usize] = sym as u16;
                offsets[l as usize] += 1;
            }
        }
        Ok(Huffman { counts, symbols })
    }

    fn decode(&self, bits: &mut Bits) -> Result<u16, String> {
        let mut code: i32 = 0;
        let mut first: i32 = 0;
        let mut index: i32 = 0;
        for len in 1..16 {
            code |= bits.bit()? as i32;
            let count = self.counts[len] as i32;
            if code - first < count {
                let i = (index + code - first) as usize;
                return self
                    .symbols
                    .get(i)
                    .copied()
                    .ok_or_else(|| "deflate: bad huffman symbol".to_string());
            }
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        Err("deflate: invalid huffman code".into())
    }
}

const LEN_BASE: [u16; 29] = [
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131,
    163, 195, 227, 258,
];
const LEN_EXTRA: [u8; 29] = [
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
];
const DIST_BASE: [u16; 30] = [
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537,
    2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577,
];
const DIST_EXTRA: [u8; 30] = [
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13,
    13,
];

fn codes(
    bits: &mut Bits,
    out: &mut Vec<u8>,
    limit: usize,
    lit: &Huffman,
    dist: &Huffman,
) -> Result<(), String> {
    loop {
        let sym = lit.decode(bits)?;
        if sym < 256 {
            if out.len() >= limit {
                return Err("deflate: output larger than declared".into());
            }
            out.push(sym as u8);
        } else if sym == 256 {
            return Ok(());
        } else {
            let i = (sym - 257) as usize;
            if i >= LEN_BASE.len() {
                return Err("deflate: bad length code".into());
            }
            let len = LEN_BASE[i] as usize + bits.bits(LEN_EXTRA[i] as u32)? as usize;
            let dsym = dist.decode(bits)? as usize;
            if dsym >= DIST_BASE.len() {
                return Err("deflate: bad distance code".into());
            }
            let distance = DIST_BASE[dsym] as usize + bits.bits(DIST_EXTRA[dsym] as u32)? as usize;
            if distance == 0 || distance > out.len() {
                return Err("deflate: distance beyond output".into());
            }
            if out.len() + len > limit {
                return Err("deflate: output larger than declared".into());
            }
            let start = out.len() - distance;
            for k in 0..len {
                let byte = out[start + k];
                out.push(byte);
            }
        }
    }
}

/// Inflates a raw DEFLATE stream. `limit` is the declared uncompressed size.
pub fn inflate(data: &[u8], limit: usize) -> Result<Vec<u8>, String> {
    let mut bits = Bits::new(data);
    let mut out = Vec::with_capacity(limit.min(1 << 20));
    loop {
        let last = bits.bit()?;
        let kind = bits.bits(2)?;
        match kind {
            0 => {
                let chunk = bits.take(4)?;
                let len = u16::from_le_bytes([chunk[0], chunk[1]]) as usize;
                let nlen = u16::from_le_bytes([chunk[2], chunk[3]]) as usize;
                if len != (!nlen & 0xFFFF) {
                    return Err("deflate: stored length mismatch".into());
                }
                if out.len() + len > limit {
                    return Err("deflate: output larger than declared".into());
                }
                let body = bits.take(len)?;
                out.extend_from_slice(body);
            }
            1 => {
                let mut lengths = [0u8; 288];
                for (i, l) in lengths.iter_mut().enumerate() {
                    *l = match i {
                        0..=143 => 8,
                        144..=255 => 9,
                        256..=279 => 7,
                        _ => 8,
                    };
                }
                let lit = Huffman::from_lengths(&lengths)?;
                let dist = Huffman::from_lengths(&[5u8; 30])?;
                codes(&mut bits, &mut out, limit, &lit, &dist)?;
            }
            2 => {
                let hlit = bits.bits(5)? as usize + 257;
                let hdist = bits.bits(5)? as usize + 1;
                let hclen = bits.bits(4)? as usize + 4;
                const ORDER: [usize; 19] = [
                    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
                ];
                let mut cl = [0u8; 19];
                for &idx in ORDER.iter().take(hclen) {
                    cl[idx] = bits.bits(3)? as u8;
                }
                let clh = Huffman::from_lengths(&cl)?;
                let mut lengths = vec![0u8; hlit + hdist];
                let mut i = 0;
                while i < lengths.len() {
                    let sym = clh.decode(&mut bits)?;
                    match sym {
                        0..=15 => {
                            lengths[i] = sym as u8;
                            i += 1;
                        }
                        16 => {
                            if i == 0 {
                                return Err("deflate: repeat with no previous length".into());
                            }
                            let prev = lengths[i - 1];
                            let n = 3 + bits.bits(2)? as usize;
                            for _ in 0..n {
                                if i >= lengths.len() {
                                    return Err("deflate: length repeat overflow".into());
                                }
                                lengths[i] = prev;
                                i += 1;
                            }
                        }
                        17 => {
                            let n = 3 + bits.bits(3)? as usize;
                            i += n;
                            if i > lengths.len() {
                                return Err("deflate: zero repeat overflow".into());
                            }
                        }
                        18 => {
                            let n = 11 + bits.bits(7)? as usize;
                            i += n;
                            if i > lengths.len() {
                                return Err("deflate: zero repeat overflow".into());
                            }
                        }
                        _ => return Err("deflate: bad code-length symbol".into()),
                    }
                }
                let lit = Huffman::from_lengths(&lengths[..hlit])?;
                let dist = Huffman::from_lengths(&lengths[hlit..])?;
                codes(&mut bits, &mut out, limit, &lit, &dist)?;
            }
            _ => return Err("deflate: reserved block type".into()),
        }
        if last == 1 {
            break;
        }
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn unhex(s: &str) -> Vec<u8> {
        (0..s.len())
            .step_by(2)
            .map(|i| u8::from_str_radix(&s[i..i + 2], 16).unwrap())
            .collect()
    }

    #[test]
    fn fixed_huffman() {
        assert_eq!(
            inflate(&unhex("cb48cdc9c957c8409000"), 64).unwrap(),
            b"hello hello hello"
        );
    }

    #[test]
    fn stored_block() {
        assert_eq!(
            inflate(&unhex("010900f6ff616263616263616263"), 64).unwrap(),
            b"abcabcabc"
        );
    }

    #[test]
    fn dynamic_huffman() {
        let want = "NovaLinux native userspace ".repeat(20);
        let got = inflate(
            &unhex("f3cb2f4bf4c9cc2bad50c84b2cc92c4b55282d4e2d2a2e484c4e55f01b951ad95200"),
            want.len(),
        )
        .unwrap();
        assert_eq!(got, want.as_bytes());
    }

    #[test]
    fn long_repetitive_stream() {
        let want: Vec<u8> = (0..8).flat_map(|_| 0..256u16).map(|b| b as u8).collect();
        let hex = "6360646266616563e7e0e4e2e6e1e5e3171014121611151397909492969195935750545256515553d7d0d4d2d6d1d5d33730343236313533b7b0b4b2b6b1b5b37770747276717573f7f0f4f2f6f1f5f30f080c0a0e090d0b8f888c8a8e898d8b4f484c4a4e494d4bcfc8cccacec9cdcb2f282c2a2e292d2bafa8acaaaea9adab6f686c6a6e696d6befe8eceaeee9edeb9f3071d2e42953a74d9f3173d6ec3973e7cd5fb070d1e2254b972d5fb172d5ea356bd7addfb071d3e62d5bb76ddfb173d7ee3d7bf7ed3f70f0d0e123478f1d3f71f2d4e93367cf9dbf70f1d2e52b57af5dbf71f3d6ed3b77efdd7ff0f0d1e3274f9f3d7ff1f2d5eb376fdfbdfff0f1d3e72f5fbf7dfff1f3d7ef3f7ffffd6718f5ffa8ff47fd3feaff51ff8ffa7f04fa1f00";
        assert_eq!(inflate(&unhex(hex), want.len()).unwrap(), want);
    }

    #[test]
    fn truncation_and_limits_fail() {
        assert!(inflate(&unhex("cb48cdc9"), 64).is_err());
        assert!(inflate(&unhex("cb48cdc9c957c8409000"), 4).is_err());
        assert!(inflate(&[], 8).is_err());
    }
}
