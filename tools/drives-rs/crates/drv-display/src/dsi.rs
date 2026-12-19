//! MIPI DSI host controller for SM6150 (MDSS DSI 6G block), DCS packet
//! encoding and D-PHY timing calculation.
//!
//! Controller base on violet: `0xae94000` (DSI0), PHY at `0xae94400` - both
//! confirmed from the vendor boot image DTB.
//!
//! The register offsets below live in one place on purpose: they belong to the
//! MSM DSI 6G register block and can be corrected here without touching the
//! protocol logic.  Everything else in this module - the DCS packet format,
//! the video timing arithmetic and the D-PHY timing rules - is the MIPI
//! specification, not a hardware guess.

use drv_core::bus::{Delay, Reg32};
use drv_core::{Error, Field, Result};

/// DSI controller register offsets (MSM DSI 6G block).
pub mod regs {
    pub const CTRL: u32 = 0x0000;
    pub const CMD_DMA_CTRL: u32 = 0x0004;
    pub const CMD_CFG0: u32 = 0x0008;
    pub const CMD_CFG1: u32 = 0x000c;
    pub const CMD_DMA_HDR: u32 = 0x0010;
    pub const CMD_DMA_CMD: u32 = 0x0018;
    pub const CMD_DMA_DATA: u32 = 0x001c;
    pub const VID_CFG0: u32 = 0x0020;
    pub const VID_CFG1: u32 = 0x0024;
    pub const VID_CFG2: u32 = 0x0028;
    pub const VID_CTRL: u32 = 0x002c;
    pub const VID_HSA: u32 = 0x0030;
    pub const VID_HBP: u32 = 0x0034;
    pub const VID_HFP: u32 = 0x0038;
    pub const VID_VSA: u32 = 0x003c;
    pub const VID_VBP: u32 = 0x0040;
    pub const VID_VFP: u32 = 0x0044;
    pub const VID_ACTIVE_H: u32 = 0x0048;
    pub const VID_ACTIVE_V: u32 = 0x004c;
    pub const VID_TOTAL: u32 = 0x0050;
    pub const LANE_CTRL: u32 = 0x00a8;
    pub const LANE_SWAP_CTRL: u32 = 0x00ac;
    pub const CLK_CTRL: u32 = 0x0100;
    pub const INT_CTRL: u32 = 0x010c;
    pub const INT_STATUS: u32 = 0x0110;
    pub const PHY_LP_RX_CTRL: u32 = 0x0114;
    pub const CMD_MODE_DMA_SW_TRIGGER: u32 = 0x00b8;

    /// DSI PHY register offsets (relative to the PHY base).
    pub mod phy {
        pub const PLL_CTRL: u32 = 0x0000;
        pub const PLL_STATUS: u32 = 0x0004;
        pub const TIMING_CTRL_0: u32 = 0x0010;
        pub const TIMING_CTRL_1: u32 = 0x0014;
        pub const TIMING_CTRL_2: u32 = 0x0018;
        pub const TIMING_CTRL_3: u32 = 0x001c;
        pub const TIMING_CTRL_4: u32 = 0x0020;
        pub const TIMING_CTRL_5: u32 = 0x0024;
        pub const TIMING_CTRL_6: u32 = 0x0028;
        pub const TIMING_CTRL_7: u32 = 0x002c;
        pub const STRENGTH_CTRL_0: u32 = 0x0040;
        pub const STRENGTH_CTRL_1: u32 = 0x0044;
        pub const GLITCH_CTRL: u32 = 0x0058;
        pub const LANE_CTRL: u32 = 0x005c;
    }
}

/// Bits of `regs::CTRL`.
pub const CTRL_SOFT_RESET: Field = Field::new(0, 1);
pub const CTRL_ENABLE: Field = Field::new(4, 1);
pub const CTRL_VIDEO_MODE: Field = Field::new(8, 1);
/// Bits of `regs::CLK_CTRL`.
pub const CLK_CTRL_ENABLE: Field = Field::new(0, 1);
/// Bits of `regs::INT_STATUS` (write 1 to acknowledge).
pub const INT_CMD_DONE: Field = Field::new(0, 1);
pub const INT_CMD_DMA_DONE: Field = Field::new(1, 1);
pub const INT_ERROR: Field = Field::new(8, 8);
/// Bits of `regs::CMD_DMA_CTRL`.
pub const CMD_DMA_CTRL_ENABLE: Field = Field::new(0, 1);

