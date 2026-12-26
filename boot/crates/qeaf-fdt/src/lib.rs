//! Flattened Device Tree (FDT v17) parser for QEAF `no_std` code.
//!
//! Caller supplies a scratch slice of `NodeRecord` so no heap allocation is
//! needed. Parent indices are retained so `status = "disabled"` on an ancestor
//! disables its children (critical for `hsusb@a800000` on SM6150, whose child
//! `dwc3@a800000` says `"okay"` while its parent says `"disabled"`), and `reg`
//! decoding uses the parent `#address-cells` / `#size-cells`.

#![cfg_attr(not(test), no_std)]

pub const FDT_MAGIC: u32 = 0xd00d_feed;
pub const FDT_BEGIN_NODE: u32 = 1;
pub const FDT_END_NODE: u32 = 2;
pub const FDT_PROP: u32 = 3;
pub const FDT_NOP: u32 = 4;
pub const FDT_END: u32 = 9;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FdtError {
    TooSmall,
    BadMagic(u32),
    BadHeader,
    Truncated,
    InvalidToken(u32),
    TooManyNodes,
    InvalidString,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct NodeRecord {
    pub name_off: u32,
    pub name_len: u32,
    pub parent: i32,
    pub props_off: u32,
    pub props_end: u32,
    pub depth: u16,
    pub pad: u16,
}

impl NodeRecord {
    pub const EMPTY: Self = Self {
        name_off: 0, name_len: 0, parent: -1,
        props_off: 0, props_end: 0, depth: 0, pad: 0,
    };
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Prop<'a> {
    pub name: &'a str,
    pub value: &'a [u8],
}

#[derive(Debug)]
pub struct Fdt<'a> {
    blob: &'a [u8],
    strings: &'a [u8],
    nodes: &'a mut [NodeRecord],
    count: usize,
}

fn be32(b: &[u8]) -> u32 {
    u32::from_be_bytes([b[0], b[1], b[2], b[3]])
}

#[inline]
fn align4(n: usize) -> usize {
    (n + 3) & !3
}

fn cstr(bytes: &[u8]) -> Result<&str, FdtError> {
    let end = bytes.iter().position(|&b| b == 0).ok_or(FdtError::InvalidString)?;
    core::str::from_utf8(&bytes[..end]).map_err(|_| FdtError::InvalidString)
}

impl<'a> Fdt<'a> {
    pub fn parse(blob: &'a [u8], storage: &'a mut [NodeRecord]) -> Result<Self, FdtError> {
        if blob.len() < 40 {
            return Err(FdtError::TooSmall);
        }
        let magic = be32(&blob[0..4]);
        if magic != FDT_MAGIC {
            return Err(FdtError::BadMagic(magic));
        }
        let totalsize = be32(&blob[4..8]) as usize;
        let off_struct = be32(&blob[8..12]) as usize;
        let off_strings = be32(&blob[12..16]) as usize;
        let version = be32(&blob[20..24]);
        let size_strings = be32(&blob[32..36]) as usize;
        let size_struct = be32(&blob[36..40]) as usize;
        if version < 16 || totalsize > blob.len() || totalsize < 40 {
            return Err(FdtError::BadHeader);
        }
        let struct_end = off_struct.checked_add(size_struct).ok_or(FdtError::BadHeader)?;
        let str_end = off_strings.checked_add(size_strings).ok_or(FdtError::BadHeader)?;
        if struct_end > totalsize || str_end > totalsize || size_struct < 4 {
            return Err(FdtError::BadHeader);
        }
        let strings = &blob[off_strings..str_end];

        let mut count = 0usize;
        let mut pos = off_struct;
        // Explicit parent stack (fixed depth 64, deeper trees rejected).
        let mut stack = [usize::MAX; 64];
        let mut depth = 0usize;

        while pos + 4 <= struct_end {
            let token = be32(&blob[pos..pos + 4]);
            pos += 4;
            match token {
                FDT_BEGIN_NODE => {
                    if depth >= 64 || count >= storage.len() {
                        return Err(if count >= storage.len() { FdtError::TooManyNodes } else { FdtError::BadHeader });
                    }
                    let name_slice = &blob[pos..struct_end];
                    let nul = name_slice.iter().position(|&b| b == 0).ok_or(FdtError::InvalidString)?;
                    if pos + nul >= struct_end {
                        return Err(FdtError::Truncated);
                    }
                    let name_bytes = &blob[pos..pos + nul];
                    core::str::from_utf8(name_bytes).map_err(|_| FdtError::InvalidString)?;
                    let parent = if depth == 0 { -1 } else { stack[depth - 1] as i32 };
                    let rec = NodeRecord {
                        name_off: pos as u32,
                        name_len: nul as u32,
                        parent,
                        props_off: 0,
                        props_end: 0,
                        depth: depth as u16,
                        pad: 0,
                    };
                    pos = align4(pos + nul + 1);
                    if pos > struct_end {
                        return Err(FdtError::Truncated);
                    }
                    let idx = count;
                    storage[count] = rec;
                    count += 1;
                    // Record props start once parent set; set props_off now.
                    storage[idx].props_off = pos as u32;
                    stack[depth] = idx;
                    depth += 1;
                }
                FDT_PROP => {
                    if depth == 0 || pos + 8 > struct_end {
                        return Err(FdtError::Truncated);
                    }
                    let len = be32(&blob[pos..pos + 4]) as usize;
                    pos += 8; // skip len + nameoff
                    pos = pos.checked_add(len).ok_or(FdtError::Truncated)?;
                    pos = align4(pos);
                    if pos > struct_end {
                        return Err(FdtError::Truncated);
                    }
                }
                FDT_NOP => {}
                FDT_END_NODE => {
                    if depth == 0 {
                        return Err(FdtError::InvalidToken(token));
                    }
                    depth -= 1;
                    storage[stack[depth]].props_end = pos as u32;
                }
                FDT_END => break,
                other => return Err(FdtError::InvalidToken(other)),
            }
        }
        if count == 0 {
            return Err(FdtError::BadHeader);
        }
        Ok(Self { blob, strings, nodes: storage, count })
    }

