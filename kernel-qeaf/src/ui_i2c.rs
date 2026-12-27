//! Bare-metal Qualcomm QUPv3 GENI I2C FIFO driver for SE1 (`0x884000`) on
//! Xiaomi Redmi Note 7 Pro (violet, SM6150) + multi-touch polling into
//! `vfs.inputs[0]`. Pure Rust, `no_std`, no Linux/Android kernel.
//!
//! Ground truth: `drivers/i2c/busses/i2c-qcom-geni.c`,
//! `drivers/platform/msm/qcom-geni-se.c`, `include/linux/qcom-geni-se.h`,
//! `drivers/clk/qcom/gcc-sm6150.c`, `sm6150-pinctrl.dtsi`, and
//! `drivers/input/touchscreen/{nvt_touch_f7b,focaltech_touch}`.

#![cfg(target_os = "none")]

use qeaf_kernel::arch;
use qeaf_kernel::ui_touch::{
    decode_focaltech, decode_novatek, ContactSet, TouchEmitter,
};
use qeaf_kernel::vfs::{InputEvent, Vfs};

pub const I2C_BASE: usize = 0x0088_4000;
const GCC_BASE: usize = 0x0010_0000;
const TLMM_BASE: usize = 0x0350_0000;

// Common SE registers (qcom-geni-se.h)
const GENI_FORCE_DEFAULT_REG: usize = 0x20;
const GENI_OUTPUT_CTRL: usize = 0x24;
const GENI_CGC_CTRL: usize = 0x28;
const GENI_SER_M_CLK_CFG: usize = 0x48;
const SE_GENI_STATUS: usize = 0x40;
const GENI_IF_FIFO_DISABLE_RO: usize = 0x64;
const GENI_FW_REVISION_RO: usize = 0x68;
const SE_GENI_CLK_SEL: usize = 0x7c;
const SE_GENI_BYTE_GRAN: usize = 0x254;
const SE_GENI_DMA_MODE_EN: usize = 0x258;
const SE_GENI_TX_PACKING_CFG0: usize = 0x260;
const SE_GENI_TX_PACKING_CFG1: usize = 0x264;
const SE_GENI_RX_PACKING_CFG0: usize = 0x284;
const SE_GENI_RX_PACKING_CFG1: usize = 0x288;
const SE_I2C_TX_TRANS_LEN: usize = 0x26c;
const SE_I2C_RX_TRANS_LEN: usize = 0x270;
const SE_I2C_SCL_COUNTERS: usize = 0x278;
const SE_GENI_M_CMD0: usize = 0x600;
const SE_GENI_M_CMD_CTRL_REG: usize = 0x604;
const SE_GENI_M_IRQ_STATUS: usize = 0x610;
const SE_GENI_M_IRQ_EN: usize = 0x614;
const SE_GENI_M_IRQ_CLEAR: usize = 0x618;
const SE_GENI_S_IRQ_STATUS: usize = 0x640;
const SE_GENI_S_IRQ_EN: usize = 0x644;
const SE_GENI_S_IRQ_CLEAR: usize = 0x648;
const SE_GENI_TX_FIFOn: usize = 0x700;
const SE_GENI_RX_FIFOn: usize = 0x780;
const SE_GENI_TX_FIFO_STATUS: usize = 0x800;
const SE_GENI_RX_FIFO_STATUS: usize = 0x804;
const SE_GENI_TX_WATERMARK_REG: usize = 0x80c;
const SE_GENI_RX_WATERMARK_REG: usize = 0x810;
const SE_GENI_RX_RFR_WATERMARK_REG: usize = 0x814;
const SE_GSI_EVENT_EN: usize = 0xe18;
const SE_IRQ_EN: usize = 0xe1c;
const SE_HW_PARAM_0: usize = 0xe24;
const SE_DMA_GENERAL_CFG: usize = 0xe30;
const SE_DMA_TX_IRQ_CLR: usize = 0xc44;
const SE_DMA_RX_IRQ_CLR: usize = 0xd44;

const M_CMD_DONE_EN: u32 = 1 << 0;
const M_CMD_OVERRUN_EN: u32 = 1 << 1;
const M_ILLEGAL_CMD_EN: u32 = 1 << 2;
const M_CMD_FAILURE_EN: u32 = 1 << 3;
const M_CMD_CANCEL_EN: u32 = 1 << 4;
const M_CMD_ABORT_EN: u32 = 1 << 5;
const M_GP_IRQ_1_EN: u32 = 1 << 10; // NACK
const M_GP_IRQ_3_EN: u32 = 1 << 12; // bus proto
const M_GP_IRQ_4_EN: u32 = 1 << 13; // arb lost