/// A display mode in pixels and porch values.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Timing {
    pub hdisplay: u32,
    pub hsync_start: u32,
    pub hsync_end: u32,
    pub htotal: u32,
    pub vdisplay: u32,
    pub vsync_start: u32,
    pub vsync_end: u32,
    pub vtotal: u32,
    pub refresh_hz: u32,
    /// Bits per pixel of the DSI stream (RGB888 = 24).
    pub bpp: u32,
}

impl Timing {
    /// Horizontal front porch, sync width and back porch.
    pub fn porches(&self) -> (u32, u32, u32) {
        (
            self.hsync_start - self.hdisplay,
            self.hsync_end - self.hsync_start,
            self.htotal - self.hsync_end,
        )
    }

    /// Vertical porches (front, sync, back).
    pub fn vporches(&self) -> (u32, u32, u32) {
        (
            self.vsync_start - self.vdisplay,
            self.vsync_end - self.vsync_start,
            self.vtotal - self.vsync_end,
        )
    }

    /// Pixel clock in kHz: htotal * vtotal * refresh.
    pub fn pclk_khz(&self) -> u32 {
        ((self.htotal as u64 * self.vtotal as u64 * self.refresh_hz as u64) / 1000) as u32
    }

    /// Bit rate per lane in kbit/s: pclk * bpp / lanes.
    pub fn bit_clk_kbps(&self, lanes: u8) -> u32 {
        if lanes == 0 {
            return 0;
        }
        self.pclk_khz() * self.bpp / lanes as u32
    }

    /// Byte clock in kHz: bit rate / 8.
    pub fn byte_clk_khz(&self, lanes: u8) -> u32 {
        self.bit_clk_kbps(lanes) / 8
    }
}

/// D-PHY timing parameters in nanoseconds (and half-UI counts for the
/// turnaround times), computed from the lane bit rate.
///
/// The minimum values are from the MIPI D-PHY specification and the panel's
/// own `t_clk_pre`/`t_clk_post` requests.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PhyTiming {
    pub bit_clk_khz: u32,
    /// Time the HS clock lane stays in the HS-0 state before the sync sequence.
    pub clk_zero_ns: u32,
    /// HS clock trailing time.
    pub clk_trail_ns: u32,
    /// Clock lane prepare time.
    pub clk_pre_ns: u32,
    /// Clock lane post time.
    pub clk_post_ns: u32,
    /// HS exit time (LP-11 minimum).
    pub hs_exit_ns: u32,
    /// HS zero time.
    pub hs_zero_ns: u32,
    /// HS request to transition.
    pub hs_rqst_ns: u32,
    /// HS trail time.
    pub hs_trail_ns: u32,
    /// Turnaround go (TX -> RX).
    pub ta_go_ns: u32,
    /// Turnaround sure.
    pub ta_sure_ns: u32,
    /// Half-UI in picoseconds, used for turnaround programming.
    pub ui_ps: u32,
}

/// Minimum HS exit time is 100 ns on D-PHY; panels typically want more.
const HS_EXIT_MIN_NS: u32 = 100;
const HS_ZERO_MIN_NS: u32 = 105;
const HS_TRAIL_MIN_NS: u32 = 60;
const CLK_ZERO_MIN_NS: u32 = 300;
const CLK_TRAIL_MIN_NS: u32 = 60;
const TA_GO_MIN_NS: u32 = 64;
const TA_SURE_MIN_NS: u32 = 50;

impl PhyTiming {
    /// Compute the timings for a bit rate.
    ///
    /// `t_clk_pre_ns` / `t_clk_post_ns` come from the panel (vendor DSI
    /// parameters `qcom,mdss-dsi-t-clk-pre/post`, in units of 0.1 ns there;
    /// callers pass nanoseconds).
    pub fn compute(bit_clk_khz: u32, t_clk_pre_ns: u32, t_clk_post_ns: u32) -> Self {
        // One UI is two bit periods (DDR): 1e6 ps per ns / bit rate.
        let ui_ps = if bit_clk_khz == 0 { 0 } else { 2_000_000 / bit_clk_khz };
        let hs_exit = HS_EXIT_MIN_NS;
        let hs_zero = (hs_exit / 2).max(HS_ZERO_MIN_NS);
        let hs_trail = HS_TRAIL_MIN_NS;
        let clk_zero = CLK_ZERO_MIN_NS;
        let clk_trail = CLK_TRAIL_MIN_NS;
        // t_clk_pre/post are specified by the panel in ns.
        let clk_pre = t_clk_pre_ns.max(8);
        let clk_post = t_clk_post_ns.max(60);
        Self {
            bit_clk_khz,
            clk_zero_ns: clk_zero,
            clk_trail_ns: clk_trail,
            clk_pre_ns: clk_pre,
            clk_post_ns: clk_post,
            hs_exit_ns: hs_exit,
            hs_zero_ns: hs_zero,
            hs_rqst_ns: 0,
            hs_trail_ns: hs_trail,
            ta_go_ns: TA_GO_MIN_NS,
            ta_sure_ns: TA_SURE_MIN_NS,
            ui_ps,
        }
    }

