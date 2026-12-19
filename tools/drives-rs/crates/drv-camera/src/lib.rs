//! Camera stack for violet.
//!
//! Hardware from the vendor DT:
//! * CCI (camera control interface, an I2C master) at `0xac4a000`
//! * CSI PHYs at `0xac65000`, `0xac66000`, `0xac67000`
//! * VFE0 `0xacaf000`, VFE1 `0xacb6000`, VFE-lite `0xacc4000`
//!
//! The CCI talks to the sensor, EEPROM, actuator and OIS on two I2C masters.
//! CSI PHY timing is derived from the sensor's lane rate.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::{Error, Result};

/// CCI register offsets.
pub mod cci_regs {
    /// Master clock configuration (core clock divider).
    pub const MASTER_CFG: u32 = 0x0;
    /// Queue 0 base: command words are written here.
    pub const QUEUE_0: u32 = 0x100;
    /// Queue 1 base (second I2C master).
    pub const QUEUE_1: u32 = 0x200;
    /// Queue status: bit set while the hardware is busy.
    pub const STATUS: u32 = 0x30c;
    pub const STATUS_BUSY: u32 = 1 << 0;
    pub const STATUS_ERROR: u32 = 1 << 1;
    /// Words per queued command.
    pub const CMD_WORDS: usize = 4;
}

/// One CCI operation.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CciOp {
    Write,
    Read,
    WriteSequence,
}

/// One queued CCI command.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct CciCommand {
    /// I2C address of the device.
    pub addr: u16,
    /// Which CCI master (0 or 1).
    pub master: u8,
    pub op: CciOp,
    pub data: u8,
    /// Bit mask applied when writing.
    pub mask: u8,
    /// Timing parameter (busy-wait cycles between sequence writes).
    pub delay: u8,
}

impl CciCommand {
    /// Encode into the four 32-bit words the CCI queue expects.
    ///
    /// word0: `addr[15:0] | master[17:16] | op[20:18] | delay[25:23]`
    /// word1: data, word2: mask, word3: reserved.
    pub const fn encode(&self) -> [u32; 4] {
        let w0 = (self.addr as u32)
            | ((self.master as u32 & 0x3) << 16)
            | ((self.op as u32 & 0x7) << 18)
            | ((self.delay as u32 & 0x7) << 23);
        [w0, self.data as u32, self.mask as u32, 0]
    }

    /// Decode a queue entry back (for tests and diagnostics).
    pub const fn decode(words: [u32; 4]) -> Self {
        Self {
            addr: (words[0] & 0xffff) as u16,
            master: ((words[0] >> 16) & 0x3) as u8,
            op: match (words[0] >> 18) & 0x7 {
                0 => CciOp::Write,
                1 => CciOp::Read,
                _ => CciOp::WriteSequence,
            },
            delay: ((words[0] >> 23) & 0x7) as u8,
            data: words[1] as u8,
            mask: words[2] as u8,
        }
    }
}

/// Compute the CCI clock divider for a target I2C rate.
///
/// `div = core_clk / (target * 2)`, clamped to the 8-bit field, minimum 1.
pub fn cci_clock_divider(core_clk_hz: u32, target_hz: u32) -> Result<u8> {
    if target_hz == 0 || core_clk_hz < target_hz {
        return Err(Error::InvalidArgument);
    }
    let div = core_clk_hz / (target_hz * 2);
    Ok(div.clamp(1, 255) as u8)
}

/// CSI PHY configuration for a sensor.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct CsiphyConfig {
    /// Number of data lanes (1..4).
    pub lanes: u8,
    /// Per-lane data rate in Mbps.
    pub data_rate_mbps: u32,
    /// Settle time the sensor requires, ns.
    pub settle_time_ns: u32,
    /// Lane polarity map.
    pub lane_map: [u8; 4],
    /// Continuous clock mode.
    pub continuous_clock: bool,
}

impl CsiphyConfig {
    /// Default for a 48 MP sensor at 4 lanes.
    pub const IMX586: CsiphyConfig = CsiphyConfig {
        lanes: 4,
        data_rate_mbps: 2400,
        settle_time_ns: 50,
        lane_map: [0, 1, 2, 3],
        continuous_clock: true,
    };

