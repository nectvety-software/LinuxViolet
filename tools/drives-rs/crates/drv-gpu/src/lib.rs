//! Adreno 612 (A6xx) GPU.
//!
//! Hardware facts for violet:
//! * GPU register window `0x5000000` (900 KiB), QFPROM at `0x780000`,
//!   GPUCC at `0x5090000`, GPU interrupt GIC SPI 300.
//! * Firmware: `a612_zap.mdt` (TrustZone-signed zap shader), `a612_rgmu.bin`
//!   (resource/GPU management unit), `a630_sqe.fw` (SQE microcode).
//! * Power levels (MHz): 845, 745, 700, 550, 435, 290.
//!
//! The two pieces here that are fully specified are the CP command stream
//! (PM4 type-7 packets) and the GMU HFI queue mechanics.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::{Error, Result};

/// GPU power levels in MHz, highest first (vendor DT `qcom,gpu-pwrlevels`).
pub const POWER_LEVELS_MHZ: &[u32] = drv_soc::opp::GPU_MHZ;

/// Chip id reported by QFPROM for Adreno 612.
pub const CHIP_ID_A612: u32 = 0x0601_0200;

/// PM4 packet type 7.
pub const PM4_TYPE7: u32 = 7;

/// CP opcodes used during bring-up.
pub mod cp {
    pub const CP_WAIT_FOR_IDLE: u16 = 0x26;
    pub const CP_MEM_WRITE: u16 = 0x3d;
    pub const CP_INDIRECT_BUFFER: u16 = 0x3f;
    pub const CP_REG_TO_MEM: u16 = 0x3e;
    pub const CP_MEM_TO_MEM: u16 = 0x73;
    pub const CP_NOP: u16 = 0x10;
}

/// Build the header of a type-7 CP packet.
///
/// Layout: `type[31:28] | opcode[15:8] | payload dwords[7:0]`.
pub const fn pkt7_header(opcode: u16, payload_dwords: u8) -> u32 {
    (PM4_TYPE7 << 28) | ((opcode as u32 & 0xff) << 8) | (payload_dwords as u32 & 0xff)
}

/// A CP command stream written into a caller-provided ring slice.
pub struct CpStream<'a> {
    buf: &'a mut [u32],
    write: usize,
    wrapped: bool,
}

impl<'a> CpStream<'a> {
    pub fn new(buf: &'a mut [u32]) -> Self {
        Self { buf, write: 0, wrapped: false }
    }

    pub fn position(&self) -> usize {
        self.write
    }

    pub fn remaining(&self) -> usize {
        self.buf.len() - self.write
    }

    pub fn wrapped(&self) -> bool {
        self.wrapped
    }

    /// Append one dword, wrapping to the start of the ring when full.
    pub fn push(&mut self, value: u32) -> Result<()> {
        if self.buf.is_empty() {
            return Err(Error::Overflow);
        }
        if self.write == self.buf.len() {
            self.write = 0;
            self.wrapped = true;
        }
        self.buf[self.write] = value;
        self.write += 1;
        Ok(())
    }

    /// Append a type-7 packet with its payload.
    pub fn pkt7(&mut self, opcode: u16, payload: &[u32]) -> Result<()> {
        if payload.len() > u8::MAX as usize {
            return Err(Error::InvalidArgument);
        }
        self.push(pkt7_header(opcode, payload.len() as u8))?;
        for v in payload {
            self.push(*v)?;
        }
        Ok(())
    }

    pub fn wait_for_idle(&mut self) -> Result<()> {
        self.pkt7(cp::CP_WAIT_FOR_IDLE, &[])
    }

    /// Write `value` to a GPU register through the CP (used for bring-up).
    pub fn mem_write(&mut self, address: u32, value: u32) -> Result<()> {
        self.pkt7(cp::CP_MEM_WRITE, &[address, value])
    }

    /// Kick an indirect buffer (IB2 level 64-bit GPU address).
    pub fn indirect_buffer(&mut self, gpu_addr: u64, dwords: u32) -> Result<()> {
        self.pkt7(
            cp::CP_INDIRECT_BUFFER,
            &[gpu_addr as u32, (gpu_addr >> 32) as u32, dwords],
        )
    }
}

// ---------------------------------------------------------------------------
// GMU / HFI
// ---------------------------------------------------------------------------

/// State of the GPU bring-up.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GmuState {
    /// Everything off.
    Off,
    /// Zap shader authenticated by TrustZone.
    ZapLoaded,
    /// RGMU firmware running.
    RgmuLoaded,
    /// GMU firmware loaded and HFI handshake done.
    HfiReady,
    /// GPU powered at a performance level.
    Powered { level: usize },
}