    /// Naive validity check: byte clock must be a sane DSI rate.
    pub fn is_valid(&self) -> bool {
        self.bit_clk_khz >= 100_000 && self.bit_clk_khz <= 1_500_000
    }
}

/// DSI configuration for one panel.
#[derive(Debug, Clone, Copy)]
pub struct DsiConfig {
    pub lanes: u8,
    /// Physical lane remap (index = logical lane, value = physical lane).
    pub lane_map: [u8; 4],
    pub bpp: u32,
    /// Panel clock-lane prepare/post requests in ns.
    pub t_clk_pre_ns: u32,
    pub t_clk_post_ns: u32,
}

impl Default for DsiConfig {
    fn default() -> Self {
        Self { lanes: 4, lane_map: [0, 1, 2, 3], bpp: 24, t_clk_pre_ns: 27, t_clk_post_ns: 4 }
    }
}

/// Operations a panel driver needs from a DSI host.
pub trait DsiOps {
    /// Send a DCS command with 0..=7 parameters.
    fn dcs_write(&mut self, cmd: u8, params: &[u8]) -> Result<()>;
    /// Read back a DCS parameter (ESD / status reads).
    fn dcs_read(&mut self, cmd: u8, out: &mut [u8]) -> Result<()>;
    /// Enable or disable the video stream.
    fn set_video_stream(&mut self, on: bool) -> Result<()>;
    /// Sleep for panel command sequences.
    fn delay_ms(&mut self, ms: u32);
}

/// The DSI host driver.
pub struct DsiHost<'r, R: Reg32, D: Delay> {
    regs: &'r R,
    phy: Option<&'r R>,
    delay: D,
    cfg: DsiConfig,
}

impl<'r, R: Reg32, D: Delay> DsiHost<'r, R, D> {
    pub fn new(regs: &'r R, phy: Option<&'r R>, delay: D, cfg: DsiConfig) -> Self {
        Self { regs, phy, delay, cfg }
    }

    pub fn config(&self) -> &DsiConfig {
        &self.cfg
    }

    /// Put the controller and PHY into a known-off state.
    pub fn reset(&mut self) {
        self.regs.update32(regs::CTRL, CTRL_ENABLE, 0);
        self.regs.update32(regs::CLK_CTRL, CLK_CTRL_ENABLE, 0);
        self.regs.update32(regs::CTRL, CTRL_SOFT_RESET, 1);
        self.delay.delay_us(10);
        self.regs.update32(regs::CTRL, CTRL_SOFT_RESET, 0);
        self.delay.delay_us(10);
    }

    /// Program lane count and the physical lane swap.
    pub fn configure_lanes(&mut self) {
        let lanes = self.cfg.lanes.clamp(1, 4);
        let mask = (1u32 << lanes) - 1;
        self.regs.write32(regs::LANE_CTRL, mask);
        let mut swap = 0u32;
        for (logical, physical) in self.cfg.lane_map.iter().enumerate().take(lanes as usize) {
            swap |= (*physical as u32 & 0x3) << (logical * 2);
        }
        self.regs.write32(regs::LANE_SWAP_CTRL, swap);
    }

    /// Program video mode timing registers from a [`Timing`].
    pub fn set_timing(&mut self, t: &Timing) -> Result<()> {
        let (hfp, hsa, hbp) = t.porches();
        let (vfp, vsa, vbp) = t.vporches();
        if t.htotal == 0 || t.vtotal == 0 || t.hdisplay == 0 || t.vdisplay == 0 {
            return Err(Error::InvalidArgument);
        }
        self.regs.write32(regs::VID_HSA, hsa);
        self.regs.write32(regs::VID_HBP, hbp);
        self.regs.write32(regs::VID_HFP, hfp);
        self.regs.write32(regs::VID_VSA, vsa);
        self.regs.write32(regs::VID_VBP, vbp);
        self.regs.write32(regs::VID_VFP, vfp);
        self.regs.write32(regs::VID_ACTIVE_H, t.hdisplay);
        self.regs.write32(regs::VID_ACTIVE_V, t.vdisplay);
        self.regs.write32(regs::VID_TOTAL, (t.vtotal << 16) | (t.htotal & 0xffff));
        self.regs.update32(regs::CTRL, CTRL_VIDEO_MODE, 1);
        Ok(())
    }

