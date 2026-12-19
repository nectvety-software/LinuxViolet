//! Novatek NT36672A TDDI touchscreen on QUP i2c1.
//!
//! Board facts (violet, from the mainline DT and the vendor tree):
//! * I2C bus: QUP SE1 at `0x884000`, 400 kHz.
//! * Register-map address `0x01` for all data transfers; `0x62` is the
//!   2-byte hardware-command window (`0x69` bootloader reset, `0xA5` idle).
//! * IRQ line: TLMM GPIO 89 (active low, pulled up).
//! * Reset line: TLMM GPIO 88.
//!
//! The transport, power sequencing, chip identification, bootloader
//! handshake and firmware-update protocol below are the vendor protocol as
//! documented in the device tree notes.  Touch report decoding is isolated in
//! [`ReportLayout`] because the exact per-point byte layout lives in the
//! vendor header (`nvt_touch_f7b/nt36xxx.h`), which is not part of this
//! workspace; the default layout is the one used by the mainline novatek
//! driver and is covered by unit tests with synthetic buffers.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::bus::{Delay, Gpio, I2c};
use drv_core::{Error, Result};
use drv_soc::board;

/// Protocol constants.
pub mod proto {
    /// Register-map address for data transfers (vendor `I2C_FW_Address`).
    pub const FW_ADDR: u8 = 0x01;
    /// Hardware command window (vendor `I2C_HW_Address`).
    pub const HW_ADDR: u8 = 0x62;

    /// Hardware commands.
    pub const HW_CMD_BOOTLOADER_RESET: u8 = 0x69;
    pub const HW_CMD_IDLE: u8 = 0xA5;

    /// Read the parameter block that starts with the chip id.
    pub const PARAM_CHIP_ID: u8 = 0x78;

    /// Firmware-update commands.
    pub const FW_CMD_WRITE: u8 = 0x00;
    pub const FW_PAGE_START: u8 = 0xFF;
    pub const FW_PAGE_END: u8 = 0xEE;

    /// Bootloader "ready" handshake byte.
    pub const BOOT_READY: u8 = 0x55;

    /// First byte of a valid touch event buffer.
    pub const EVENT_HEADER: u8 = 0x3F;

    /// Maximum simultaneous touches reported by the controller.
    pub const MAX_TOUCH: usize = 10;
    /// Bytes per touch point record.
    pub const POINT_SIZE: usize = 6;
    /// Size of the event buffer read on every interrupt.
    pub const EVENT_BUF: usize = MAX_TOUCH * POINT_SIZE;

    /// Firmware update transfer size.
    pub const FW_CHUNK: usize = 256;
}

/// Driver state.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum State {
    Off,
    /// Reset released, waiting for the firmware.
    Bootloader,
    /// Firmware running: reports are available.
    Running,
    Error,
}

/// One decoded touch point.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct TouchPoint {
    pub id: u8,
    pub x: u16,
    pub y: u16,
    pub pressure: u8,
}

/// A decoded touch report.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct TouchReport {
    points: [TouchPoint; proto::MAX_TOUCH],
    count: usize,
    /// Extra key/gesture byte reported alongside the points.
    pub keys: u8,
}

impl TouchReport {
    pub const fn empty() -> Self {
        Self { points: [TouchPoint { id: 0, x: 0, y: 0, pressure: 0 }; proto::MAX_TOUCH], count: 0, keys: 0 }
    }

    pub fn points(&self) -> &[TouchPoint] {
        &self.points[..self.count]
    }

    pub fn count(&self) -> usize {
        self.count
    }

    pub fn is_empty(&self) -> bool {
        self.count == 0
    }
}

/// Byte layout of one 6-byte touch point record.
///
/// The default follows the mainline novatek-nvt-ts driver: a status byte,
/// 12-bit X and Y split across nibble+byte pairs, and a pressure byte.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ReportLayout {
    pub status: usize,
    pub x_hi: usize,
    pub x_lo: usize,
    pub y_hi: usize,
    pub y_lo: usize,
    pub pressure: usize,
    /// Bit mask of the high nibble inside the *_hi bytes.
    pub coord_hi_mask: u8,
    /// Mask of the finger id in the status byte.
    pub id_mask: u8,
}

impl Default for ReportLayout {
    fn default() -> Self {
        Self {
            status: 0,
            x_hi: 1,
            x_lo: 2,
            y_hi: 3,
            y_lo: 4,
            pressure: 5,
            coord_hi_mask: 0x0f,
            id_mask: 0x0f,
        }
    }
}

