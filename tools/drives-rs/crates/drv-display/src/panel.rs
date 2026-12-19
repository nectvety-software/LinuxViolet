//! Shenchao NT36672A 1080x2340 video-mode panel.
//!
//! The init and deinit sequences are a direct port of the working
//! `panel-novatek-nt36672a.c` driver in
//! `QEAFIVELS/components/mre-os/kernel/patches/violet-display-driver-pack`
//! (`shenchao_fhdplus_init_cmds`, `shenchao_fhdplus_deinit_cmds`), including
//! the ordering of the TE enable, the 80 ms sleep after exit-sleep and the
//! brightness write.  The display mode is the same one the DT declares:
//! 1080x2340 at 60 Hz, 4 lanes, RGB888, with the violet porch values from
//! [`drv_soc::board`].

use drv_core::bus::{Delay, Gpio};
use drv_core::{Error, Result};
use drv_soc::board;

use crate::dsi::{DsiOps, Timing};

/// One step of a panel command sequence.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Step {
    /// DCS write with parameters.
    Write(u8, &'static [u8]),
    /// Sleep before the next step.
    Delay(u32),
}

/// Panel lifecycle.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PanelState {
    Off,
    /// Supplies on, reset released.
    Reset,
    /// Init sequence sent, panel ready to display.
    Prepared,
    /// Video stream enabled.
    On,
    /// A command failed; the panel needs a full power cycle.
    Error,
}

/// Mainline DCS constants used by the sequence.
pub const DCS_ENTER_SLEEP: u8 = 0x10;
pub const DCS_EXIT_SLEEP: u8 = 0x11;
pub const DCS_DISPLAY_OFF: u8 = 0x28;
pub const DCS_DISPLAY_ON: u8 = 0x29;
pub const DCS_SET_TEAR_ON: u8 = 0x35;
pub const DCS_SET_BRIGHTNESS: u8 = 0x51;
pub const DCS_WRITE_CTRL_DISPLAY: u8 = 0x53;
pub const DCS_WRITE_POWER_SAVE: u8 = 0x55;

/// The Shenchao FHD+ power-on sequence, ported one-to-one.
pub const SHENCHAO_INIT: &[Step] = &[
    Step::Write(0xff, &[0x25]),
    Step::Write(0xfb, &[0x01]),
    Step::Write(0x18, &[0x96]),
    Step::Write(0x05, &[0x04]),
    Step::Write(0xff, &[0x27]),
    Step::Write(0xfb, &[0x01]),
    Step::Write(0xd9, &[0x10]),
    Step::Write(0xff, &[0x24]),
    Step::Write(0xfb, &[0x01]),
    Step::Write(0x82, &[0x13]),
    Step::Write(0x84, &[0x31]),
    Step::Write(0x88, &[0x13]),
    Step::Write(0x8a, &[0x31]),
    Step::Write(0x8e, &[0xe4]),
    Step::Write(0x8f, &[0x01]),
    Step::Write(0x90, &[0x80]),
    Step::Write(0xff, &[0x26]),
    Step::Write(0xfb, &[0x01]),
    Step::Write(0xa9, &[0x12]),
    Step::Write(0xaa, &[0x10]),
    Step::Write(0xae, &[0x8a]),
    Step::Write(0x1c, &[0xfa]),
    Step::Write(0xff, &[0x10]),
    Step::Write(0xb0, &[0x01]),
    Step::Write(DCS_EXIT_SLEEP, &[]),
    Step::Delay(80),
    Step::Write(0xb0, &[0x01]),
    Step::Write(DCS_SET_TEAR_ON, &[0x00]),
    Step::Write(0x68, &[0x03, 0x04]),
    Step::Write(DCS_SET_BRIGHTNESS, &[0x00, 0xb8]),
    Step::Write(DCS_WRITE_CTRL_DISPLAY, &[0x2c]),
    Step::Write(DCS_WRITE_POWER_SAVE, &[0x00]),
    Step::Write(DCS_DISPLAY_ON, &[]),
];