    pub fn count(&self) -> usize {
        self.count
    }

    pub fn name(&self, idx: usize) -> &'a str {
        let r = self.nodes[idx];
        core::str::from_utf8(&self.blob[r.name_off as usize..(r.name_off + r.name_len) as usize])
            .unwrap_or("")
    }

    pub fn parent(&self, idx: usize) -> Option<usize> {
        let p = self.nodes[idx].parent;
        if p < 0 { None } else { Some(p as usize) }
    }

    pub fn depth(&self, idx: usize) -> usize {
        self.nodes[idx].depth as usize
    }

    pub fn is_ancestor(&self, anc: usize, mut node: usize) -> bool {
        while let Some(p) = self.parent(node) {
            if p == anc {
                return true;
            }
            node = p;
        }
        false
    }

    pub fn props(&self, idx: usize) -> PropIter<'a> {
        let r = self.nodes[idx];
        PropIter {
            blob: self.blob,
            strings: self.strings,
            pos: r.props_off as usize,
            end: r.props_end as usize,
            error: None,
        }
    }

    pub fn prop(&self, idx: usize, name: &str) -> Option<&'a [u8]> {
        for p in self.props(idx) {
            if p.name == name {
                return Some(p.value);
            }
        }
        None
    }

    pub fn prop_str(&self, idx: usize, name: &str) -> Option<&'a str> {
        let v = self.prop(idx, name)?;
        let s = core::str::from_utf8(v).ok()?;
        Some(s.trim_end_matches('\0'))
    }

    /// Absolute offset of the property value inside the DTB blob (for in-place
    /// patching of `/memory` by ABL/bootloader when the OTA DTB has zeros).
    pub fn prop_value_offset(&self, idx: usize, name: &str) -> Option<usize> {
        let r = self.nodes[idx];
        let mut pos = r.props_off as usize;
        let end = r.props_end as usize;
        while pos + 12 <= end {
            let token = be32(&self.blob[pos..pos + 4]);
            if token == FDT_NOP {
                pos += 4;
                continue;
            }
            if token != FDT_PROP {
                break;
            }
            let len = be32(&self.blob[pos + 4..pos + 8]) as usize;
            let nameoff = be32(&self.blob[pos + 8..pos + 12]) as usize;
            let val_start = pos + 12;
            let val_end = val_start.checked_add(len)?;
            if val_end > end || nameoff >= self.strings.len() {
                break;
            }
            if cstr(&self.strings[nameoff..]) == Ok(name) {
                return Some(val_start);
            }
            pos = align4(val_end);
        }
        None
    }

    pub fn prop_u32(&self, idx: usize, name: &str) -> Option<u32> {
        let v = self.prop(idx, name)?;
        if v.len() < 4 { return None; }
        Some(be32(&v[..4]))
    }

    pub fn child(&self, parent_idx: usize, name: &str) -> Option<usize> {
        for i in 0..self.count {
            if self.parent(i) == Some(parent_idx) && self.name(i) == name {
                return Some(i);
            }
        }
        None
    }

    /// Find direct child by unit name, matching both `name` and `name@...`.
    pub fn child_unit(&self, parent_idx: usize, unit: &str) -> Option<usize> {
        for i in 0..self.count {
            if self.parent(i) == Some(parent_idx) {
                let n = self.name(i);
                if n == unit || (n.starts_with(unit) && n.as_bytes().get(unit.len()) == Some(&b'@')) {
                    return Some(i);
                }
            }
        }
        None
    }

    pub fn compatible_matches(&self, idx: usize, compat: &str) -> bool {
        if let Some(v) = self.prop(idx, "compatible") {
            let mut start = 0;
            for i in 0..=v.len() {
                if i == v.len() || v[i] == 0 {
                    if &v[start..i] == compat.as_bytes() {
                        return true;
                    }
                    start = i + 1;
                }
            }
        }
        false
    }

    pub fn find_first_compatible(&self, compat: &str) -> Option<usize> {
        (0..self.count).find(|&i| self.compatible_matches(i, compat))
    }

    /// Node and all ancestors must have `status` absent or `"okay"`/`"ok"`.
    pub fn is_enabled(&self, mut idx: usize) -> bool {
        loop {
            if let Some(s) = self.prop_str(idx, "status") {
                if s != "okay" && s != "ok" {
                    return false;
                }
            }
            match self.parent(idx) {
                Some(p) => idx = p,
                None => return true,
            }
        }
    }

    fn addr_cells_of(&self, child: usize) -> usize {
        if let Some(p) = self.parent(child) {
            self.prop_u32(p, "#address-cells").unwrap_or(2) as usize
        } else {
            2
        }
    }

    fn size_cells_of(&self, child: usize) -> usize {
        if let Some(p) = self.parent(child) {
            self.prop_u32(p, "#size-cells").unwrap_or(1) as usize
        } else {
            1
        }
    }

    pub fn reg_at(&self, idx: usize, entry: usize) -> Option<(u64, u64)> {
        let ac = self.addr_cells_of(idx);
        let sc = self.size_cells_of(idx);
        if ac == 0 || ac > 2 || sc > 2 {
            return None;
        }
        let cell_bytes = (ac + sc) * 4;
        let reg = self.prop(idx, "reg")?;
        let start = entry.checked_mul(cell_bytes)?;
        if start + cell_bytes > reg.len() {
            return None;
        }
        let addr = read_cells_be(&reg[start..start + ac * 4]);
        let size = read_cells_be(&reg[start + ac * 4..start + cell_bytes]);
        Some((addr, size))
    }

    pub fn reg_first(&self, idx: usize) -> Option<(u64, u64)> {
        self.reg_at(idx, 0)
    }

    pub fn ram(&self) -> Option<(u64, u64)> {
        let root = 0;
        let mut best: Option<(u64, u64)> = None;
        for i in 0..self.count {
            if self.parent(i) == Some(root) && (self.name(i) == "memory" || self.name(i).starts_with("memory@")) {
                if let Some((base, size)) = self.reg_first(i) {
                    if size > 0 && best.map_or(true, |(_, bs)| size > bs) {
                        best = Some((base, size));
                    }
                }
            }
        }
        best
    }

    pub fn chosen_prop(&self, prop_name: &str) -> Option<&'a [u8]> {
        let chosen = self.child(0, "chosen")?;
        self.prop(chosen, prop_name)
    }

    pub fn initrd_range(&self) -> Option<(u64, u64)> {
        let s = self.chosen_prop("linux,initrd-start")?;
        let e = self.chosen_prop("linux,initrd-end")?;
        let start = match s.len() {
            4 => be32(s) as u64,
            8 => u64::from_be_bytes(s.try_into().ok()?) as u64,
            _ => return None,
        };
        let end = match e.len() {
            4 => be32(e) as u64,
            8 => u64::from_be_bytes(e.try_into().ok()?) as u64,
            _ => return None,
        };
        if end <= start { return None; }
        Some((start, end - start))
    }

    pub fn bootargs(&self) -> Option<&'a str> {
        let b = self.chosen_prop("bootargs")?;
        core::str::from_utf8(b).ok().map(|s| s.trim_end_matches('\0'))
    }

    /// `cont_splash_region` physical base from `/reserved-memory` if present.
    pub fn cont_splash_base(&self) -> Option<(u64, u64)> {
        for i in 0..self.count {
            let n = self.name(i);
            if n.starts_with("cont_splash") || self.compatible_matches(i, "qcom,cont-splash") {
                if let Some(r) = self.reg_first(i) {
                    return Some(r);
                }
            }
        }
        None
    }
}