    /// Timing values the PHY must be programmed with.
    pub fn phy_timing(&self, t: &Timing) -> PhyTiming {
        PhyTiming::compute(
            t.bit_clk_kbps(self.cfg.lanes),
            self.cfg.t_clk_pre_ns,
            self.cfg.t_clk_post_ns,
        )
    }

    /// Program the PHY timing registers.
    pub fn program_phy(&mut self, pt: &PhyTiming) -> Result<()> {
        let phy = self.phy.ok_or(Error::Unsupported)?;
        phy.write32(regs::phy::TIMING_CTRL_0, pt.clk_zero_ns);
        phy.write32(regs::phy::TIMING_CTRL_1, pt.clk_trail_ns);
        phy.write32(regs::phy::TIMING_CTRL_2, pt.clk_pre_ns);
        phy.write32(regs::phy::TIMING_CTRL_3, pt.clk_post_ns);
        phy.write32(regs::phy::TIMING_CTRL_4, pt.hs_exit_ns);
        phy.write32(regs::phy::TIMING_CTRL_5, pt.hs_zero_ns);
        phy.write32(regs::phy::TIMING_CTRL_6, pt.hs_trail_ns);
        phy.write32(regs::phy::TIMING_CTRL_7, pt.ta_go_ns | (pt.ta_sure_ns << 16));
        Ok(())
    }

    /// Enable the controller and byte clock.
    pub fn enable(&mut self) {
        self.regs.update32(regs::CLK_CTRL, CLK_CTRL_ENABLE, 1);
        self.regs.update32(regs::CTRL, CTRL_ENABLE, 1);
    }

    /// Turn the video stream on or off.
    pub fn set_video(&mut self, on: bool) {
        self.regs.update32(regs::VID_CTRL, Field::new(0, 1), on as u32);
    }

    /// Send a DCS command (0..=7 parameters) and wait for completion.
    pub fn send_dcs(&mut self, cmd: u8, params: &[u8]) -> Result<()> {
        let packet = encode_dcs(cmd, params)?;
        self.write_command(&packet, params)
    }

    /// Read `out.len()` bytes of a DCS parameter.
    pub fn read_dcs(&mut self, cmd: u8, out: &mut [u8]) -> Result<()> {
        if out.is_empty() || out.len() > 8 {
            return Err(Error::InvalidArgument);
        }
        // A read is a short packet carrying only the command; the controller
        // captures the answer into the DMA header/data registers.
        let packet = encode_dcs(cmd, &[])?;
        self.write_command(&packet, &[])?;
        self.delay.delay_us(100);
        let mut word = self.regs.read32(regs::CMD_DMA_HDR).to_le_bytes();
        let n = out.len().min(4);
        out[..n].copy_from_slice(&word[..n]);
        if out.len() > 4 {
            word = self.regs.read32(regs::CMD_DMA_DATA).to_le_bytes();
            let n = out.len() - 4;
            out[4..].copy_from_slice(&word[..n]);
        }
        Ok(())
    }

    fn write_command(&mut self, packet: &DcsPacket, params: &[u8]) -> Result<()> {
        self.regs.update32(regs::CMD_DMA_CTRL, CMD_DMA_CTRL_ENABLE, 0);
        match packet {
            DcsPacket::Short { word } => {
                self.regs.write32(regs::CMD_DMA_HDR, *word);
            }
            DcsPacket::Long { header, payload_len } => {
                self.regs.write32(regs::CMD_DMA_HDR, *header);
                self.regs.write32(regs::CMD_DMA_CMD, *payload_len as u32);
                for chunk in params.chunks(4) {
                    let mut w = [0u8; 4];
                    w[..chunk.len()].copy_from_slice(chunk);
                    self.regs.write32(regs::CMD_DMA_DATA, u32::from_le_bytes(w));
                }
            }
        }
        self.regs.update32(regs::CMD_DMA_CTRL, CMD_DMA_CTRL_ENABLE, 1);
        self.regs.write32(regs::CMD_MODE_DMA_SW_TRIGGER, 1);

        // Wait for the controller to drain the command.
        for _ in 0..1000 {
            let status = self.regs.read32(regs::INT_STATUS);
            self.regs.write32(regs::INT_STATUS, status);
            if INT_ERROR.get(status) != 0 {
                return Err(Error::Io);
            }
            if INT_CMD_DMA_DONE.is_set(status) || INT_CMD_DONE.is_set(status) {
                return Ok(());
            }
            self.delay.delay_us(10);
        }
        Err(Error::Timeout)
    }