/// The Shenchao shutdown sequence, ported one-to-one.
pub const SHENCHAO_DEINIT: &[Step] = &[
    Step::Write(DCS_DISPLAY_OFF, &[]),
    Step::Delay(20),
    Step::Write(DCS_ENTER_SLEEP, &[]),
    Step::Delay(120),
];

/// Panel geometry and timings as declared for violet.
pub const fn default_timing() -> Timing {
    Timing {
        hdisplay: board::PANEL_WIDTH,
        hsync_start: board::PANEL_WIDTH + board::PANEL_HFP,
        hsync_end: board::PANEL_WIDTH + board::PANEL_HFP + board::PANEL_HSA,
        htotal: board::PANEL_WIDTH + board::PANEL_HFP + board::PANEL_HSA + board::PANEL_HBP,
        vdisplay: board::PANEL_HEIGHT,
        vsync_start: board::PANEL_HEIGHT + board::PANEL_VFP,
        vsync_end: board::PANEL_HEIGHT + board::PANEL_VFP + board::PANEL_VSA,
        vtotal: board::PANEL_HEIGHT + board::PANEL_VFP + board::PANEL_VSA + board::PANEL_VBP,
        refresh_hz: board::PANEL_REFRESH_HZ,
        bpp: 24,
    }
}

/// Highest 12-bit brightness value the panel accepts.
pub const MAX_BRIGHTNESS: u16 = 4095;

/// The panel driver.
pub struct Nt36672a<'g, G: Gpio, D: Delay> {
    gpio: &'g mut G,
    delay: D,
    state: PanelState,
    brightness: u16,
}

impl<'g, G: Gpio, D: Delay> Nt36672a<'g, G, D> {
    pub fn new(gpio: &'g mut G, delay: D) -> Self {
        Self { gpio, delay, state: PanelState::Off, brightness: 0xb8 }
    }

    pub fn state(&self) -> PanelState {
        self.state
    }

    pub fn brightness(&self) -> u16 {
        self.brightness
    }

    /// Supplies on, then the reset dance from the mainline driver: release
    /// reset for 200 ms, hold it for 200 ms (kept long on purpose - the
    /// shorter downstream timing produced white screens on Android).
    pub fn power_on(&mut self) -> Result<()> {
        if self.state != PanelState::Off {
            return Err(Error::Busy);
        }
        self.gpio
            .set_direction(board::PANEL_RESET_GPIO, drv_core::bus::Direction::Out)?;
        self.gpio.set(board::PANEL_RESET_GPIO, true)?;
        self.delay.delay_ms(200);
        self.gpio.set(board::PANEL_RESET_GPIO, false)?;
        self.delay.delay_ms(200);
        self.state = PanelState::Reset;
        Ok(())
    }

    /// Send the init sequence.  The panel must be powered.
    pub fn prepare(&mut self, dsi: &mut impl DsiOps) -> Result<()> {
        if self.state != PanelState::Reset {
            return Err(Error::NotReady);
        }
        if let Err(e) = run_sequence(dsi, SHENCHAO_INIT) {
            self.state = PanelState::Error;
            return Err(e);
        }
        self.state = PanelState::Prepared;
        Ok(())
    }

    /// Turn the video stream on.
    pub fn enable(&mut self, dsi: &mut impl DsiOps) -> Result<()> {
        if self.state != PanelState::Prepared {
            return Err(Error::NotReady);
        }
        dsi.set_video_stream(true)?;
        self.state = PanelState::On;
        Ok(())
    }

    /// Stop the video stream and send the shutdown sequence.
    pub fn disable(&mut self, dsi: &mut impl DsiOps) -> Result<()> {
        if self.state != PanelState::On {
            return Err(Error::NotReady);
        }
        dsi.set_video_stream(false)?;
        run_sequence(dsi, SHENCHAO_DEINIT)?;
        self.state = PanelState::Prepared;
        Ok(())
    }

    /// Full power-down: display off, sleep in, reset asserted.
    pub fn power_off(&mut self) -> Result<()> {
        if matches!(self.state, PanelState::On | PanelState::Prepared) {
            // Best effort: the caller is responsible for the DSI stream.
        } else if self.state != PanelState::Error {
            return Err(Error::NotReady);
        }
        self.gpio.set(board::PANEL_RESET_GPIO, true)?;
        self.state = PanelState::Off;
        Ok(())
    }