fn read_cells_be(b: &[u8]) -> u64 {
    let mut v: u64 = 0;
    for chunk in b.chunks_exact(4) {
        v = (v << 32) | be32(chunk) as u64;
    }
    v
}

pub struct PropIter<'a> {
    blob: &'a [u8],
    strings: &'a [u8],
    pos: usize,
    end: usize,
    error: Option<FdtError>,
}

impl<'a> Iterator for PropIter<'a> {
    type Item = Prop<'a>;

    fn next(&mut self) -> Option<Self::Item> {
        if self.error.is_some() {
            return None;
        }
        while self.pos + 4 <= self.end {
            let token = be32(&self.blob[self.pos..self.pos + 4]);
            if token == FDT_NOP {
                self.pos += 4;
                continue;
            }
            if token != FDT_PROP {
                self.pos = self.end;
                return None;
            }
            if self.pos + 12 > self.end {
                self.pos = self.end;
                return None;
            }
            let len = be32(&self.blob[self.pos + 4..self.pos + 8]) as usize;
            let nameoff = be32(&self.blob[self.pos + 8..self.pos + 12]) as usize;
            let val_start = self.pos + 12;
            let val_end = match val_start.checked_add(len) {
                Some(e) if e <= self.end => e,
                _ => { self.pos = self.end; return None; }
            };
            if nameoff >= self.strings.len() {
                self.pos = self.end;
                return None;
            }
            let name = match cstr(&self.strings[nameoff..]) {
                Ok(n) => n,
                Err(_) => { self.pos = self.end; return None; }
            };
            let value = &self.blob[val_start..val_end];
            self.pos = align4(val_end);
            return Some(Prop { name, value });
        }
        None
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct Builder {
        struct_buf: Vec<u8>,
        strings: Vec<u8>,
    }

    impl Builder {
        fn new() -> Self { Self { struct_buf: Vec::new(), strings: Vec::new() } }
        fn nameoff(&mut self, s: &str) -> u32 {
            let off = self.strings.len() as u32;
            self.strings.extend_from_slice(s.as_bytes());
            self.strings.push(0);
            off
        }
        fn begin(&mut self, name: &str) {
            self.struct_buf.extend_from_slice(&FDT_BEGIN_NODE.to_be_bytes());
            self.struct_buf.extend_from_slice(name.as_bytes());
            self.struct_buf.push(0);
            while self.struct_buf.len() % 4 != 0 { self.struct_buf.push(0); }
        }
        fn prop(&mut self, name: &str, val: &[u8]) {
            let no = self.nameoff(name);
            self.struct_buf.extend_from_slice(&FDT_PROP.to_be_bytes());
            self.struct_buf.extend_from_slice(&(val.len() as u32).to_be_bytes());
            self.struct_buf.extend_from_slice(&no.to_be_bytes());
            self.struct_buf.extend_from_slice(val);
            while self.struct_buf.len() % 4 != 0 { self.struct_buf.push(0); }
        }
        fn prop_str(&mut self, name: &str, val: &str) {
            let mut v = val.as_bytes().to_vec();
            v.push(0);
            self.prop(name, &v);
        }
        fn prop_u32(&mut self, name: &str, v: u32) {
            self.prop(name, &v.to_be_bytes());
        }
        fn end(&mut self) {
            self.struct_buf.extend_from_slice(&FDT_END_NODE.to_be_bytes());
        }
        fn finish(self) -> Vec<u8> {
            let mut s = self.struct_buf;
            s.extend_from_slice(&FDT_END.to_be_bytes());
            let off_struct = 40u32;
            let off_strings = 40 + s.len() as u32;
            let total = off_strings + self.strings.len() as u32;
            let mut out = Vec::new();
            for v in [FDT_MAGIC, total, off_struct, off_strings, 0, 16, 0, 40, self.strings.len() as u32, s.len() as u32] {
                out.extend_from_slice(&v.to_be_bytes());
            }
            out.extend_from_slice(&s);
            out.extend_from_slice(&self.strings);
            out
        }
    }

    #[test]
    fn parses_status_cells_and_chosen() {
        let mut b = Builder::new();
        b.begin("");
        b.prop_u32("#address-cells", 2);
        b.prop_u32("#size-cells", 2);
        b.begin("soc");
        b.prop_u32("#address-cells", 1);
        b.prop_u32("#size-cells", 1);
        b.begin("ssusb@a600000");
        b.prop_u32("#address-cells", 1);
        b.prop_u32("#size-cells", 1);
        b.prop("reg", &0x0a60_0000u32.to_be_bytes().iter().chain(&0x10_0000u32.to_be_bytes()).cloned().collect::<Vec<_>>());
        b.prop_str("status", "okay");
        b.begin("dwc3@a600000");
        b.prop_str("compatible", "snps,dwc3");
        b.prop("reg", &[0x0a, 0x60, 0x00, 0x00, 0x00, 0x00, 0xcd, 0x00]);
        b.prop_str("status", "okay");
        b.end();
        b.end();
        b.begin("hsusb@a800000");
        b.prop("reg", &0x0a80_0000u32.to_be_bytes());
        b.prop_str("status", "disabled");
        b.begin("dwc3@a800000");
        b.prop_str("compatible", "snps,dwc3");
        b.prop_str("status", "okay");
        b.end();
        b.end();
        b.end(); // soc
        b.begin("memory@80000000");
        let reg: Vec<u8> = [0u32, 0x8000_0000, 0, 0x1000_0000].iter().flat_map(|x| x.to_be_bytes()).collect();
        b.prop("reg", &reg);
        b.end();
        b.begin("chosen");
        b.prop("linux,initrd-start", &0x8200_0000u32.to_be_bytes());
        b.prop("linux,initrd-end", &0x8220_0000u32.to_be_bytes());
        b.prop_str("bootargs", "qeaf.kernel=1");
        b.end();
        b.end();

        let blob = b.finish();
        let mut storage = [NodeRecord::EMPTY; 128];
        let fdt = Fdt::parse(&blob, &mut storage).unwrap();
        assert_eq!(fdt.ram(), Some((0x8000_0000, 0x1000_0000)));
        assert_eq!(fdt.initrd_range(), Some((0x8200_0000, 0x20_0000)));
        assert_eq!(fdt.bootargs(), Some("qeaf.kernel=1"));

        let mut dwc3s = Vec::new();
        for i in 0..fdt.count() {
            if fdt.compatible_matches(i, "snps,dwc3") {
                dwc3s.push((i, fdt.is_enabled(i), fdt.reg_first(i)));
            }
        }
        assert_eq!(dwc3s.len(), 2);
        assert_eq!(dwc3s[0].1, true);
        assert_eq!(dwc3s[0].2, Some((0x0a60_0000, 0xcd00))); // reg decoded with soc's 1/1 cells
        assert_eq!(dwc3s[1].1, false); // ancestor disabled!
    }

    #[test]
    fn rejects_corrupt_headers_and_tokens() {
        let mut b = Builder::new();
        b.begin("");
        b.end();
        let mut blob = b.finish();
        let mut storage = [NodeRecord::EMPTY; 16];
        assert!(Fdt::parse(&blob[..20], &mut storage).is_err());
        blob[0] = 0;
        assert_eq!(Fdt::parse(&blob, &mut storage).unwrap_err(), FdtError::BadMagic(0x000d_feed));
    }

    #[test]
    fn real_violet_ota_dtb_if_present() {
        if let Ok(blob) = std::fs::read("/root/build/violet-ota/dtb.img") {
            let mut storage = std::vec![NodeRecord::EMPTY; 4096];
            let fdt = Fdt::parse(&blob, &mut storage).unwrap();
            assert!(fdt.count() > 2000);
            // Primary DWC3 is enabled and at 0xa600000.
            let mut found_primary = false;
            for i in 0..fdt.count() {
                if fdt.compatible_matches(i, "snps,dwc3") && fdt.is_enabled(i) {
                    if let Some((base, _)) = fdt.reg_first(i) {
                        assert_eq!(base, 0x0a60_0000);
                        found_primary = true;
                    }
                }
            }
            assert!(found_primary, "enabled primary DWC3 not found in OTA DTB");
            assert_eq!(fdt.cont_splash_base(), Some((0x9c00_0000, 0xf0_0000)));
        }
    }
}