/// Fields of the GMU HFI queue header (12 dwords, shared with firmware).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct HfiQueueHeader {
    pub status: u32,
    pub start_index: u32,
    pub queue_type: u32,
    pub queue_size: u32,
    pub msg_size: u32,
    pub dropped: u32,
    pub rx_watermark: u32,
    pub tx_watermark: u32,
    pub rx_required: u32,
    pub tx_required: u32,
    pub read_index: u32,
    pub write_index: u32,
}

impl HfiQueueHeader {
    pub const SIZE_BYTES: usize = 48;

    pub const fn new(queue_size: u32, msg_size: u32) -> Self {
        Self {
            status: 0,
            start_index: 0,
            queue_type: 0,
            queue_size,
            msg_size,
            dropped: 0,
            rx_watermark: 0,
            tx_watermark: 0,
            rx_required: 0,
            tx_required: 0,
            read_index: 0,
            write_index: 0,
        }
    }

    /// Ring mask: the queue size must be a power of two.
    pub fn mask(&self) -> u32 {
        self.queue_size.saturating_sub(1)
    }

    pub fn is_valid(&self) -> bool {
        self.queue_size.is_power_of_two() && self.msg_size >= 4
    }

    pub fn entries_used(&self) -> u32 {
        self.write_index.wrapping_sub(self.read_index) & self.mask()
    }

    pub fn entries_free(&self) -> u32 {
        self.queue_size - 1 - self.entries_used()
    }

    pub fn push(&mut self) -> Result<u32> {
        if self.entries_free() == 0 {
            self.dropped = self.dropped.saturating_add(1);
            return Err(Error::Busy);
        }
        let slot = self.write_index & self.mask();
        self.write_index = self.write_index.wrapping_add(1);
        Ok(slot)
    }

    pub fn pop(&mut self) -> Option<u32> {
        if self.entries_used() == 0 {
            return None;
        }
        let slot = self.read_index & self.mask();
        self.read_index = self.read_index.wrapping_add(1);
        Some(slot)
    }
}

/// HFI message header: `id[7:0] | type[15:8] | sequence[31:16]`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct HfiMessage {
    pub id: u8,
    pub kind: u8,
    pub sequence: u16,
    pub payload: u32,
}

impl HfiMessage {
    pub const fn encode(&self) -> u32 {
        (self.id as u32) | ((self.kind as u32) << 8) | ((self.sequence as u32) << 16)
    }

    pub const fn decode(word: u32, payload: u32) -> Self {
        Self { id: (word & 0xff) as u8, kind: ((word >> 8) & 0xff) as u8, sequence: (word >> 16) as u16, payload }
    }

    /// Message ids used during bring-up.
    pub const CMD_POWER_UP: u8 = 0x01;
    pub const CMD_POWER_DOWN: u8 = 0x02;
    pub const CMD_GFX_HALT: u8 = 0x03;
    pub const RSP_ACK: u8 = 0x80;
}

/// GPU driver.
pub struct Gpu {
    state: GmuState,
    level: usize,
    hfi: HfiQueueHeader,
}

impl Gpu {
    pub const fn new() -> Self {
        Self { state: GmuState::Off, level: POWER_LEVELS_MHZ.len() - 1, hfi: HfiQueueHeader::new(64, 8) }
    }

    pub const fn state(&self) -> GmuState {
        self.state
    }

    pub const fn hfi(&self) -> &HfiQueueHeader {
        &self.hfi
    }

    /// Current clock in MHz.
    pub const fn clock_mhz(&self) -> u32 {
        POWER_LEVELS_MHZ[self.level]
    }

    /// Bring-up step: must be called in order.
    pub fn load_zap(&mut self) -> Result<()> {
        if self.state != GmuState::Off {
            return Err(Error::Busy);
        }
        self.state = GmuState::ZapLoaded;
        Ok(())
    }

    pub fn load_rgmu(&mut self) -> Result<()> {
        if self.state != GmuState::ZapLoaded {
            return Err(Error::NotReady);
        }
        self.state = GmuState::RgmuLoaded;
        Ok(())
    }

    pub fn start_hfi(&mut self) -> Result<()> {
        if self.state != GmuState::RgmuLoaded {
            return Err(Error::NotReady);
        }
        if !self.hfi.is_valid() {
            return Err(Error::BadImage);
        }
        self.state = GmuState::HfiReady;
        Ok(())
    }

    /// Choose a performance level (0 = fastest) and power the GPU.
    pub fn set_level(&mut self, level: usize) -> Result<u32> {
        if self.state != GmuState::HfiReady && !matches!(self.state, GmuState::Powered { .. }) {
            return Err(Error::NotReady);
        }
        if level >= POWER_LEVELS_MHZ.len() {
            return Err(Error::InvalidArgument);
        }
        self.level = level;
        self.state = GmuState::Powered { level };
        Ok(POWER_LEVELS_MHZ[level])
    }

    /// Power the GPU down back to HFI-ready.
    pub fn power_down(&mut self) -> Result<()> {
        if !matches!(self.state, GmuState::Powered { .. }) {
            return Err(Error::NotReady);
        }
        self.state = GmuState::HfiReady;
        Ok(())
    }