const ERR_MASK: u32 = M_CMD_OVERRUN_EN
    | M_ILLEGAL_CMD_EN
    | M_CMD_FAILURE_EN
    | M_CMD_CANCEL_EN
    | M_CMD_ABORT_EN
    | M_GP_IRQ_1_EN
    | M_GP_IRQ_3_EN
    | M_GP_IRQ_4_EN
    | (1 << 24) // RX FIFO RD ERR
    | (1 << 25) // RX FIFO WR ERR
    | (1 << 28) // TX FIFO RD ERR
    | (1 << 29); // TX FIFO WR ERR

pub const ERR_NACK_BIT: u32 = 0x400; // bit 10 in packed m_stat error return
const TX_FIFO_WC_MSK: u32 = 0x0fff_ffff;
const RX_FIFO_WC_MSK: u32 = 0x01ff_ffff;

const I2C_WRITE_OP: u32 = 1;
const I2C_READ_OP: u32 = 2;
const STOP_STRETCH: u32 = 1 << 2;
const SLV_ADDR_SHFT: u32 = 9;

#[inline(always)]
unsafe fn sr(base: usize, off: usize) -> u32 { arch::r32(base + off) }
#[inline(always)]
unsafe fn sw(base: usize, off: usize, v: u32) { arch::w32(base + off, v) }

fn tlmm_ctl(gpio: usize) -> usize { TLMM_BASE + gpio * 0x1000 }
fn tlmm_io(gpio: usize) -> usize { TLMM_BASE + gpio * 0x1000 + 4 }

/// Configure GPIO4/5 as `qup01` (I2C SDA/SCL) and pulse touch reset GPIO88.
pub fn touch_pinctrl_and_reset() {
    unsafe {
        // GPIO4 / GPIO5: function qup01 (mux=1 -> bits[5:2]=0b0001 -> 0x04),
        // bias-disable (bits[1:0]=0), drive-strength 2 mA (bits[8:6]=0).
        for gpio in [4usize, 5usize] {
            let addr = tlmm_ctl(gpio);
            let cur = arch::r32(addr);
            let v = (cur & !0x3ff) | 0x04;
            arch::w32(addr, v);
        }
        // GPIO88 touch reset: GPIO function 0, push-pull output driven low.
        let rctl = tlmm_ctl(88);
        let cur = arch::r32(rctl);
        arch::w32(rctl, cur & !0x3f);
        arch::w32(tlmm_io(88), arch::r32(tlmm_io(88)) & !0x2);
        arch::w32(tlmm_io(88), arch::r32(tlmm_io(88)) | 0x200);
        arch::dsb_sy();
    }
    arch::delay_ms(15);
    unsafe { arch::w32(tlmm_io(88), arch::r32(tlmm_io(88)) | 0x2); }
    arch::delay_ms(40);
}

pub struct GeniI2c {
    pub base: usize,
    pub tx_depth: u32,
    pub tx_wm: u32,
    pub freq_khz: u32,
    pub fw_rev: u32,
}

impl GeniI2c {
    pub fn init(freq_khz: u32) -> Self {
        // Enable GCC QUPv3 wrap0 clocks: m_ahb BIT6, s_ahb BIT7, core BIT8,
        // core_2x BIT9, s1_clk BIT11 in enable reg 0x5200c.
        unsafe {
            let en = arch::r32(GCC_BASE + 0x5200c);
            arch::w32(GCC_BASE + 0x5200c, en | 0xbc0);
            arch::dsb_sy();

            // RCG for s1_clk_src at 0x17278: ensure bi_tcxo src_sel=0.
            let cfg_addr = GCC_BASE + 0x17278 + 0x10;
            let cfg = arch::r32(cfg_addr);
            if cfg & 7 != 0 {
                arch::w32(cfg_addr, cfg & !7);
                arch::dsb_sy();
                arch::w32(GCC_BASE + 0x17278, 1);
                for _ in 0..2000 {
                    if arch::r32(GCC_BASE + 0x17278) & 1 == 0 { break; }
                    arch::delay_us(1);
                }
            }
        }

        touch_pinctrl_and_reset();
        let mut bus = Self { base: I2C_BASE, tx_depth: 16, tx_wm: 15, freq_khz, fw_rev: 0 };
        unsafe { bus.fw_rev = sr(bus.base, GENI_FW_REVISION_RO); }
        bus.hw_init();
        bus.set_clock(freq_khz);
        bus
    }

