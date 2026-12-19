//! WCN3990 Wi-Fi bring-up: MSA setup and the WLFW QMI handshake.
//!
//! After the rails are up, the host hands the chip its MSA (firmware data
//! window, `0x93300000` + 2 MiB on violet), downloads `wlanmdsp.mbn` and the
//! board data, and waits for the firmware to announce capabilities.  Only
//! then does a wiphy exist.
//!
//! The handshake is a strict state machine: each firmware message is only
//! legal in specific states, which is what makes "no wlan0" debuggable.

use drv_core::{Error, Result};

/// Where the QMI handshake stands.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WlfwState {
    /// Chip reset, nothing negotiated.
    Idle,
    /// MSA window reported to firmware.
    MsaSent,
    /// Firmware image requested.
    FwRequested,
    /// Board data (calibration) delivered.
    CalSent,
    /// Firmware announced readiness: wiphy can be created.
    Ready,
    /// Firmware reported a fatal error.
    Failed(u32),
}

/// Messages the firmware sends (or the host sends) during bring-up.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WlfwMsg {
    /// Firmware asks the host to register the indication handler.
    IndRegister { memory_ready: bool },
    /// The host must report the MSA address and size.
    MsaMemInfo { address: u64, size: u32 },
    /// The host should send the firmware image.
    FirmwareDownload { segment: u32 },
    /// The host should send board data.
    BoardData,
    /// The firmware is up.
    Capabilities { services: u32 },
    /// The firmware reports an error.
    Error { code: u32 },
}

/// Host-side actions produced by a handshake step.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WlfwAction {
    None,
    SendMsa { address: u64, size: u32 },
    SendFirmware { segment: u32 },
    SendBoardData,
    CreateWiphy,
    Fail(u32),
}

/// The WLFW handshake.
#[derive(Debug, Clone, Copy)]
pub struct WlfwHandshake {
    state: WlfwState,
    msa_address: u64,
    msa_size: u32,
}

impl WlfwHandshake {
    /// `msa_address`/`msa_size` come from the board carve-out.
    pub const fn new(msa_address: u64, msa_size: u32) -> Self {
        Self { state: WlfwState::Idle, msa_address, msa_size }
    }

    pub const fn state(&self) -> WlfwState {
        self.state
    }

    /// Feed one firmware message and get the host action to take.
    pub fn step(&mut self, msg: WlfwMsg) -> Result<WlfwAction> {
        let action = match (self.state, msg) {
            (WlfwState::Idle, WlfwMsg::IndRegister { memory_ready: true }) => {
                WlfwAction::SendMsa { address: self.msa_address, size: self.msa_size }
            }
            (WlfwState::Idle, WlfwMsg::IndRegister { memory_ready: false }) => WlfwAction::None,
            (WlfwState::MsaSent, WlfwMsg::FirmwareDownload { segment }) => {
                WlfwAction::SendFirmware { segment }
            }
            (WlfwState::FwRequested, WlfwMsg::BoardData) => WlfwAction::SendBoardData,
            (WlfwState::CalSent, WlfwMsg::Capabilities { .. }) => WlfwAction::CreateWiphy,
            (_, WlfwMsg::Error { code }) => {
                self.state = WlfwState::Failed(code);
                return Ok(WlfwAction::Fail(code));
            }
            _ => return Err(Error::Protocol),
        };
        self.state = match action {
            WlfwAction::SendMsa { .. } => WlfwState::MsaSent,
            WlfwAction::SendFirmware { .. } => WlfwState::FwRequested,
            WlfwAction::SendBoardData => WlfwState::CalSent,
            WlfwAction::CreateWiphy => WlfwState::Ready,
            WlfwAction::Fail(code) => WlfwState::Failed(code),
            WlfwAction::None => self.state,
        };
        Ok(action)
    }

    /// Run the full handshake against a list of firmware messages, returning
    /// the sequence of host actions.  Useful for tests and for the HAL log.
    pub fn run(&mut self, msgs: &[WlfwMsg], actions: &mut [WlfwAction]) -> Result<usize> {
        let mut n = 0;
        for msg in msgs {
            let a = self.step(*msg)?;
            if n < actions.len() {
                actions[n] = a;
            }
            n += 1;
        }
        Ok(n)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const MSA: u64 = 0x9330_0000;
    const MSA_SIZE: u32 = 0x20_0000;

    #[test]
    fn full_handshake_reaches_ready() {
        let mut h = WlfwHandshake::new(MSA, MSA_SIZE);
        assert_eq!(h.step(WlfwMsg::IndRegister { memory_ready: true }), Ok(WlfwAction::SendMsa { address: MSA, size: MSA_SIZE }));
        assert_eq!(h.state(), WlfwState::MsaSent);
        assert_eq!(h.step(WlfwMsg::FirmwareDownload { segment: 0 }), Ok(WlfwAction::SendFirmware { segment: 0 }));
        assert_eq!(h.state(), WlfwState::FwRequested);
        assert_eq!(h.step(WlfwMsg::BoardData), Ok(WlfwAction::SendBoardData));
        assert_eq!(h.state(), WlfwState::CalSent);
        assert_eq!(h.step(WlfwMsg::Capabilities { services: 0x1 }), Ok(WlfwAction::CreateWiphy));
        assert_eq!(h.state(), WlfwState::Ready);
    }

    #[test]
    fn out_of_order_messages_are_protocol_errors() {
        let mut h = WlfwHandshake::new(MSA, MSA_SIZE);
        assert_eq!(h.step(WlfwMsg::BoardData), Err(Error::Protocol));
        assert_eq!(h.step(WlfwMsg::Capabilities { services: 0 }), Err(Error::Protocol));
        // memory not ready: no action, still idle
        assert_eq!(h.step(WlfwMsg::IndRegister { memory_ready: false }), Ok(WlfwAction::None));
        assert_eq!(h.state(), WlfwState::Idle);
    }

    #[test]
    fn errors_are_sticky() {
        let mut h = WlfwHandshake::new(MSA, MSA_SIZE);
        h.step(WlfwMsg::IndRegister { memory_ready: true }).unwrap();
        assert_eq!(h.step(WlfwMsg::Error { code: 7 }), Ok(WlfwAction::Fail(7)));
        assert_eq!(h.state(), WlfwState::Failed(7));
        // anything after a failure is a protocol error
        assert_eq!(h.step(WlfwMsg::BoardData), Err(Error::Protocol));
    }

    #[test]
    fn run_collects_actions() {
        let mut h = WlfwHandshake::new(MSA, MSA_SIZE);
        let msgs = [
            WlfwMsg::IndRegister { memory_ready: true },
            WlfwMsg::FirmwareDownload { segment: 1 },
            WlfwMsg::BoardData,
            WlfwMsg::Capabilities { services: 2 },
        ];
        let mut actions = [WlfwAction::None; 4];
        assert_eq!(h.run(&msgs, &mut actions), Ok(4));
        assert_eq!(actions[0], WlfwAction::SendMsa { address: MSA, size: MSA_SIZE });
        assert_eq!(actions[1], WlfwAction::SendFirmware { segment: 1 });
        assert_eq!(actions[3], WlfwAction::CreateWiphy);
        assert_eq!(h.state(), WlfwState::Ready);
    }
}
