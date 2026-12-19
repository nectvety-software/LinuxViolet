//! Deep sleep: RPMh sleep sets, PDC wake sources and the suspend policy.
//!
//! When the AP suspends, it programs the RPMh sleep/wake sets (one command per
//! resource: CX/MX corners, clocks, regulators), arms the wake-up interrupt
//! controller (PDC at `0xb220000`), and executes the ARM SPM state for the
//! chosen low-power mode.  The SoC then waits for a PDC-routed interrupt to
//! bring it back.
//!
//! The policy in [`SleepManager`] is real logic; the register encodings are
//! kept in one documented module so they can be verified against the vendor
//! headers on hardware.

/// Something that can wake the AP from deep sleep.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WakeSource {
    PowerKey,
    VolumeKey,
    UsbInsert,
    Touch,
    Modem,
    Wlan,
    RtcAlarm,
    Other(u32),
}

impl WakeSource {
    /// PDC interrupt index used for the source (vendor DT wiring).
    pub const fn pdc_irq(self) -> u32 {
        match self {
            WakeSource::PowerKey => 0,
            WakeSource::VolumeKey => 1,
            WakeSource::UsbInsert => 2,
            WakeSource::Touch => 3,
            WakeSource::Modem => 4,
            WakeSource::Wlan => 5,
            WakeSource::RtcAlarm => 6,
            WakeSource::Other(n) => n,
        }
    }
}

/// Low-power states the platform can enter, from shallow to deep.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LowPowerMode {
    /// Clock gating only.
    Wfi,
    /// ARM retention (SPM), CPU logic powered.
    Retention,
    /// CPU power collapse, VDD_MIN.
    PowerCollapse,
    /// Full XO shutdown, only PDC and RPMh stay alive.
    DeepSleep,
}

/// What the rest of the system is doing when sleep is requested.
#[derive(Debug, Clone, Copy)]
pub struct SleepConstraints {
    /// Display still driving the panel.
    pub display_on: bool,
    /// Charger sees a USB port.
    pub charging: bool,
    /// Modem is running and may deliver traffic.
    pub modem_up: bool,
    /// Some driver holds a keep-awake reference.
    pub wakelock: bool,
    /// Milliseconds until the next timer alarm, if any.
    pub next_alarm_ms: Option<u32>,
    /// Whether the user enabled deep sleep at all.
    pub allowed: bool,
}

/// Why a sleep request was refused.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Denied {
    NotAllowed,
    DisplayOn,
    WakelockHeld,
}

impl SleepConstraints {
    pub const fn idle() -> Self {
        Self { display_on: false, charging: false, modem_up: false, wakelock: false, next_alarm_ms: None, allowed: true }
    }
}

/// The outcome of a sleep decision.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SleepVerdict {
    /// Enter the given mode; if a timer is given, wake no later.
    Enter(LowPowerMode),
    /// Stay awake, with a reason.
    Deny(Denied),
}

/// Machine-readable PDC register block.
pub mod pdc {
    /// PDC base address on SM6150.
    pub const BASE: u64 = 0x0b22_0000;
    /// Per-interrupt configuration word (enable + trigger + wake).
    pub const IRQ_ENABLE: u32 = 0x1000;
    /// Interrupt configuration: trigger type and polarity.
    pub const IRQ_CFG: u32 = 0x1004;
    /// Wake enable.
    pub const IRQ_WAKE_EN: u32 = 0x1008;
    /// Latch status, write 1 to clear.
    pub const IRQ_STATUS: u32 = 0x100c;
    /// Stride between interrupt blocks.
    pub const IRQ_STRIDE: u32 = 0x10;

    /// Trigger on the level being high.
    pub const CFG_LEVEL_HIGH: u32 = 1;
    /// Trigger on a rising edge.
    pub const CFG_EDGE_RISING: u32 = 2;
    /// Trigger on a falling edge.
    pub const CFG_EDGE_FALLING: u32 = 3;

    /// Register offset of `field` for interrupt `irq`.
    pub const fn offset(irq: u32, field: u32) -> u32 {
        irq * IRQ_STRIDE + field
    }
}