    pub fn hw_init(&mut self) {
        unsafe {
            let hw0 = sr(self.base, SE_HW_PARAM_0);
            let d = (hw0 >> 16) & 0x3f;
            if d > 0 { self.tx_depth = d; }
            self.tx_wm = self.tx_depth.saturating_sub(1).max(1);

            // se_io_init
            let cgc = sr(self.base, GENI_CGC_CTRL) | 0x7f;
            let dma_cfg = sr(self.base, SE_DMA_GENERAL_CFG) | 0x0f;
            sw(self.base, GENI_CGC_CTRL, cgc);
            sw(self.base, SE_DMA_GENERAL_CFG, dma_cfg);
            sw(self.base, GENI_OUTPUT_CTRL, 0x7f);
            sw(self.base, GENI_FORCE_DEFAULT_REG, 1);

            // se_io_set_mode (FIFO, not DMA)
            let mut se_irq = sr(self.base, SE_IRQ_EN) | 0x0f;
            let dma_mode = sr(self.base, SE_GENI_DMA_MODE_EN) & !1;
            sw(self.base, SE_IRQ_EN, se_irq);
            sw(self.base, SE_GENI_DMA_MODE_EN, dma_mode);
            sw(self.base, SE_GSI_EVENT_EN, 0);

            // RX watermarks
            sw(self.base, SE_GENI_RX_WATERMARK_REG, self.tx_wm);
            sw(self.base, SE_GENI_RX_RFR_WATERMARK_REG, self.tx_depth);

            self.select_fifo_mode();

            // se_config_packing(8, 4, true) -> (0x7f8fe, 0xffefe)
            let (c0, c1) = qeaf_kernel::ui_touch::packing_config(8, 4, true);
            sw(self.base, SE_GENI_TX_PACKING_CFG0, c0);
            sw(self.base, SE_GENI_TX_PACKING_CFG1, c1);
            sw(self.base, SE_GENI_RX_PACKING_CFG0, c0);
            sw(self.base, SE_GENI_RX_PACKING_CFG1, c1);
            sw(self.base, SE_GENI_BYTE_GRAN, 0);

            // Drain stale FIFO words before first command.
            self.drain_rx();
            se_irq = 0xffffffff;
            sw(self.base, SE_IRQ_EN, se_irq);
            arch::dsb_sy();
        }
    }

    pub fn set_clock(&mut self, freq_khz: u32) {
        unsafe {
            sw(self.base, SE_GENI_CLK_SEL, 0);
            if freq_khz >= 400 {
                // vendor table: {400k, div=2, t_high=5, t_low=12, t_cycle=24}
                sw(self.base, GENI_SER_M_CLK_CFG, (2 << 4) | 1);
                sw(self.base, SE_I2C_SCL_COUNTERS, (5 << 20) | (12 << 10) | 24);
            } else {
                // vendor table: {100k, div=7, t_high=10, t_low=11, t_cycle=26}
                sw(self.base, GENI_SER_M_CLK_CFG, (7 << 4) | 1);
                sw(self.base, SE_I2C_SCL_COUNTERS, (10 << 20) | (11 << 10) | 26);
            }
            self.freq_khz = freq_khz;
            arch::dsb_sy();
        }
    }

    pub fn info_line(&self) -> (u32, u32, u32) {
        unsafe {
            (
                self.fw_rev,
                (sr(self.base, SE_GENI_STATUS) << 16) | (self.tx_depth & 0xff),
                sr(self.base, GENI_IF_FIFO_DISABLE_RO),
            )
        }
    }

    pub fn select_fifo_mode(&mut self) {
        unsafe {
            sw(self.base, SE_GSI_EVENT_EN, 0);
            sw(self.base, SE_GENI_M_IRQ_CLEAR, 0xffff_ffff);
            sw(self.base, SE_GENI_S_IRQ_CLEAR, 0xffff_ffff);
            sw(self.base, SE_DMA_TX_IRQ_CLR, 0xffff_ffff);
            sw(self.base, SE_DMA_RX_IRQ_CLR, 0xffff_ffff);
            sw(self.base, SE_IRQ_EN, 0xffff_ffff);
            // Unmask all master IRQ status bits so NACK/error bits show in M_IRQ_STATUS.
            // External IRQ delivery is irrelevant (DAIF masks IRQ/FIQ at CPU).
            sw(self.base, SE_GENI_M_IRQ_EN, 0xffff_ffff);
            sw(self.base, SE_GENI_S_IRQ_EN, 0xffff_ffff);
            sw(self.base, SE_GENI_DMA_MODE_EN, sr(self.base, SE_GENI_DMA_MODE_EN) & !1);
            arch::dsb_sy();
        }
    }