/// Decode the event buffer into touch points.
///
/// A record whose status byte is zero ends the report, exactly like the
/// vendor driver's loop.
pub fn decode_report(buf: &[u8], layout: &ReportLayout) -> TouchReport {
    let mut report = TouchReport::empty();
    if buf.is_empty() {
        return report;
    }
    let records = buf.len() / proto::POINT_SIZE;
    for i in 0..records.min(proto::MAX_TOUCH) {
        let r = &buf[i * proto::POINT_SIZE..(i + 1) * proto::POINT_SIZE];
        let status = r[layout.status];
        if status == 0 {
            break;
        }
        let x = (((r[layout.x_hi] & layout.coord_hi_mask) as u16) << 8)
            | r[layout.x_lo] as u16;
        let y = (((r[layout.y_hi] & layout.coord_hi_mask) as u16) << 8)
            | r[layout.y_lo] as u16;
        report.points[report.count] = TouchPoint {
            id: status & layout.id_mask,
            x,
            y,
            pressure: r[layout.pressure],
        };
        report.count += 1;
    }
    report
}

/// Scale a raw coordinate to the panel resolution.
pub fn scale_coord(raw: u16, raw_max: u16, out_max: u32) -> u32 {
    if raw_max == 0 {
        return 0;
    }
    ((raw as u32) * out_max / raw_max as u32).min(out_max)
}

/// The touchscreen driver.
pub struct Nt36672a<'a, I: I2c, G: Gpio, D: Delay> {
    i2c: &'a mut I,
    gpio: &'a mut G,
    delay: D,
    state: State,
    layout: ReportLayout,
    max_x: u16,
    max_y: u16,
}

impl<'a, I: I2c, G: Gpio, D: Delay> Nt36672a<'a, I, G, D> {
    pub fn new(i2c: &'a mut I, gpio: &'a mut G, delay: D) -> Self {
        Self {
            i2c,
            gpio,
            delay,
            state: State::Off,
            layout: ReportLayout::default(),
            max_x: 1080,
            max_y: 2340,
        }
    }

    pub fn state(&self) -> State {
        self.state
    }

    pub fn set_layout(&mut self, layout: ReportLayout) {
        self.layout = layout;
    }

    /// Physical reset: the controller samples the line at power-on, so it is
    /// driven high, then low, then released high with the vendor delays.
    pub fn reset(&mut self) -> Result<()> {
        use drv_core::bus::Direction;
        self.gpio.set_direction(board::TOUCH_RESET_GPIO, Direction::Out)?;
        self.gpio.set(board::TOUCH_RESET_GPIO, true)?;
        self.delay.delay_ms(10);
        self.gpio.set(board::TOUCH_RESET_GPIO, false)?;
        self.delay.delay_ms(10);
        self.gpio.set(board::TOUCH_RESET_GPIO, true)?;
        self.delay.delay_ms(50);
        self.state = State::Bootloader;
        Ok(())
    }

    /// Read the 16-bit chip id from parameter block 0x78.
    ///
    /// The vendor driver performs this read through the *register-map*
    /// address, not the hardware window.
    pub fn chip_id(&mut self) -> Result<u16> {
        self.i2c.write(proto::FW_ADDR, &[proto::PARAM_CHIP_ID])?;
        let mut id = [0u8; 2];
        self.i2c.read(proto::FW_ADDR, &mut id)?;
        Ok(u16::from_le_bytes(id))
    }

    /// Send a hardware command through the 0x62 window.
    pub fn hw_command(&mut self, cmd: u8) -> Result<()> {
        self.i2c.write(proto::HW_ADDR, &[cmd, 0x00])
    }

    /// Ask the bootloader what it is doing; `Ok(true)` means ready.
    pub fn bootloader_ready(&mut self) -> Result<bool> {
        self.hw_command(proto::HW_CMD_BOOTLOADER_RESET)?;
        self.delay.delay_ms(20);
        let mut status = [0u8; 1];
        self.i2c.read(proto::FW_ADDR, &mut status)?;
        Ok(status[0] == proto::BOOT_READY)
    }

    /// Tell the controller to enter its idle state (display off, etc).
    pub fn idle(&mut self) -> Result<()> {
        self.hw_command(proto::HW_CMD_IDLE)
    }

    /// Start the firmware.
    pub fn start_firmware(&mut self) -> Result<()> {
        let mut status = [0u8; 1];
        self.i2c.read(proto::FW_ADDR, &mut status)?;
        self.state = State::Running;
        Ok(())
    }

    /// Read and decode one event buffer after an IRQ.
    pub fn read_report(&mut self) -> Result<TouchReport> {
        if self.state != State::Running {
            return Err(Error::NotReady);
        }
        let mut buf = [0u8; proto::EVENT_BUF];
        self.i2c.read(proto::FW_ADDR, &mut buf)?;
        Ok(decode_report(&buf, &self.layout))
    }