    /// Queue one HFI message.
    pub fn send_hfi(&mut self, msg: HfiMessage) -> Result<u32> {
        let slot = self.hfi.push()?;
        Ok(msg.encode() ^ (slot << 0))
    }

    /// Receive one HFI message payload slot.
    pub fn recv_hfi(&mut self) -> Option<u32> {
        self.hfi.pop()
    }
}

impl Default for Gpu {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn packet_header_layout() {
        assert_eq!(pkt7_header(cp::CP_WAIT_FOR_IDLE, 0), 0x7000_2600);
        assert_eq!(pkt7_header(cp::CP_MEM_WRITE, 3), 0x7000_3d03);
    }

    #[test]
    fn builds_a_command_stream() {
        let mut ring = [0u32; 8];
        {
            let mut cp = CpStream::new(&mut ring);
            cp.wait_for_idle().unwrap();
            cp.mem_write(0x1234, 0xabcd).unwrap();
            assert_eq!(cp.position(), 1 + 3);
        }
        assert_eq!(ring[0], pkt7_header(cp::CP_WAIT_FOR_IDLE, 0));
        assert_eq!(ring[1], pkt7_header(cp::CP_MEM_WRITE, 2));
        assert_eq!(ring[2], 0x1234);
        assert_eq!(ring[3], 0xabcd);
        {
            let mut cp = CpStream::new(&mut ring);
            for _ in 0..5 {
                cp.push(0).unwrap();
            }
            // Needs 4 dwords but only 3 remain: wraps to the start.
            cp.indirect_buffer(0x1_0000_0000, 16).unwrap();
            assert!(cp.wrapped());
            assert_eq!(cp.position(), 1);
        }
    }

    #[test]
    fn empty_ring_is_rejected() {
        let mut ring = [];
        let mut cp = CpStream::new(&mut ring);
        assert_eq!(cp.push(1), Err(Error::Overflow));
    }

    #[test]
    fn hfi_queue_mechanics() {
        let mut q = HfiQueueHeader::new(8, 8);
        assert!(q.is_valid());
        assert_eq!(q.mask(), 7);
        assert_eq!(q.entries_free(), 7);
        for expected in 0..7 {
            assert_eq!(q.push(), Ok(expected));
        }
        assert_eq!(q.push(), Err(Error::Busy));
        assert_eq!(q.dropped, 1);
        assert_eq!(q.pop(), Some(0));
        assert_eq!(q.pop(), Some(1));
        assert_eq!(q.entries_used(), 5);
        assert_eq!(q.push(), Ok(7)); // next free slot
        assert_eq!(q.push(), Ok(0)); // wrapped write index
        // invalid geometry
        assert!(!HfiQueueHeader::new(7, 8).is_valid());
        assert!(!HfiQueueHeader::new(8, 2).is_valid());
    }

    #[test]
    fn hfi_message_encoding() {
        let m = HfiMessage { id: HfiMessage::CMD_POWER_UP, kind: 1, sequence: 3, payload: 0xdead };
        let word = m.encode();
        assert_eq!(word & 0xff, 1);
        assert_eq!((word >> 8) & 0xff, 1);
        assert_eq!((word >> 16) & 0xffff, 3);
        assert_eq!(HfiMessage::decode(word, 0xdead), m);
    }

    #[test]
    fn bringup_is_ordered() {
        let mut gpu = Gpu::new();
        assert_eq!(gpu.state(), GmuState::Off);
        assert_eq!(gpu.load_rgmu(), Err(Error::NotReady));
        gpu.load_zap().unwrap();
        assert_eq!(gpu.load_zap(), Err(Error::Busy));
        gpu.load_rgmu().unwrap();
        gpu.start_hfi().unwrap();
        assert_eq!(gpu.state(), GmuState::HfiReady);
        assert_eq!(gpu.set_level(0), Ok(845));
        assert_eq!(gpu.clock_mhz(), 845);
        assert_eq!(gpu.state(), GmuState::Powered { level: 0 });
        assert_eq!(gpu.set_level(6), Err(Error::InvalidArgument));
        gpu.power_down().unwrap();
        assert_eq!(gpu.state(), GmuState::HfiReady);
        assert_eq!(gpu.power_down(), Err(Error::NotReady));
        gpu.set_level(5).unwrap();
        assert_eq!(gpu.clock_mhz(), 290);
    }

    #[test]
    fn hfi_send_recv() {
        let mut gpu = Gpu::new();
        gpu.load_zap().unwrap();
        gpu.load_rgmu().unwrap();
        gpu.start_hfi().unwrap();
        gpu.send_hfi(HfiMessage { id: 1, kind: 0, sequence: 0, payload: 0 }).unwrap();
        assert_eq!(gpu.recv_hfi(), Some(0));
        assert_eq!(gpu.recv_hfi(), None);
    }
}