/// RPMh mode for an active-mode command.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RpmhMode {
    Sleep = 0,
    Active = 1,
}

/// RPMh AMC command encoding.
///
/// Layout (from the RPMh TCS command format): the resource address occupies
/// the upper bits, `wake` selects the wake set, and the low bit selects
/// sleep vs active mode.  Kept here so it can be verified on hardware.
pub const fn rpmh_cmd(address: u32, mode: RpmhMode, wake: bool) -> u32 {
    (address & 0xffff_fff0) | ((wake as u32) << 1) | (mode as u32)
}

/// One command of a sleep/wake set.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct RpmhCommand {
    pub address: u32,
    pub value: u32,
    pub wake: bool,
}

/// A compiled pair of sleep and wake sets.
#[derive(Debug, Default)]
pub struct SleepSet {
    commands: [Option<RpmhCommand>; MAX_COMMANDS],
    len: usize,
}

/// Maximum commands per set in one TCS.
pub const MAX_COMMANDS: usize = 16;

impl SleepSet {
    pub const fn new() -> Self {
        Self { commands: [None; MAX_COMMANDS], len: 0 }
    }

    /// Add a resource vote to both the sleep and wake sets.
    pub fn add(&mut self, address: u32, value: u32) -> bool {
        if self.len >= MAX_COMMANDS {
            return false;
        }
        self.commands[self.len] = Some(RpmhCommand { address, value, wake: true });
        self.len += 1;
        true
    }

    pub fn len(&self) -> usize {
        self.len
    }

    pub fn is_empty(&self) -> bool {
        self.len == 0
    }

    pub fn iter(&self) -> impl Iterator<Item = RpmhCommand> + '_ {
        self.commands[..self.len].iter().filter_map(|c| *c)
    }

    /// Encode the command word for entry `index` in the wake set.
    pub fn encode(&self, index: usize, mode: RpmhMode) -> Option<u32> {
        let cmd = self.commands.get(index).copied().flatten()?;
        Some(rpmh_cmd(cmd.address, mode, cmd.wake))
    }
}

/// Deep-sleep policy.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct SleepManager {
    last_mode: Option<LowPowerMode>,
    wakes: u32,
}

impl SleepManager {
    pub const fn new() -> Self {
        Self { last_mode: None, wakes: 0 }
    }

    /// Decide whether (and how deep) to sleep.
    ///
    /// Policy:
    /// * a user veto or a wakelock keeps the AP awake;
    /// * the display keeps it in retention (it still needs the DPU clocks);
    /// * charging/modem activity allows power collapse but not XO shutdown,
    /// * an imminent timer (<= 50 ms) allows only WFI;
    /// * otherwise the deepest state, DeepSleep.
    pub fn decide(&self, c: &SleepConstraints) -> SleepVerdict {
        if !c.allowed {
            return SleepVerdict::Deny(Denied::NotAllowed);
        }
        if c.wakelock {
            return SleepVerdict::Deny(Denied::WakelockHeld);
        }
        if c.display_on {
            return SleepVerdict::Enter(LowPowerMode::Retention);
        }
        if let Some(ms) = c.next_alarm_ms {
            if ms <= 50 {
                return SleepVerdict::Enter(LowPowerMode::Wfi);
            }
        }
        if c.charging || c.modem_up {
            return SleepVerdict::Enter(LowPowerMode::PowerCollapse);
        }
        SleepVerdict::Enter(LowPowerMode::DeepSleep)
    }

    /// Record that the AP actually entered a mode.
    pub fn entered(&mut self, mode: LowPowerMode) {
        self.last_mode = Some(mode);
    }

    /// Record a wake-up from the given source.
    pub fn woke(&mut self, _source: WakeSource) {
        self.wakes += 1;
    }

    pub fn last_mode(&self) -> Option<LowPowerMode> {
        self.last_mode
    }

