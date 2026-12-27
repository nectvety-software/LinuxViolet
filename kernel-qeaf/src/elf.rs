//! ELF64 (`ET_EXEC` / `ET_DYN`) loader logic and AArch64 Linux initial process
//! stack (`argc`, `argv`, `envp`, `auxv`) builder. Pure `no_std`, host-tested.

extern crate alloc;
use alloc::vec::Vec;

pub const PT_LOAD: u32 = 1;
pub const PT_PHDR: u32 = 6;
pub const PT_TLS: u32 = 7;
pub const PT_GNU_STACK: u32 = 0x6474_e551;
pub const PT_GNU_RELRO: u32 = 0x6474_e552;

pub const PF_X: u32 = 1;
pub const PF_W: u32 = 2;
pub const PF_R: u32 = 4;

pub const AT_NULL: u64 = 0;
pub const AT_PHDR: u64 = 3;
pub const AT_PHENT: u64 = 4;
pub const AT_PHNUM: u64 = 5;
pub const AT_PAGESZ: u64 = 6;
pub const AT_BASE: u64 = 7;
pub const AT_FLAGS: u64 = 8;
pub const AT_ENTRY: u64 = 9;
pub const AT_UID: u64 = 11;
pub const AT_EUID: u64 = 12;
pub const AT_GID: u64 = 13;
pub const AT_EGID: u64 = 14;
pub const AT_PLATFORM: u64 = 15;
pub const AT_HWCAP: u64 = 16;
pub const AT_CLKTCK: u64 = 17;
pub const AT_SECURE: u64 = 23;
pub const AT_RANDOM: u64 = 25;
pub const AT_HWCAP2: u64 = 26;
pub const AT_EXECFN: u64 = 31;
pub const AT_SYSINFO_EHDR: u64 = 33;
pub const AT_MINSIGSTKSZ: u64 = 51;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ElfError {
    TooSmall,
    BadMagic,
    BadClassOrEndian,
    BadMachineOrType,
    BadPhdr,
    MissingLoad,
    MapFailed,
    WriteFailed,
    BadStack,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Phdr {
    pub p_type: u32,
    pub p_flags: u32,
    pub p_offset: u64,
    pub p_vaddr: u64,
    pub p_filesz: u64,
    pub p_memsz: u64,
    pub p_align: u64,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ElfInfo {
    pub entry: u64,
    pub load_bias: u64,
    pub phdr_vaddr: u64,
    pub phent: u64,
    pub phnum: u64,
    pub phnum_len: u64,
    pub brk_start: u64,
    pub brk_init: u64,
    pub tls_vaddr: u64,
    pub tls_filesz: u64,
    pub tls_memsz: u64,
    pub tls_align: u64,
    pub relro_vaddr: u64,
    pub relro_memsz: u64,
    pub stack_exec: bool,
}

fn rd16(b: &[u8], o: usize) -> Result<u16, ElfError> {
    b.get(o..o + 2).and_then(|s| s.try_into().ok()).map(u16::from_le_bytes).ok_or(ElfError::TooSmall)
}
fn rd32(b: &[u8], o: usize) -> Result<u32, ElfError> {
    b.get(o..o + 4).and_then(|s| s.try_into().ok()).map(u32::from_le_bytes).ok_or(ElfError::TooSmall)
}
fn rd64(b: &[u8], o: usize) -> Result<u64, ElfError> {
    b.get(o..o + 8).and_then(|s| s.try_into().ok()).map(u64::from_le_bytes).ok_or(ElfError::TooSmall)
}

pub fn phdrs(image: &[u8]) -> Result<Vec<Phdr>, ElfError> {
    if image.len() < 64 { return Err(ElfError::TooSmall); }
    if &image[0..4] != b"\x7fELF" { return Err(ElfError::BadMagic); }
    if image[4] != 2 || image[5] != 1 { return Err(ElfError::BadClassOrEndian); }
    let etype = rd16(image, 16)?;
    if (etype != 2 && etype != 3) || rd16(image, 18)? != 183 {
        return Err(ElfError::BadMachineOrType);
    }
    let phoff = rd64(image, 32)? as usize;
    let phentsize = rd16(image, 54)? as usize;
    let phnum = rd16(image, 56)? as usize;
    if phentsize < 56 || phoff.checked_add(phentsize * phnum).map_or(true, |e| e > image.len()) {
        return Err(ElfError::BadPhdr);
    }
    let mut out = Vec::with_capacity(phnum);
    for i in 0..phnum {
        let o = phoff + i * phentsize;
        out.push(Phdr {
            p_type: rd32(image, o)?,
            p_flags: rd32(image, o + 4)?,
            p_offset: rd64(image, o + 8)?,
            p_vaddr: rd64(image, o + 16)?,
            p_filesz: rd64(image, o + 32)?,
            p_memsz: rd64(image, o + 40)?,
            p_align: rd64(image, o + 48)?,
        });
    }
    Ok(out)
}

#[inline]
pub fn align_down(v: u64, a: u64) -> u64 { v & !(a - 1) }
#[inline]
pub fn align_up(v: u64, a: u64) -> u64 { (v + a - 1) & !(a - 1) }

/// Convert ELF `p_flags` (PF_R/PF_W/PF_X) to Linux `PROT_*` bits.
pub const fn pf_to_prot(flags: u32) -> u32 {
    ((flags & PF_R != 0) as u32 * 1) | ((flags & PF_W != 0) as u32 * 2) | ((flags & PF_X != 0) as u32 * 4)
}

/// Destination abstraction so `load_elf` works against physical kernel memory
/// on target and an in-memory page map on host tests.
pub trait ElfSink {
    fn map_pages(&mut self, va_page: u64, len: u64, prot: u32) -> Result<(), ElfError>;
    fn write_bytes(&mut self, va: u64, data: &[u8]) -> Result<(), ElfError>;
    fn zero_bytes(&mut self, va: u64, len: u64) -> Result<(), ElfError>;
    fn protect_pages(&mut self, _va_page: u64, _len: u64, _prot: u32) -> Result<(), ElfError> { Ok(()) }
}

pub fn load_elf(image: &[u8], load_bias: u64, sink: &mut dyn ElfSink) -> Result<ElfInfo, ElfError> {
    let p = phdrs(image)?;
    let e_entry = rd64(image, 24)?;
    let phent = rd16(image, 54)? as u64;
    let phnum = rd16(image, 56)? as u64;
    let e_phoff = rd64(image, 32)?;

    let mut brk_end = 0u64;
    let mut found_load = false;
    let mut phdr_vaddr = 0u64;
    let (mut tls_vaddr, mut tls_filesz, mut tls_memsz, mut tls_align) = (0u64, 0u64, 0u64, 1u64);
    let (mut relro_vaddr, mut relro_memsz) = (0u64, 0u64);
    let mut stack_exec = false;

    for h in &p {
        match h.p_type {
            PT_LOAD if h.p_memsz > 0 => {
                if h.p_filesz > h.p_memsz { return Err(ElfError::BadPhdr); }
                if h.p_offset.checked_add(h.p_filesz).map_or(true, |end| end > image.len() as u64) {
                    return Err(ElfError::BadPhdr);
                }
                let va = load_bias + h.p_vaddr;
                let start = align_down(va, 4096);
                let end = align_up(va + h.p_memsz, 4096);
                sink.map_pages(start, end - start, pf_to_prot(h.p_flags))?;
                if h.p_filesz > 0 {
                    sink.write_bytes(va, &image[h.p_offset as usize..(h.p_offset + h.p_filesz) as usize])?;
                }
                if h.p_memsz > h.p_filesz {
                    sink.zero_bytes(va + h.p_filesz, h.p_memsz - h.p_filesz)?;
                }
                if va + h.p_memsz > brk_end { brk_end = va + h.p_memsz; }
                found_load = true;
            }
            PT_PHDR => phdr_vaddr = load_bias + h.p_vaddr,
            PT_TLS => {
                tls_vaddr = load_bias + h.p_vaddr;
                tls_filesz = h.p_filesz;
                tls_memsz = h.p_memsz;
                tls_align = h.p_align.max(1);
            }
            PT_GNU_STACK => stack_exec = (h.p_flags & PF_X) != 0,
            PT_GNU_RELRO => {
                relro_vaddr = align_down(load_bias + h.p_vaddr, 4096);
                relro_memsz = align_up(load_bias + h.p_vaddr + h.p_memsz, 4096) - relro_vaddr;
            }
            _ => {}
        }
    }
    if !found_load { return Err(ElfError::MissingLoad); }

    if phdr_vaddr == 0 {
        // Compute from the PT_LOAD segment that contains the program header table.
        for h in &p {
            if h.p_type == PT_LOAD && e_phoff >= h.p_offset && e_phoff + phent * phnum <= h.p_offset + h.p_filesz {
                phdr_vaddr = load_bias + h.p_vaddr + (e_phoff - h.p_offset);
                break;
            }
        }
    }

    // Do NOT apply PT_GNU_RELRO as read-only before entry: static glibc writes
    // IRELATIVE/GOT entries and .data.rel.ro globals during startup, then seals
    // RELRO itself via mprotect(NR 226). Pre-protecting caused an EL0 write
    // permission fault inside .data.rel.ro before main() (far=0xc8f560).

    Ok(ElfInfo {
        entry: load_bias + e_entry,
        load_bias,
        phdr_vaddr,
        phent,
        phnum,
        phnum_len: phnum * phent,
        brk_start: align_up(brk_end, 4096),
        brk_init: brk_end,
        tls_vaddr,
        tls_filesz,
        tls_memsz,
        tls_align,
        relro_vaddr,
        relro_memsz,
        stack_exec,
    })
}

/// Write a complete Linux AArch64 initial user stack and return the exact `sp`
/// value for `ELR_EL1` entry (guaranteed 16-byte aligned).
pub fn build_initial_stack(
    top: u64,
    argv: &[&[u8]],
    envp: &[&[u8]],
    extra_auxv: &[(u64, u64)],
    random16: &[u8; 16],
    sink: &mut dyn ElfSink,
) -> Result<u64, ElfError> {
    // Build strings from top downwards. Record virtual addresses.
    let mut cursor = top;
    let mut push_bytes = |data: &[u8], sink: &mut dyn ElfSink| -> Result<u64, ElfError> {
        cursor = cursor.checked_sub(data.len() as u64).ok_or(ElfError::BadStack)?;
        sink.write_bytes(cursor, data)?;
        Ok(cursor)
    };

    let execfn_addr = if let Some(first) = argv.first() {
        let mut s = first.to_vec();
        s.push(0);
        push_bytes(&s, sink)?
    } else {
        push_bytes(b"nova-shell\0", sink)?
    };
    let platform_addr = push_bytes(b"aarch64\0", sink)?;
    let rand_addr = push_bytes(random16, sink)?;

    let mut env_addrs = Vec::with_capacity(envp.len());
    for e in envp.iter().rev() {
        let mut s = e.to_vec();
        s.push(0);
        env_addrs.push(push_bytes(&s, sink)?);
    }
    env_addrs.reverse();

    let mut arg_addrs = Vec::with_capacity(argv.len());
    for a in argv.iter().rev() {
        let mut s = a.to_vec();
        s.push(0);
        arg_addrs.push(push_bytes(&s, sink)?);
    }
    arg_addrs.reverse();

    let mut auxv: Vec<(u64, u64)> = Vec::new();
    // Required core auxv values supplied via extra_auxv by the caller; ensure
    // AT_PLATFORM and AT_RANDOM point to our strings if not already provided.
    let mut have_platform = false;
    let mut have_random = false;
    let mut have_execfn = false;
    for &(k, v) in extra_auxv {
        if k == AT_PLATFORM { have_platform = true; auxv.push((k, platform_addr)); continue; }
        if k == AT_RANDOM { have_random = true; auxv.push((k, rand_addr)); continue; }
        if k == AT_EXECFN { have_execfn = true; auxv.push((k, execfn_addr)); continue; }
        auxv.push((k, v));
    }
    if !have_platform { auxv.push((AT_PLATFORM, platform_addr)); }
    if !have_random { auxv.push((AT_RANDOM, rand_addr)); }
    if !have_execfn { auxv.push((AT_EXECFN, execfn_addr)); }
    auxv.push((AT_NULL, 0));

    let mut words: Vec<u64> = Vec::new();
    words.push(argv.len() as u64);
    words.extend_from_slice(&arg_addrs);
    words.push(0);
    words.extend_from_slice(&env_addrs);
    words.push(0);
    for &(k, v) in &auxv {
        words.push(k);
        words.push(v);
    }

    let strings_top_aligned = cursor & !15u64;
    let table_bytes = (words.len() * 8) as u64;
    let table_base = align_down(strings_top_aligned - table_bytes, 16);
    let mut raw = Vec::with_capacity(words.len() * 8);
    for w in &words {
        raw.extend_from_slice(&w.to_le_bytes());
    }
    sink.write_bytes(table_base, &raw)?;
    Ok(table_base)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;

    struct MockMem {
        data: BTreeMap<u64, u8>,
        mapped: BTreeMap<u64, u32>,
    }
    impl MockMem {
        fn new() -> Self { Self { data: BTreeMap::new(), mapped: BTreeMap::new() } }
        fn read_vec(&self, addr: u64, n: usize) -> Vec<u8> {
            (0..n).map(|i| self.data.get(&(addr + i as u64)).copied().unwrap_or(0)).collect()
        }
    }
    impl ElfSink for MockMem {
        fn map_pages(&mut self, va: u64, len: u64, prot: u32) -> Result<(), ElfError> {
            for p in (0..len).step_by(4096) { self.mapped.insert(va + p, prot); }
            Ok(())
        }
        fn write_bytes(&mut self, va: u64, data: &[u8]) -> Result<(), ElfError> {
            for (i, &b) in data.iter().enumerate() { self.data.insert(va + i as u64, b); }
            Ok(())
        }
        fn zero_bytes(&mut self, va: u64, len: u64) -> Result<(), ElfError> {
            for i in 0..len { self.data.insert(va + i, 0); }
            Ok(())
        }
    }

    fn minimal_elf() -> Vec<u8> {
        let mut b = vec![0u8; 0x200];
        b[0..4].copy_from_slice(b"\x7fELF");
        b[4] = 2; b[5] = 1; b[6] = 1;
        b[16..18].copy_from_slice(&2u16.to_le_bytes()); // ET_EXEC
        b[18..20].copy_from_slice(&183u16.to_le_bytes()); // EM_AARCH64
        b[24..32].copy_from_slice(&0x401000u64.to_le_bytes());
        b[32..40].copy_from_slice(&64u64.to_le_bytes());
        b[54..56].copy_from_slice(&56u16.to_le_bytes());
        b[56..58].copy_from_slice(&2u16.to_le_bytes());
        // ph0: PT_LOAD text at 0x400000, off 0, filesz 0x120, memsz 0x120 RX
        b[64..68].copy_from_slice(&1u32.to_le_bytes());
        b[68..72].copy_from_slice(&5u32.to_le_bytes());
        b[72..80].copy_from_slice(&0u64.to_le_bytes());
        b[80..88].copy_from_slice(&0x400000u64.to_le_bytes());
        b[96..104].copy_from_slice(&0x120u64.to_le_bytes());
        b[104..112].copy_from_slice(&0x120u64.to_le_bytes());
        // ph1: PT_LOAD data at 0x700000, off 0x180, filesz 0x20 memsz 0x100 RW
        let o = 64 + 56;
        b[o..o + 4].copy_from_slice(&1u32.to_le_bytes());
        b[o + 4..o + 8].copy_from_slice(&6u32.to_le_bytes());
        b[o + 8..o + 16].copy_from_slice(&0x180u64.to_le_bytes());
        b[o + 16..o + 24].copy_from_slice(&0x700000u64.to_le_bytes());
        b[o + 32..o + 40].copy_from_slice(&0x20u64.to_le_bytes());
        b[o + 40..o + 48].copy_from_slice(&0x100u64.to_le_bytes());
        for i in 0..0x20 { b[0x180 + i] = (i + 1) as u8; }
        b
    }

    #[test]
    fn load_segments_bss_and_auxv_stack() {
        let img = minimal_elf();
        let mut m = MockMem::new();
        let info = load_elf(&img, 0, &mut m).unwrap();
        assert_eq!(info.entry, 0x401000);
        assert_eq!(info.phdr_vaddr, 0x400040);
        assert_eq!(info.brk_start, 0x701000);
        assert_eq!(&m.read_vec(0x700000, 4)[..], &[1, 2, 3, 4]);
        assert_eq!(m.read_vec(0x700020, 0xe0).iter().all(|&b| b == 0), true);

        let sp = build_initial_stack(
            0x7fff_0000,
            &[b"/usr/bin/nova-shell"],
            &[b"PATH=/usr/bin"],
            &[
                (AT_PHDR, info.phdr_vaddr), (AT_PHENT, info.phent), (AT_PHNUM, info.phnum),
                (AT_PAGESZ, 4096), (AT_ENTRY, info.entry),
            ],
            &[0x55; 16],
            &mut m,
        ).unwrap();
        assert_eq!(sp & 15, 0);
        let rd_u64 = |a: u64| u64::from_le_bytes(m.read_vec(a, 8).try_into().unwrap());
        assert_eq!(rd_u64(sp), 1);
        let arg0 = rd_u64(sp + 8);
        assert_eq!(&m.read_vec(arg0, 20)[..], b"/usr/bin/nova-shell\0");
        assert_eq!(rd_u64(sp + 16), 0);
        assert_eq!(rd_u64(sp + 24) != 0, true); // envp[0]
        assert_eq!(rd_u64(sp + 32), 0); // envp NULL
    }
}