    fn drain_rx(&mut self) {
        unsafe {
            for _ in 0..256 {
                let wc = sr(self.base, SE_GENI_RX_FIFO_STATUS) & RX_FIFO_WC_MSK;
                if wc == 0 { break; }
                let _ = sr(self.base, SE_GENI_RX_FIFOn);
            }
        }
    }

    fn cancel_and_cleanup(&mut self) {
        unsafe {
            sw(self.base, SE_GENI_TX_WATERMARK_REG, 0);
            sw(self.base, SE_GENI_M_CMD_CTRL_REG, 1 << 2); // M_GENI_CMD_CANCEL
            arch::delay_ms(2);
            let st = sr(self.base, SE_GENI_STATUS);
            if st & 1 != 0 {
                sw(self.base, SE_GENI_M_CMD_CTRL_REG, 1 << 1); // M_GENI_CMD_ABORT
                arch::delay_ms(2);
            }
            sw(self.base, SE_GENI_M_IRQ_CLEAR, 0xffff_ffff);
            self.drain_rx();
            arch::dsb_sy();
        }
    }

    /// Single I2C message transfer in FIFO mode (polled, CPU never blocks on IRQ).
    pub fn xfer(&mut self, addr7: u8, is_read: bool, wr: &[u8], rd: &mut [u8], stretch: bool) -> Result<(), u32> {
        self.select_fifo_mode();
        let m_param = (((addr7 as u32) & 0x7f) << SLV_ADDR_SHFT) | if stretch { STOP_STRETCH } else { 0 };
        let freq = arch::arch_counter_freq().max(1);
        let timeout_ms: u64 = 30;
        let start = arch::arch_counter();

        if is_read {
            if rd.is_empty() { return Ok(()); }
            unsafe {
                sw(self.base, SE_I2C_RX_TRANS_LEN, rd.len() as u32);
                sw(self.base, SE_GENI_M_IRQ_CLEAR, 0xffff_ffff);
                sw(self.base, SE_GENI_M_CMD0, (I2C_READ_OP << 27) | (m_param & 0x07ff_ffff));
                arch::dsb_sy();
            }
            let mut got = 0usize;
            let mut done = false;
            let mut done_at: u64 = 0;
            loop {
                unsafe {
                    let m_stat = sr(self.base, SE_GENI_M_IRQ_STATUS);
                    if m_stat & ERR_MASK != 0 {
                        sw(self.base, SE_GENI_M_IRQ_CLEAR, m_stat);
                        self.cancel_and_cleanup();
                        return Err(0x8000_0000 | m_stat);
                    }
                    if m_stat & M_CMD_DONE_EN != 0 {
                        done = true;
                        sw(self.base, SE_GENI_M_IRQ_CLEAR, M_CMD_DONE_EN);
                    } else if m_stat != 0 {
                        sw(self.base, SE_GENI_M_IRQ_CLEAR, m_stat & !M_CMD_DONE_EN);
                    }

                    let wc = sr(self.base, SE_GENI_RX_FIFO_STATUS) & RX_FIFO_WC_MSK;
                    for _ in 0..wc.min(64) {
                        let word = sr(self.base, SE_GENI_RX_FIFOn);
                        for p in 0..4 {
                            if got < rd.len() {
                                rd[got] = ((word >> (p * 8)) & 0xff) as u8;
                                got += 1;
                            }
                        }
                    }

                    if done && got >= rd.len() {
                        self.drain_rx();
                        return Ok(());
                    }
                    // If DONE arrived without enough bytes, allow a short grace window for tail bytes.
                    if done {
                        if done_at == 0 { done_at = arch::arch_counter(); }
                        if arch::arch_counter().wrapping_sub(done_at) > (freq / 500) {
                            self.cancel_and_cleanup();
                            return Err(0x9100_0000 | (got as u32 & 0xffff));
                        }
                    }
                    if arch::arch_counter().wrapping_sub(start) > (freq * timeout_ms / 1000) {
                        self.cancel_and_cleanup();
                        return Err(0x9000_0000);
                    }
                }
            }
        } else {
            if wr.is_empty() { return Ok(()); }
            unsafe {
                sw(self.base, SE_I2C_TX_TRANS_LEN, wr.len() as u32);
                sw(self.base, SE_GENI_M_IRQ_CLEAR, 0xffff_ffff);
                sw(self.base, SE_GENI_M_CMD0, (I2C_WRITE_OP << 27) | (m_param & 0x07ff_ffff));
                sw(self.base, SE_GENI_TX_WATERMARK_REG, 1);
                arch::dsb_sy();
            }
            let mut pushed = 0usize;
            let mut done = false;
            loop {
                unsafe {
                    let m_stat = sr(self.base, SE_GENI_M_IRQ_STATUS);
                    if m_stat & ERR_MASK != 0 {
                        sw(self.base, SE_GENI_M_IRQ_CLEAR, m_stat);
                        self.cancel_and_cleanup();
                        return Err(0x8000_0000 | m_stat);
                    }
                    if m_stat & M_CMD_DONE_EN != 0 {
                        done = true;
                        sw(self.base, SE_GENI_M_IRQ_CLEAR, M_CMD_DONE_EN);
                    } else if m_stat != 0 {
                        sw(self.base, SE_GENI_M_IRQ_CLEAR, m_stat & !M_CMD_DONE_EN);
                    }

                    let wc = sr(self.base, SE_GENI_TX_FIFO_STATUS) & TX_FIFO_WC_MSK;
                    let free = self.tx_depth.saturating_sub(wc) as usize;
                    if pushed < wr.len() && free > 0 {
                        let n = free.min((wr.len() - pushed + 3) / 4).min(8);
                        for _ in 0..n {
                            if pushed >= wr.len() { break; }
                            let mut w = 0u32;
                            for p in 0..4 {
                                if pushed < wr.len() {
                                    w |= (wr[pushed] as u32) << (p * 8);
                                    pushed += 1;
                                }
                            }
                            sw(self.base, SE_GENI_TX_FIFOn, w);
                        }
                        if pushed >= wr.len() {
                            sw(self.base, SE_GENI_TX_WATERMARK_REG, 0);
                        }
                    } else if pushed >= wr.len() {
                        sw(self.base, SE_GENI_TX_WATERMARK_REG, 0);
                    }

                    if done && pushed >= wr.len() {
                        self.drain_rx();
                        return Ok(());
                    }
                    if arch::arch_counter().wrapping_sub(start) > (freq * timeout_ms / 1000) {
                        self.cancel_and_cleanup();
                        return Err(0x9000_0000);
                    }
                }
            }
        }
    }