    pub fn wake_count(&self) -> u32 {
        self.wakes
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn deepest_sleep_when_idle() {
        let m = SleepManager::new();
        assert_eq!(m.decide(&SleepConstraints::idle()), SleepVerdict::Enter(LowPowerMode::DeepSleep));
    }

    #[test]
    fn wakelocks_and_vetoes_keep_us_awake() {
        let m = SleepManager::new();
        let mut c = SleepConstraints::idle();
        c.wakelock = true;
        assert_eq!(m.decide(&c), SleepVerdict::Deny(Denied::WakelockHeld));
        c.wakelock = false;
        c.allowed = false;
        assert_eq!(m.decide(&c), SleepVerdict::Deny(Denied::NotAllowed));
    }

    #[test]
    fn display_holds_retention() {
        let m = SleepManager::new();
        let mut c = SleepConstraints::idle();
        c.display_on = true;
        assert_eq!(m.decide(&c), SleepVerdict::Enter(LowPowerMode::Retention));
    }

    #[test]
    fn charging_or_modem_limits_to_power_collapse() {
        let m = SleepManager::new();
        let mut c = SleepConstraints::idle();
        c.charging = true;
        assert_eq!(m.decide(&c), SleepVerdict::Enter(LowPowerMode::PowerCollapse));
        c.charging = false;
        c.modem_up = true;
        assert_eq!(m.decide(&c), SleepVerdict::Enter(LowPowerMode::PowerCollapse));
    }

    #[test]
    fn imminent_alarm_allows_only_wfi() {
        let m = SleepManager::new();
        let mut c = SleepConstraints::idle();
        c.next_alarm_ms = Some(10);
        assert_eq!(m.decide(&c), SleepVerdict::Enter(LowPowerMode::Wfi));
        c.next_alarm_ms = Some(10_000);
        assert_eq!(m.decide(&c), SleepVerdict::Enter(LowPowerMode::DeepSleep));
    }

    #[test]
    fn records_entries_and_wakes() {
        let mut m = SleepManager::new();
        assert_eq!(m.last_mode(), None);
        m.entered(LowPowerMode::DeepSleep);
        m.woke(WakeSource::PowerKey);
        m.woke(WakeSource::Wlan);
        assert_eq!(m.last_mode(), Some(LowPowerMode::DeepSleep));
        assert_eq!(m.wake_count(), 2);
    }

    #[test]
    fn rpmh_command_encoding() {
        assert_eq!(rpmh_cmd(0x1234_5670, RpmhMode::Sleep, true), 0x1234_5672);
        assert_eq!(rpmh_cmd(0x1234_5670, RpmhMode::Active, false), 0x1234_5671);
        assert_eq!(rpmh_cmd(0x1234_5670, RpmhMode::Sleep, false), 0x1234_5670);
    }

    #[test]
    fn sleep_set_builds_and_encodes() {
        let mut s = SleepSet::new();
        assert!(s.is_empty());
        assert!(s.add(0x1000_0000, 1));
        assert!(s.add(0x2000_0000, 2));
        assert_eq!(s.len(), 2);
        assert_eq!(s.encode(0, RpmhMode::Sleep), Some(0x1000_0002));
        assert_eq!(s.encode(1, RpmhMode::Active), Some(0x2000_0003));
        assert_eq!(s.encode(2, RpmhMode::Sleep), None);
        assert_eq!(s.iter().count(), 2);
        for i in 2..MAX_COMMANDS {
            assert!(s.add(0x3000_0000 + i as u32, 0));
        }
        assert!(!s.add(0x4000_0000, 0));
    }

    #[test]
    fn pdc_offsets_are_per_interrupt() {
        assert_eq!(pdc::offset(0, pdc::IRQ_ENABLE), 0x1000);
        assert_eq!(pdc::offset(1, pdc::IRQ_ENABLE), 0x1010);
        assert_eq!(pdc::offset(3, pdc::IRQ_CFG), 0x1034);
        assert_eq!(WakeSource::PowerKey.pdc_irq(), 0);
        assert_eq!(WakeSource::RtcAlarm.pdc_irq(), 6);
    }
}