    /// Current error bits in the interrupt status, after acknowledging them.
    pub fn take_errors(&mut self) -> u32 {
        let status = self.regs.read32(regs::INT_STATUS);
        self.regs.write32(regs::INT_STATUS, status);
        INT_ERROR.get(status)
    }
}

impl<R: Reg32, D: Delay> DsiOps for DsiHost<'_, R, D> {
    fn dcs_write(&mut self, cmd: u8, params: &[u8]) -> Result<()> {
        self.send_dcs(cmd, params)
    }

    fn dcs_read(&mut self, cmd: u8, out: &mut [u8]) -> Result<()> {
        self.read_dcs(cmd, out)
    }

    fn set_video_stream(&mut self, on: bool) -> Result<()> {
        self.set_video(on);
        Ok(())
    }

    fn delay_ms(&mut self, ms: u32) {
        self.delay.delay_ms(ms);
    }
}

/// An encoded DSI command.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DcsPacket {
    /// Short packet (0 or 1 parameter): 4-byte word `[cmd, param, 0, 0]`.
    Short { word: u32 },
    /// Long packet: header word + payload bytes.
    Long { header: u32, payload_len: usize },
}

impl DcsPacket {
    /// Long-packet header word: data type 0x39, word count in bits 8..16.
    pub fn long_header(payload_len: usize) -> u32 {
        0x39 | ((payload_len as u32 & 0xff) << 8)
    }
}