    pub fn write(&mut self, addr7: u8, data: &[u8], stretch: bool) -> Result<(), u32> {
        self.xfer(addr7, false, data, &mut [], stretch)
    }

    pub fn write_then_read(&mut self, addr7: u8, wr: &[u8], rd: &mut [u8]) -> Result<(), u32> {
        self.write(addr7, wr, true)?;
        self.read(addr7, rd, false)
    }

    pub fn read(&mut self, addr7: u8, rd: &mut [u8], stretch: bool) -> Result<(), u32> {
        self.xfer(addr7, true, &[], rd, stretch)
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum TouchKind { Unknown, Novatek, Focaltech }

pub struct TouchManager {
    pub i2c: GeniI2c,
    pub kind: TouchKind,
    pub emitter: TouchEmitter,
    pub probe_diag: u32,     // packed ACK status: 0=ACK, or low byte of error per addr
    pub last_err: u32,
    pub frames_ok: u32,
    pub bad_frames: u32,
    pub next_probe_ms: u64,
    pub last_poll_ms: u64,
    pub start_ms: u64,
    pub initialised_freq_fallback: bool,
}

impl TouchManager {
    pub fn new(start_ms: u64) -> Self {
        let i2c = GeniI2c::init(400);
        Self {
            i2c,
            kind: TouchKind::Unknown,
            emitter: TouchEmitter::new(),
            probe_diag: 0,
            last_err: 0,
            frames_ok: 0,
            bad_frames: 0,
            next_probe_ms: 0,
            last_poll_ms: 0,
            start_ms,
            initialised_freq_fallback: false,
        }
    }

    pub fn reinit_pins(&mut self) {
        touch_pinctrl_and_reset();
    }

    fn probe_once(&mut self) {
        // Probe raw 4 candidate addresses first for ground-truth diagnostics:
        // 0x01 Novatek FW (write [0x00]), 0x38 Focaltech (write [0x01]),
        // 0x48 Himax (write [0x00] read 1), 0x62 Novatek HW/ISP (write [0x00]).
        let mut diag = 0u32;
        for (i, addr) in [0x01u8, 0x38, 0x48, 0x62].iter().enumerate() {
            let b = if *addr == 0x38 { 0x01u8 } else { 0x00u8 };
            let res = self.i2c.write(*addr, &[b], false);
            let code: u32 = match res {
                Ok(()) => 0,
                Err(e) => {
                    if e & ERR_NACK_BIT != 0 { 1 } else if e & 0x9000_0000 != 0 { 2 } else { 3 }
                }
            };
            diag |= code << (i * 4);
        }
        self.probe_diag = diag;

        // Prefer Novatek 0x01 (verified DT touch protocol).
        if diag & 0xf == 0 {
            self.kind = TouchKind::Novatek;
            self.bad_frames = 0;
            return;
        }
        if (diag >> 4) & 0xf == 0 {
            self.kind = TouchKind::Focaltech;
            self.bad_frames = 0;
            return;
        }
        self.kind = TouchKind::Unknown;
    }

    pub fn poll(&mut self, now_ns: u64, vfs: &mut Vfs) {
        let now_ms = now_ns / 1_000_000;
        if now_ms.saturating_sub(self.last_poll_ms) < 8 {
            return;
        }
        self.last_poll_ms = now_ms;
        let sec = (now_ns / 1_000_000_000) as i64;
        let usec = ((now_ns % 1_000_000_000) / 1_000) as i64;

        if self.kind == TouchKind::Unknown {
            if now_ms < self.next_probe_ms { return; }
            self.next_probe_ms = now_ms.saturating_add(400);
            self.probe_once();
            if self.kind == TouchKind::Unknown && !self.initialised_freq_fallback && now_ms - self.start_ms > 1500 {
                // Retry at 100 kHz if 400 kHz found nobody (long wires/cap loading).
                self.i2c.set_clock(100);
                self.initialised_freq_fallback = true;
                self.next_probe_ms = now_ms.saturating_add(300);
            }
            return;
        }

        let mut contacts: ContactSet = [None; 10];
        match self.kind {
            TouchKind::Novatek => {
                let mut raw = [0u8; 65];
                match self.i2c.write_then_read(0x01, &[0x00], &mut raw) {
                    Ok(()) => {
                        if raw.iter().all(|&b| b == 0xff) {
                            self.bad_frames = self.bad_frames.saturating_add(1);
                        } else {
                            contacts = decode_novatek(&raw, 1080, 2340);
                            self.frames_ok = self.frames_ok.saturating_add(1);
                            self.bad_frames = 0;
                        }
                    }
                    Err(e) => {
                        self.last_err = e;
                        self.bad_frames = self.bad_frames.saturating_add(1);
                    }
                }
            }
            TouchKind::Focaltech => {
                let mut buf63 = [0xffu8; 63];
                buf63[0] = 0x01;
                let mut tail = [0u8; 62];
                match self.i2c.write_then_read(0x38, &[0x01], &mut tail) {
                    Ok(()) => {
                        buf63[1..63].copy_from_slice(&tail);
                        contacts = decode_focaltech(&buf63, 1080, 2340);
                        self.frames_ok = self.frames_ok.saturating_add(1);
                        self.bad_frames = 0;
                    }
                    Err(e) => {
                        self.last_err = e;
                        self.bad_frames = self.bad_frames.saturating_add(1);
                    }
                }
            }
            TouchKind::Unknown => {}
        }

        if self.bad_frames >= 25 {
            // Drop stuck touches and re-probe on next cycle.
            let em = &mut self.emitter;
            let dev = &mut vfs.inputs[0];
            em.reset(&mut |t, c, v| dev.push_ts(InputEvent::new(t, c, v), sec, usec));
            self.kind = TouchKind::Unknown;
            self.bad_frames = 0;
            self.next_probe_ms = now_ms.saturating_add(300);
            return;
        }

        let em = &mut self.emitter;
        let dev = &mut vfs.inputs[0];
        em.emit(&contacts, &mut |t, c, v| dev.push_ts(InputEvent::new(t, c, v), sec, usec));
    }
}