    /// Settle count programmed into the PHY: byte clocks during the settle
    /// window, `settle_ns * data_rate_mbps / 1000`.
    pub const fn settle_count(&self) -> u32 {
        ((self.settle_time_ns as u64 * self.data_rate_mbps as u64 + 999) / 1000) as u32
    }

    /// Total bit rate across all lanes, Mbps.
    pub const fn total_mbps(&self) -> u32 {
        self.lanes as u32 * self.data_rate_mbps
    }

    pub fn validate(&self) -> Result<()> {
        if self.lanes == 0 || self.lanes > 4 {
            return Err(Error::InvalidArgument);
        }
        if self.data_rate_mbps == 0 || self.settle_time_ns == 0 {
            return Err(Error::InvalidArgument);
        }
        for l in &self.lane_map[..self.lanes as usize] {
            if *l >= 4 {
                return Err(Error::InvalidArgument);
            }
        }
        Ok(())
    }
}

/// Description of a camera sensor wired to the board.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SensorConfig {
    pub name: &'static str,
    /// 7-bit I2C address on the CCI.
    pub i2c_addr: u8,
    pub cci_master: u8,
    /// 16-bit register address width (Sony/Bayer sensors use 16).
    pub reg_addr_width: u8,
    pub csiphy: CsiphyConfig,
}

/// The sensors of the Redmi Note 7 Pro: a 48 MP Sony IMX586 main camera and a
/// front sensor.
pub const IMX586: SensorConfig = SensorConfig {
    name: "imx586",
    i2c_addr: 0x20,
    cci_master: 0,
    reg_addr_width: 16,
    csiphy: CsiphyConfig::IMX586,
};

pub const FRONT_SENSOR: SensorConfig = SensorConfig {
    name: "front",
    i2c_addr: 0x34,
    cci_master: 1,
    reg_addr_width: 16,
    csiphy: CsiphyConfig { lanes: 2, data_rate_mbps: 1200, settle_time_ns: 50, lane_map: [0, 1, 0, 0], continuous_clock: true },
};

/// Register access to a camera device through the CCI.
pub trait CciI2c {
    fn read_reg(&mut self, addr: u16, reg: u16) -> Result<u16>;
    fn write_reg(&mut self, addr: u16, reg: u16, value: u16) -> Result<()>;
}

/// Probe a sensor by reading its chip-id register.
pub fn probe_sensor(
    bus: &mut impl CciI2c,
    cfg: &SensorConfig,
    chip_id_reg: u16,
    expected_id: u16,
) -> Result<u16> {
    let id = bus.read_reg(cfg.i2c_addr as u16, chip_id_reg)?;
    if id != expected_id {
        return Err(Error::NotFound);
    }
    cfg.csiphy.validate()?;
    Ok(id)
}

/// Camera pipeline state.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CameraState {
    Off,
    SensorProbed,
    Streaming,
}

/// The camera device.
#[derive(Debug, Clone, Copy)]
pub struct Camera {
    state: CameraState,
    sensor: Option<SensorConfig>,
}

impl Camera {
    pub const fn new() -> Self {
        Self { state: CameraState::Off, sensor: None }
    }

    pub const fn state(&self) -> CameraState {
        self.state
    }

    pub const fn sensor(&self) -> Option<SensorConfig> {
        self.sensor
    }

    pub fn probe(&mut self, bus: &mut impl CciI2c, cfg: SensorConfig, id_reg: u16, expected: u16) -> Result<()> {
        if self.state != CameraState::Off {
            return Err(Error::Busy);
        }
        probe_sensor(bus, &cfg, id_reg, expected)?;
        self.sensor = Some(cfg);
        self.state = CameraState::SensorProbed;
        Ok(())
    }

    pub fn start_stream(&mut self) -> Result<()> {
        if self.state != CameraState::SensorProbed {
            return Err(Error::NotReady);
        }
        self.state = CameraState::Streaming;
        Ok(())
    }

    pub fn stop_stream(&mut self) -> Result<()> {
        if self.state != CameraState::Streaming {
            return Err(Error::NotReady);
        }
        self.state = CameraState::SensorProbed;
        Ok(())
    }

    pub fn power_off(&mut self) {
        self.state = CameraState::Off;
        self.sensor = None;
    }
}