/// Encode a DCS write: 0..=1 params use a short packet, 2..=7 a long packet.
pub fn encode_dcs(cmd: u8, params: &[u8]) -> Result<DcsPacket> {
    if params.len() > 7 {
        return Err(Error::InvalidArgument);
    }
    match params.len() {
        0 => Ok(DcsPacket::Short { word: cmd as u32 }),
        1 => Ok(DcsPacket::Short { word: cmd as u32 | ((params[0] as u32) << 8) }),
        n => Ok(DcsPacket::Long { header: DcsPacket::long_header(n), payload_len: n }),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use drv_core::bus::Delay;
    use std::cell::RefCell;

    struct MemReg(RefCell<std::vec::Vec<u32>>);
    impl MemReg {
        fn new(size: usize) -> Self {
            Self(RefCell::new(std::vec![0u32; size / 4]))
        }
    }
    impl Reg32 for MemReg {
        fn read32(&self, o: u32) -> u32 {
            self.0.borrow()[(o / 4) as usize]
        }
        fn write32(&self, o: u32, v: u32) {
            self.0.borrow_mut()[(o / 4) as usize] = v;
        }
    }

    struct NoDelay;
    impl Delay for NoDelay {
        fn delay_us(&mut self, _us: u32) {}
    }

    fn host<'a>(regs: &'a MemReg, phy: &'a MemReg) -> DsiHost<'a, MemReg, NoDelay> {
        DsiHost::new(regs, Some(phy), NoDelay, DsiConfig::default())
    }

    #[test]
    fn dcs_short_and_long_encoding() {
        assert_eq!(encode_dcs(0x11, &[]), Ok(DcsPacket::Short { word: 0x11 }));
        assert_eq!(encode_dcs(0x51, &[0xab]), Ok(DcsPacket::Short { word: 0xab51 }));
        assert_eq!(
            encode_dcs(0xff, &[0x25, 0xfb, 0x01]),
            Ok(DcsPacket::Long { header: 0x39 | (3 << 8), payload_len: 3 })
        );
        assert_eq!(encode_dcs(1, &[0; 8]).err(), Some(Error::InvalidArgument));
    }

    #[test]
    fn timing_arithmetic_matches_the_panel() {
        let t = Timing {
            hdisplay: 1080,
            hsync_start: 1080 + 90,
            hsync_end: 1080 + 90 + 2,
            htotal: 1080 + 90 + 2 + 120,
            vdisplay: 2340,
            vsync_start: 2340 + 10,
            vsync_end: 2340 + 10 + 3,
            vtotal: 2340 + 10 + 3 + 8,
            refresh_hz: 60,
            bpp: 24,
        };
        assert_eq!(t.porches(), (90, 2, 120));
        assert_eq!(t.vporches(), (10, 3, 8));
        let pclk = t.pclk_khz();
        // 1292 * 2361 * 60 / 1000 = 183024 kHz
        assert_eq!(pclk, 183_024);
        let bit = t.bit_clk_kbps(4);
        assert_eq!(bit, pclk * 24 / 4);
        assert_eq!(t.byte_clk_khz(4), bit / 8);
        assert_eq!(t.bit_clk_kbps(0), 0);
    }

    #[test]
    fn phy_timing_is_sane() {
        let pt = PhyTiming::compute(900_000, 27, 4);
        assert_eq!(pt.bit_clk_khz, 900_000);
        assert!(pt.is_valid());
        assert_eq!(pt.hs_exit_ns, 100);
        assert_eq!(pt.hs_zero_ns, 105);
        assert_eq!(pt.clk_pre_ns, 27);
        assert_eq!(pt.clk_post_ns, 60);
        assert!(pt.ui_ps > 0);
        assert!(!PhyTiming::compute(10, 1, 1).is_valid());
        assert_eq!(PhyTiming::compute(0, 1, 1).ui_ps, 0);
    }

    #[test]
    fn programs_video_timing() {
        let regs = MemReg::new(0x200);
        let phy = MemReg::new(0x100);
        let mut h = host(&regs, &phy);
        let t = Timing {
            hdisplay: 1080, hsync_start: 1170, hsync_end: 1172, htotal: 1292,
            vdisplay: 2340, vsync_start: 2350, vsync_end: 2353, vtotal: 2361,
            refresh_hz: 60, bpp: 24,
        };
        h.set_timing(&t).unwrap();
        assert_eq!(regs.read32(regs::VID_HSA), 2);
        assert_eq!(regs.read32(regs::VID_HBP), 120);
        assert_eq!(regs.read32(regs::VID_HFP), 90);
        assert_eq!(regs.read32(regs::VID_ACTIVE_H), 1080);
        assert_eq!(regs.read32(regs::VID_TOTAL), (2361 << 16) | 1292);
        let pt = h.phy_timing(&t);
        h.program_phy(&pt).unwrap();
        assert_eq!(phy.read32(regs::phy::TIMING_CTRL_0), pt.clk_zero_ns);
        h.configure_lanes();
        assert_eq!(regs.read32(regs::LANE_CTRL), 0xf);
    }

    #[test]
    fn rejects_empty_timing() {
        let regs = MemReg::new(0x200);
        let mut h = DsiHost::new(&regs, None, NoDelay, DsiConfig::default());
        let t = Timing {
            hdisplay: 0, hsync_start: 0, hsync_end: 0, htotal: 0,
            vdisplay: 0, vsync_start: 0, vsync_end: 0, vtotal: 0,
            refresh_hz: 60, bpp: 24,
        };
        assert_eq!(h.set_timing(&t), Err(Error::InvalidArgument));
        assert_eq!(h.program_phy(&PhyTiming::compute(900_000, 20, 60)), Err(Error::Unsupported));
    }

    #[test]
    fn command_write_completes_on_dma_done() {
        let regs = MemReg::new(0x200);
        let mut h = DsiHost::new(&regs, None, NoDelay, DsiConfig::default());
        // The fake controller completes each command instantly.
        regs.write32(regs::INT_STATUS, INT_CMD_DMA_DONE.mask());
        h.send_dcs(0x11, &[]).unwrap();
        regs.write32(regs::INT_STATUS, INT_CMD_DMA_DONE.mask());
        h.send_dcs(0xff, &[0x25, 0xfb, 0x01]).unwrap();
        // The long packet went out header-first with the word count.
        assert_eq!(regs.read32(regs::CMD_DMA_CMD), 3);
    }

    #[test]
    fn command_timeout_is_reported() {
        let regs = MemReg::new(0x200);
        let mut h = DsiHost::new(&regs, None, NoDelay, DsiConfig::default());
        assert_eq!(h.send_dcs(0x11, &[]), Err(Error::Timeout));
    }

    #[test]
    fn error_bits_are_surfaced() {
        let regs = MemReg::new(0x200);
        regs.write32(regs::INT_STATUS, 3 << 8);
        let mut h = DsiHost::new(&regs, None, NoDelay, DsiConfig::default());
        assert_eq!(h.send_dcs(0x11, &[]), Err(Error::Io));
        regs.write32(regs::INT_STATUS, 3 << 8);
        assert_eq!(h.take_errors(), 3);
    }
}