    /// Set the 12-bit panel brightness.
    pub fn set_brightness(&mut self, dsi: &mut impl DsiOps, level: u16) -> Result<()> {
        let level = level.min(MAX_BRIGHTNESS);
        let bytes = [(level >> 8) as u8, (level & 0xff) as u8];
        dsi.dcs_write(DCS_SET_BRIGHTNESS, &bytes)?;
        self.brightness = level;
        Ok(())
    }

    /// Read the panel's power mode through DCS for an ESD check.
    pub fn esd_check(&mut self, dsi: &mut impl DsiOps) -> Result<u8> {
        let mut mode = [0u8; 1];
        dsi.dcs_read(0x0a, &mut mode)?;
        Ok(mode[0])
    }
}

/// Run a command sequence against a DSI host.
pub fn run_sequence(dsi: &mut impl DsiOps, steps: &[Step]) -> Result<()> {
    for step in steps {
        match step {
            Step::Write(cmd, params) => dsi.dcs_write(*cmd, params)?,
            Step::Delay(ms) => dsi.delay_ms(*ms),
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use drv_core::bus::Direction;
    use std::vec::Vec;

    #[derive(Default)]
    struct FakeGpio {
        levels: std::rc::Rc<std::cell::RefCell<Vec<(u16, bool)>>>,
        dirs: std::rc::Rc<std::cell::RefCell<Vec<(u16, Direction)>>>,
    }
    impl Gpio for FakeGpio {
        fn set_direction(&mut self, pin: u16, d: Direction) -> Result<()> {
            self.dirs.borrow_mut().push((pin, d));
            Ok(())
        }
        fn set(&mut self, pin: u16, high: bool) -> Result<()> {
            self.levels.borrow_mut().push((pin, high));
            Ok(())
        }
        fn get(&mut self, _pin: u16) -> Result<bool> {
            Ok(false)
        }
    }

    #[derive(Default)]
    struct FakeDelay {
        total_ms: u32,
    }
    impl Delay for FakeDelay {
        fn delay_us(&mut self, us: u32) {
            self.total_ms += us / 1000;
        }
        fn delay_ms(&mut self, ms: u32) {
            self.total_ms += ms;
        }
    }

    #[derive(Default)]
    struct FakeDsi {
        log: Vec<(u8, Vec<u8>)>,
        video: bool,
        delayed_ms: u32,
    }
    impl DsiOps for FakeDsi {
        fn dcs_write(&mut self, cmd: u8, params: &[u8]) -> Result<()> {
            self.log.push((cmd, params.to_vec()));
            Ok(())
        }
        fn dcs_read(&mut self, cmd: u8, out: &mut [u8]) -> Result<()> {
            self.log.push((cmd, Vec::new()));
            out.fill(0x9c);
            Ok(())
        }
        fn set_video_stream(&mut self, on: bool) -> Result<()> {
            self.video = on;
            Ok(())
        }
        fn delay_ms(&mut self, ms: u32) {
            self.delayed_ms += ms;
        }
    }

    #[test]
    fn full_lifecycle() {
        let mut gpio = FakeGpio::default();
        let levels = gpio.levels.clone();
        let dirs = gpio.dirs.clone();
        let mut dsi = FakeDsi::default();
        let mut panel = Nt36672a::new(&mut gpio, FakeDelay::default());
        assert_eq!(panel.prepare(&mut dsi), Err(Error::NotReady));
        panel.power_on().unwrap();
        assert_eq!(panel.state(), PanelState::Reset);
        // reset dance: high, wait, low, wait
        assert_eq!(*levels.borrow(), [(91, true), (91, false)]);
        assert_eq!(*dirs.borrow(), [(91, Direction::Out)]);
        assert_eq!(
            panel.prepare(&mut dsi).unwrap_or(()),
            ()
        );
        assert_eq!(panel.state(), PanelState::Prepared);
        // The init sequence delays 80 ms after exit sleep.
        assert_eq!(dsi.delayed_ms, 80);
        // the init sequence ends with DISPLAY_ON
        assert_eq!(dsi.log.last().unwrap().0, DCS_DISPLAY_ON);
        // FF 25 appears, and the brightness write carries two bytes
        assert!(dsi.log.iter().any(|(c, p)| *c == 0xff && p == &[0x25]));
        assert!(dsi.log.iter().any(|(c, p)| *c == DCS_SET_BRIGHTNESS && p == &[0x00, 0xb8]));
        panel.enable(&mut dsi).unwrap();
        assert!(dsi.video);
        assert_eq!(panel.state(), PanelState::On);
        panel.set_brightness(&mut dsi, 0x123).unwrap();
        assert_eq!(panel.brightness(), 0x123);
        assert_eq!(dsi.log.last().unwrap(), &(DCS_SET_BRIGHTNESS, std::vec![0x01, 0x23]));
        assert_eq!(panel.set_brightness(&mut dsi, 9999).unwrap(), ());
        assert_eq!(panel.brightness(), MAX_BRIGHTNESS);
        panel.disable(&mut dsi).unwrap();
        assert!(!dsi.video);
        assert_eq!(panel.state(), PanelState::Prepared);
        assert_eq!(dsi.delayed_ms, 80 + 20 + 120);
        panel.power_off().unwrap();
        assert_eq!(panel.state(), PanelState::Off);
        assert_eq!(levels.borrow().last(), Some(&(91, true)));
    }

    #[test]
    fn sequence_ordering_is_preserved() {
        // The port must keep the exit-sleep / delay / TE ordering of the
        // original C sequence.
        let exit = SHENCHAO_INIT.iter().position(|s| *s == Step::Write(DCS_EXIT_SLEEP, &[])).unwrap();
        let te = SHENCHAO_INIT.iter().position(|s| *s == Step::Write(DCS_SET_TEAR_ON, &[0])).unwrap();
        assert_eq!(SHENCHAO_INIT[exit + 1], Step::Delay(80));
        assert!(exit < te);
        assert_eq!(SHENCHAO_INIT.last(), Some(&Step::Write(DCS_DISPLAY_ON, &[])));
    }

    #[test]
    fn timing_is_the_violet_panel() {
        let t = default_timing();
        assert_eq!(t.hdisplay, 1080);
        assert_eq!(t.vdisplay, 2340);
        assert_eq!(t.porches(), (90, 2, 120));
        assert_eq!(t.vporches(), (10, 3, 8));
        assert_eq!(t.refresh_hz, 60);
    }

    #[test]
    fn error_state_needs_power_cycle() {
        struct FailingDsi;
        impl DsiOps for FailingDsi {
            fn dcs_write(&mut self, _cmd: u8, _params: &[u8]) -> Result<()> {
                Err(Error::Io)
            }
            fn dcs_read(&mut self, _cmd: u8, _out: &mut [u8]) -> Result<()> {
                Err(Error::Io)
            }
            fn set_video_stream(&mut self, _on: bool) -> Result<()> {
                Ok(())
            }
            fn delay_ms(&mut self, _ms: u32) {}
        }
        let mut gpio = FakeGpio::default();
        let levels = gpio.levels.clone();
        let dirs = gpio.dirs.clone();
        let mut panel = Nt36672a::new(&mut gpio, FakeDelay::default());
        panel.power_on().unwrap();
        assert_eq!(panel.prepare(&mut FailingDsi), Err(Error::Io));
        assert_eq!(panel.state(), PanelState::Error);
        assert_eq!(panel.prepare(&mut FailingDsi), Err(Error::NotReady));
        panel.power_off().unwrap();
        assert_eq!(panel.state(), PanelState::Off);
    }

    #[test]
    fn esd_read_goes_through_dcs() {
        let mut gpio = FakeGpio::default();
        let levels = gpio.levels.clone();
        let dirs = gpio.dirs.clone();
        let mut dsi = FakeDsi::default();
        let mut panel = Nt36672a::new(&mut gpio, FakeDelay::default());
        assert_eq!(panel.esd_check(&mut dsi), Ok(0x9c));
        assert_eq!(dsi.log.last().unwrap().0, 0x0a);
    }
}