impl Default for Camera {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct FakeCci {
        regs: std::collections::BTreeMap<(u16, u16), u16>,
        fail: bool,
    }
    impl CciI2c for FakeCci {
        fn read_reg(&mut self, addr: u16, reg: u16) -> Result<u16> {
            if self.fail {
                return Err(Error::Io);
            }
            self.regs.get(&(addr, reg)).copied().ok_or(Error::Io)
        }
        fn write_reg(&mut self, addr: u16, reg: u16, value: u16) -> Result<()> {
            self.regs.insert((addr, reg), value);
            Ok(())
        }
    }

    fn fake(id: u16) -> FakeCci {
        let mut regs = std::collections::BTreeMap::new();
        regs.insert((0x20, 0x0016), id);
        FakeCci { regs, fail: false }
    }

    #[test]
    fn cci_command_roundtrip() {
        let c = CciCommand { addr: 0x20, master: 1, op: CciOp::Read, data: 0xab, mask: 0xff, delay: 3 };
        let words = c.encode();
        assert_eq!(words[0] & 0xffff, 0x20);
        assert_eq!((words[0] >> 16) & 0x3, 1);
        assert_eq!(words[1], 0xab);
        assert_eq!(CciCommand::decode(words), c);
    }

    #[test]
    fn cci_clock_math() {
        // 19.2 MHz core, 400 kHz bus -> divider 24
        assert_eq!(cci_clock_divider(19_200_000, 400_000), Ok(24));
        assert_eq!(cci_clock_divider(19_200_000, 100_000), Ok(96));
        assert_eq!(cci_clock_divider(1000, 400_000), Err(Error::InvalidArgument));
        assert_eq!(cci_clock_divider(19_200_000, 0), Err(Error::InvalidArgument));
        // absurd target clamps
        assert_eq!(cci_clock_divider(19_200_000, 19_200_000), Ok(1));
    }

    #[test]
    fn csiphy_settle_math() {
        let c = CsiphyConfig::IMX586;
        assert_eq!(c.settle_count(), 120); // 50 ns * 2400 Mbps / 1000
        assert_eq!(c.total_mbps(), 9600);
        assert_eq!(c.validate(), Ok(()));
        assert_eq!(CsiphyConfig { lanes: 5, ..c }.validate(), Err(Error::InvalidArgument));
        assert_eq!(CsiphyConfig { data_rate_mbps: 0, ..c }.validate(), Err(Error::InvalidArgument));
        assert_eq!(CsiphyConfig { lane_map: [0, 1, 2, 9], ..c }.validate(), Err(Error::InvalidArgument));
    }

    #[test]
    fn sensor_probe() {
        let mut cci = fake(0x0586);
        assert_eq!(probe_sensor(&mut cci, &IMX586, 0x0016, 0x0586), Ok(0x0586));
        assert_eq!(probe_sensor(&mut cci, &IMX586, 0x0016, 0x0001), Err(Error::NotFound));
        let mut bad = fake(0x0586);
        bad.fail = true;
        assert_eq!(probe_sensor(&mut bad, &IMX586, 0x0016, 0x0586), Err(Error::Io));
        assert_eq!(IMX586.name, "imx586");
        assert_eq!(IMX586.reg_addr_width, 16);
    }

    #[test]
    fn camera_lifecycle() {
        let mut cci = fake(0x0586);
        let mut cam = Camera::new();
        assert_eq!(cam.state(), CameraState::Off);
        assert_eq!(cam.start_stream(), Err(Error::NotReady));
        cam.probe(&mut cci, IMX586, 0x0016, 0x0586).unwrap();
        assert_eq!(cam.state(), CameraState::SensorProbed);
        assert_eq!(cam.sensor(), Some(IMX586));
        assert_eq!(cam.probe(&mut cci, IMX586, 0x0016, 0x0586), Err(Error::Busy));
        cam.start_stream().unwrap();
        assert_eq!(cam.state(), CameraState::Streaming);
        cam.stop_stream().unwrap();
        assert_eq!(cam.stop_stream(), Err(Error::NotReady));
        cam.power_off();
        assert_eq!(cam.state(), CameraState::Off);
        assert_eq!(cam.sensor(), None);
        // front sensor uses the second CCI master
        assert_eq!(FRONT_SENSOR.cci_master, 1);
    }
}
