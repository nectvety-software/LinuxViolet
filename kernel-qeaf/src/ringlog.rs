//! Persistent QEAF log ring stored in the `ramoops` reserved memory window.
//!
//! Layout (1 MiB at `ramoops_base + 0x400000`):
//!   `[0..8]`   = magic `QEAFLOG1`
//!   `[8..12]`  = head offset (relative to DATA_START = 64)
//!   `[12..16]` = capacity (DATA_END - DATA_START)
//!   `[16..24]` = sequence number (u64 LE)
//!   `[64..]`   = circular byte buffer; each record is `[u16 len][len bytes][u16 crc]`

pub const MAGIC: &[u8; 8] = b"QEAFLOG1";
pub const HEADER_SIZE: usize = 64;
pub const DEFAULT_SIZE: usize = 1024 * 1024;
pub const MAX_RECORD: usize = 1024;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LogError {
    BadMagic,
    BadCapacity,
    RecordTooLarge,
}

pub struct RingLog {
    pub capacity: usize,
}

impl RingLog {
    pub fn init(read: impl Fn(usize) -> u8, mut write: impl FnMut(usize, u8)) -> Result<Self, LogError> {
        for (i, b) in MAGIC.iter().enumerate() {
            if read(i) != *b {
                write(i, *b);
            }
        }
        let cap = DEFAULT_SIZE - HEADER_SIZE;
        let cap_bytes = (cap as u32).to_le_bytes();
        for i in 0..4 {
            write(12 + i, cap_bytes[i]);
        }
        let head = read_u32(&read, 8);
        if (head as usize) >= cap {
            for i in 0..4 { write(8 + i, 0); }
        }
        Ok(Self { capacity: cap })
    }

    pub fn head(read: impl Fn(usize) -> u8) -> usize {
        read_u32(&read, 8) as usize
    }

    pub fn append(
        &self,
        msg: &[u8],
        read: impl Fn(usize) -> u8,
        mut write: impl FnMut(usize, u8),
    ) -> Result<(), LogError> {
        if msg.len() > MAX_RECORD {
            return Err(LogError::RecordTooLarge);
        }
        let mut head = Self::head(&read);
        if head >= self.capacity {
            head = 0;
        }
        let len = msg.len() as u16;
        let crc = simple_checksum(msg);
        let rec_len = 2 + msg.len() + 2;
        write_bytes(&mut write, HEADER_SIZE + head, &len.to_le_bytes());
        write_bytes(&mut write, HEADER_SIZE + ((head + 2) % self.capacity), msg);
        write_bytes(&mut write, HEADER_SIZE + ((head + 2 + msg.len()) % self.capacity), &crc.to_le_bytes());
        let next = (head + rec_len) % self.capacity;
        write_bytes(&mut write, 8, &(next as u32).to_le_bytes());
        let seq = u64::from_le_bytes([
            read(16), read(17), read(18), read(19), read(20), read(21), read(22), read(23),
        ]) + 1;
        write_bytes(&mut write, 16, &seq.to_le_bytes());
        Ok(())
    }
}

fn read_u32(read: &impl Fn(usize) -> u8, off: usize) -> u32 {
    u32::from_le_bytes([read(off), read(off + 1), read(off + 2), read(off + 3)])
}

fn write_bytes(write: &mut impl FnMut(usize, u8), start: usize, bytes: &[u8]) {
    for (i, b) in bytes.iter().enumerate() {
        write(start + i, *b);
    }
}

pub fn simple_checksum(data: &[u8]) -> u16 {
    let mut sum: u32 = 0;
    for &b in data {
        sum = (sum + b as u32) & 0xffff;
    }
    sum as u16
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn initializes_and_appends_records_in_ram() {
        let mut mem = vec![0u8; DEFAULT_SIZE];
        let p = mem.as_mut_ptr();
        let r = |i: usize| unsafe { *p.add(i) };
        let mut w = |i: usize, b: u8| unsafe { *p.add(i) = b };
        let log = RingLog::init(r, &mut w).unwrap();
        assert_eq!(&mem[..8], MAGIC);
        assert_eq!(RingLog::head(r), 0);
        log.append(b"QEAF boot", r, &mut w).unwrap();
        assert_eq!(RingLog::head(r), 2 + 9 + 2);
        assert_eq!(&mem[HEADER_SIZE + 2..HEADER_SIZE + 11], b"QEAF boot");
        assert_eq!(u64::from_le_bytes(mem[16..24].try_into().unwrap()), 1);
        assert_eq!(log.append(&vec![b'x'; MAX_RECORD + 1], r, &mut w), Err(LogError::RecordTooLarge));
    }

    #[test]
    fn checksum_is_stable() {
        assert_eq!(simple_checksum(b"abc"), 294);
        assert_eq!(simple_checksum(b""), 0);
    }
}
