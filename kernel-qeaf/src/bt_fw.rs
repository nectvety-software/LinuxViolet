//! WCN3990 Bluetooth H4 firmware download protocol (vendor `btqca.c`).
//!
//! A firmware TLV is split into <= 243-byte segments; each segment is sent as
//! an HCI command `0xfc20` with parameter `[0x1e, seg_size, ...seg_data]`:
//! `[0x01, 0x20, 0xfc, seg_size + 2, 0x1e, seg_size, <seg_data>]`.
//! At 115200 8N1 the wire rate is 11,520 B/s, so a full 243-byte segment
//! takes ~21.6 ms; pacing 25 ms per segment prevents UART TX queue overruns.

use drv_wireless::bt::opcode;

pub const H4_COMMAND: u8 = 0x01;
pub const EDL_PATCH_CMD_OPCODE: u16 = opcode::QCA_PATCH; // 0xfc20
pub const EDL_PATCH_TLV_REQ_CMD: u8 = 0x1e;
pub const MAX_SIZE_PER_TLV_SEGMENT: usize = 243;
pub const MAX_FRAME_LEN: usize = MAX_SIZE_PER_TLV_SEGMENT + 6; // 249 bytes
pub const TLV_TYPE_PATCH: u8 = 1;
pub const TLV_TYPE_NVM: u8 = 2;
/// WCN3990 NVM (crnv21.bin) has a 4-byte sub-header after `type_len`.
pub const WCN3990_NVM_SUBHEADER_LEN: usize = 4;
/// Pacing used by the vendor driver at 115200 baud.
pub const PACING_115200_US: u64 = 25_000;

pub const fn frame_len(seg_size: usize) -> Option<usize> {
    if seg_size == 0 || seg_size > MAX_SIZE_PER_TLV_SEGMENT {
        None
    } else {
        Some(seg_size + 6)
    }
}

pub const fn segment_count(total_bytes: usize) -> usize {
    if total_bytes == 0 {
        return 0;
    }
    (total_bytes + MAX_SIZE_PER_TLV_SEGMENT - 1) / MAX_SIZE_PER_TLV_SEGMENT
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FwError {
    EmptySegment,
    SegmentTooLarge,
    OutputTooSmall,
}

/// Encode one H4 command frame for a single TLV segment.
pub fn encode_segment(seg: &[u8], out: &mut [u8; MAX_FRAME_LEN]) -> Result<usize, FwError> {
    if seg.is_empty() {
        return Err(FwError::EmptySegment);
    }
    if seg.len() > MAX_SIZE_PER_TLV_SEGMENT {
        return Err(FwError::SegmentTooLarge);
    }
    if out.len() < seg.len() + 6 {
        return Err(FwError::OutputTooSmall);
    }
    out[0] = H4_COMMAND;
    out[1..3].copy_from_slice(&EDL_PATCH_CMD_OPCODE.to_le_bytes());
    out[3] = (seg.len() + 2) as u8; // HCI parameter length
    out[4] = EDL_PATCH_TLV_REQ_CMD;
    out[5] = seg.len() as u8;
    out[6..6 + seg.len()].copy_from_slice(seg);
    Ok(seg.len() + 6)
}

/// Decode `type_len` (u32 LE) from a TLV header: type = low byte, length = high 24 bits.
pub fn tlv_type_and_len(header: &[u8; 4]) -> (u8, u32) {
    let v = u32::from_le_bytes(*header);
    ((v & 0xff) as u8, v >> 8)
}

/// Time in microseconds to clock `len` bytes at `baud` (10 bits/byte, 8N1).
pub fn wire_time_us(len: usize, baud: u32) -> u64 {
    if baud == 0 { return 0; }
    (len as u64 * 10 * 1_000_000) / baud as u64
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn encodes_vendor_h4_frame() {
        let seg = [0xABu8; 243];
        let mut frame = [0u8; MAX_FRAME_LEN];
        let n = encode_segment(&seg, &mut frame).unwrap();
        assert_eq!(n, 249);
        assert_eq!(&frame[..6], &[0x01, 0x20, 0xfc, 0xf5, 0x1e, 0xf3]);
        assert_eq!(&frame[6..], &seg[..]);
        assert_eq!(encode_segment(&[], &mut frame), Err(FwError::EmptySegment));
    }

    #[test]
    fn tlv_headers_and_pacing() {
        assert_eq!(tlv_type_and_len(&[0x01, 0x34, 0x12, 0x00]), (1, 0x1234));
        assert_eq!(segment_count(0), 0);
        assert_eq!(segment_count(243), 1);
        assert_eq!(segment_count(244), 2);
        assert!(wire_time_us(MAX_FRAME_LEN, 115200) <= PACING_115200_US);
        assert_eq!(MAX_FRAME_LEN, 249);
    }
}