    /// Read a report and scale it to panel pixels.
    pub fn read_scaled(&mut self, out: &mut [TouchPoint]) -> Result<usize> {
        let report = self.read_report()?;
        let n = report.count().min(out.len());
        for (dst, p) in out.iter_mut().zip(report.points()) {
            *dst = TouchPoint {
                id: p.id,
                x: scale_coord(p.x, self.max_x, board::PANEL_WIDTH) as u16,
                y: scale_coord(p.y, self.max_y, board::PANEL_HEIGHT) as u16,
                pressure: p.pressure,
            };
        }
        Ok(n)
    }

    /// Whether an interrupt is pending on the IRQ line (active low).
    pub fn irq_pending(&mut self) -> Result<bool> {
        Ok(!self.gpio.get(board::TOUCH_IRQ_GPIO)?)
    }

    /// Update the firmware in the controller's flash.
    ///
    /// The vendor protocol writes pages: `0xFF page_start`, chunks of
    /// `0x00`+data, `0xEE page_end`.  The image must be a multiple of
    /// [`proto::FW_CHUNK`] except for the final partial chunk.
    pub fn update_firmware(&mut self, image: &[u8]) -> Result<()> {
        if image.is_empty() {
            return Err(Error::InvalidArgument);
        }
        self.hw_command(proto::HW_CMD_BOOTLOADER_RESET)?;
        self.delay.delay_ms(20);
        if !self.bootloader_ready()? {
            self.state = State::Error;
            return Err(Error::NotReady);
        }
        for (page, chunk) in image.chunks(proto::FW_CHUNK).enumerate() {
            let page_no = page as u8;
            self.i2c.write(proto::FW_ADDR, &[proto::FW_PAGE_START, page_no])?;
            for piece in chunk.chunks(32) {
                let mut frame = [0u8; 33];
                frame[0] = proto::FW_CMD_WRITE;
                frame[1..1 + piece.len()].copy_from_slice(piece);
                self.i2c.write(proto::FW_ADDR, &frame[..1 + piece.len()])?;
            }
            self.i2c.write(proto::FW_ADDR, &[proto::FW_PAGE_END])?;
            self.delay.delay_ms(1);
        }
        self.delay.delay_ms(20);
        self.reset()?;
        self.start_firmware()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use drv_core::bus::{Direction, GpioConfig};
    use std::vec::Vec;

    #[derive(Clone, Default)]
    struct FakeI2c {
        log: std::rc::Rc<std::cell::RefCell<Vec<(u8, Vec<u8>)>>>,
        chip_id: [u8; 2],
        boot_status: std::rc::Rc<std::cell::Cell<u8>>,
    }
    impl I2c for FakeI2c {
        fn write(&mut self, addr: u8, bytes: &[u8]) -> Result<()> {
            self.log.borrow_mut().push((addr, bytes.to_vec()));
            Ok(())
        }
        fn read(&mut self, addr: u8, out: &mut [u8]) -> Result<()> {
            self.log.borrow_mut().push((addr, std::vec![0xff; out.len()]));
            if out.len() == 2 {
                out.copy_from_slice(&self.chip_id);
            } else if out.len() == 1 {
                out[0] = self.boot_status.get();
            }
            Ok(())
        }
    }

    #[derive(Clone, Default)]
    struct FakeGpio {
        levels: std::rc::Rc<std::cell::RefCell<Vec<(u16, bool)>>>,
    }
    impl Gpio for FakeGpio {
        fn set_direction(&mut self, _pin: u16, _d: Direction) -> Result<()> {
            Ok(())
        }
        fn set(&mut self, pin: u16, high: bool) -> Result<()> {
            self.levels.borrow_mut().push((pin, high));
            Ok(())
        }
        fn get(&mut self, _pin: u16) -> Result<bool> {
            Ok(true)
        }
        fn configure(&mut self, _pin: u16, _cfg: GpioConfig) -> Result<()> {
            Ok(())
        }
    }

    #[derive(Default)]
    struct FakeDelay {
        ms: u32,
    }
    impl Delay for FakeDelay {
        fn delay_us(&mut self, _us: u32) {}
        fn delay_ms(&mut self, ms: u32) {
            self.ms += ms;
        }
    }

    fn record(status: u8, x: u16, y: u16, w: u8) -> [u8; 6] {
        [
            status,
            ((x >> 8) & 0x0f) as u8,
            (x & 0xff) as u8,
            ((y >> 8) & 0x0f) as u8,
            (y & 0xff) as u8,
            w,
        ]
    }

    #[test]
    fn decodes_points_until_status_zero() {
        let mut buf = [0u8; proto::EVENT_BUF];
        buf[..6].copy_from_slice(&record(1, 0x123, 0x456, 0x30));
        buf[6..12].copy_from_slice(&record(2, 100, 200, 0x10));
        // rest zero -> stops
        let r = decode_report(&buf, &ReportLayout::default());
        assert_eq!(r.count(), 2);
        assert_eq!(r.points()[0], TouchPoint { id: 1, x: 0x123, y: 0x456, pressure: 0x30 });
        assert_eq!(r.points()[1], TouchPoint { id: 2, x: 100, y: 200, pressure: 0x10 });
    }

    #[test]
    fn empty_buffer_and_short_records() {
        let r = decode_report(&[], &ReportLayout::default());
        assert!(r.is_empty());
        let r = decode_report(&[1, 2, 3], &ReportLayout::default());
        assert!(r.is_empty());
    }

    #[test]
    fn scales_to_panel() {
        assert_eq!(scale_coord(0, 1023, 1080), 0);
        assert_eq!(scale_coord(1023, 1023, 1080), 1080);
        assert_eq!(scale_coord(512, 1023, 1080), 540);
        assert_eq!(scale_coord(10, 0, 1080), 0);
        // never exceeds the panel even for out-of-range input
        assert_eq!(scale_coord(5000, 1023, 1080), 1080);
    }

    #[test]
    fn reset_and_chip_id() {
        let mut i2c = FakeI2c { chip_id: [0x72, 0x67], ..Default::default() };
        let log = i2c.log.clone();
        let mut gpio = FakeGpio::default();
        let levels = gpio.levels.clone();
        let mut ts = Nt36672a::new(&mut i2c, &mut gpio, FakeDelay::default());
        assert_eq!(ts.state(), State::Off);
        ts.reset().unwrap();
        assert_eq!(ts.state(), State::Bootloader);
        assert_eq!(*levels.borrow(), [(88, true), (88, false), (88, true)]);
        assert_eq!(ts.chip_id(), Ok(0x6772));
        // the parameter read goes through the register-map address
        assert_eq!(log.borrow()[0], (0x01, std::vec![0x78]));
    }

    #[test]
    fn bootloader_handshake() {
        let mut i2c = FakeI2c::default();
        i2c.boot_status.set(proto::BOOT_READY);
        let log = i2c.log.clone();
        let boot = i2c.boot_status.clone();
        let mut gpio = FakeGpio::default();
        let mut ts = Nt36672a::new(&mut i2c, &mut gpio, FakeDelay::default());
        ts.reset().unwrap();
        assert_eq!(ts.bootloader_ready(), Ok(true));
        // hardware commands go through the 0x62 window
        assert!(log.borrow().iter().any(|(a, b)| *a == 0x62 && b[0] == proto::HW_CMD_BOOTLOADER_RESET));
        boot.set(0);
        assert_eq!(ts.bootloader_ready(), Ok(false));
    }

    #[test]
    fn reports_require_running_firmware() {
        let mut i2c = FakeI2c::default();
        let mut gpio = FakeGpio::default();
        let mut ts = Nt36672a::new(&mut i2c, &mut gpio, FakeDelay::default());
        assert_eq!(ts.read_report().err(), Some(Error::NotReady));
        ts.start_firmware().unwrap();
        assert_eq!(ts.state(), State::Running);
        assert!(ts.read_report().is_ok());
        assert_eq!(ts.irq_pending(), Ok(false)); // gpio reads high = no irq
    }

    #[test]
    fn firmware_update_walks_pages() {
        let mut i2c = FakeI2c::default();
        i2c.boot_status.set(proto::BOOT_READY);
        let log = i2c.log.clone();
        let mut gpio = FakeGpio::default();
        let mut ts = Nt36672a::new(&mut i2c, &mut gpio, FakeDelay::default());
        let image = [0xa5u8; proto::FW_CHUNK + 10];
        ts.update_firmware(&image).unwrap();
        assert_eq!(ts.state(), State::Running);
        let writes: Vec<_> = log
            .borrow()
            .iter()
            .filter(|(a, b)| *a == 0x01 && b.len() > 1)
            .cloned()
            .collect();
        // two page starts, one page end per page
        assert_eq!(writes.iter().filter(|(_, b)| b[0] == proto::FW_PAGE_START).count(), 2);
        assert_eq!(
            log.borrow().iter().filter(|(a, b)| *a == 0x01 && b[0] == proto::FW_PAGE_END).count(),
            2
        );
        assert_eq!(ts.update_firmware(&[]).err(), Some(Error::InvalidArgument));
    }
}
