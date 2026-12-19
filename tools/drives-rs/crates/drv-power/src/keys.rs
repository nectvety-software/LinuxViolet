//! Hardware keys and boot-reason decoding.
//!
//! Violet's keys come from three places:
//! * Power - PM6150 PON `KPDPWR` (SPMI 0x800),
//! * Volume down - PM6150 PON `RESIN`,
//! * Volume up - PM6150L GPIO 2, active low with a pull-up.
//!
//! [`KeyDecoder`] debounces raw levels and produces press/release/long-press
//! events; [`RestartReason`] decodes the magic written to IMEM by the
//! bootloader and PON so the OS can tell a power-key boot from a watchdog.

use drv_soc::pmic;

/// A physical key.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Key {
    Power,
    VolumeUp,
    VolumeDown,
}

impl Key {
    pub const ALL: [Key; 3] = [Key::Power, Key::VolumeUp, Key::VolumeDown];

    pub const fn index(self) -> usize {
        match self {
            Key::Power => 0,
            Key::VolumeUp => 1,
            Key::VolumeDown => 2,
        }
    }

    /// Which PMIC block reports the key.
    pub const fn source(self) -> KeySource {
        match self {
            Key::Power => KeySource::PonKpdpwr,
            Key::VolumeDown => KeySource::PonResin,
            Key::VolumeUp => KeySource::Pm6150lGpio(drv_soc::board::VOL_UP_PMICL_GPIO),
        }
    }
}

/// Where a key is wired.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum KeySource {
    PonKpdpwr,
    PonResin,
    Pm6150lGpio(u16),
}

/// What happened to a key.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum KeyAction {
    Pressed,
    Released,
    LongPress,
    Repeat,
}

/// A decoded key event.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct KeyEvent {
    pub key: Key,
    pub action: KeyAction,
    pub timestamp_ms: u32,
}

/// PON register offsets (relative to [`pmic::pm6150::PON`]).
pub mod pon_regs {
    /// Latched reason bits for the last reset.
    pub const REASON1: u8 = 0x08;
    pub const REASON2: u8 = 0x0c;
}

/// Bits in `PON_REASON1` (PM6150).
pub const PON_KPDPWR_BIT: u8 = 1 << 0;
pub const PON_RESIN_BIT: u8 = 1 << 1;
pub const PON_CHARGER_BIT: u8 = 1 << 4;

/// Why the device last booted.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RestartReason {
    Normal,
    PowerKey,
    VolumeDownKey,
    Charger,
    Bootloader,
    Recovery,
    Fastboot,
    Watchdog,
    HardReset,
    Panic,
    Alarm,
    Unknown(u32),
}

impl RestartReason {
    /// IMEM magic values written by the bootloader (the same table the
/// stock `reboot` command uses).
    pub const fn from_imem(magic: u32) -> Self {
        match magic {
            0x0 => RestartReason::Normal,
            0x7766_5500 => RestartReason::Fastboot,
            0x7766_5501 => RestartReason::Bootloader,
            0x7766_5502 => RestartReason::Recovery,
            0x7766_5503 => RestartReason::PowerKey,
            0x7766_5506 => RestartReason::Charger,
            0x7766_5507 => RestartReason::Alarm,
            0x7766_550b => RestartReason::HardReset,
            0x7766_550c => RestartReason::Watchdog,
            other => RestartReason::Unknown(other),
        }
    }

    /// Decode from the PON latched reasons when IMEM holds nothing useful.
    pub const fn from_pon(reason1: u8) -> Self {
        if reason1 & PON_KPDPWR_BIT != 0 {
            RestartReason::PowerKey
        } else if reason1 & PON_RESIN_BIT != 0 {
            RestartReason::VolumeDownKey
        } else if reason1 & PON_CHARGER_BIT != 0 {
            RestartReason::Charger
        } else {
            RestartReason::Normal
        }
    }
}

/// Address of the IMEM restart-reason word on violet.
pub const IMEM_RESTART_REASON: u64 = 0x146a_a65c;

#[derive(Debug, Clone, Copy)]
struct KeyState {
    stable: bool,
    raw: bool,
    changed_at: u32,
    pressed_at: u32,
    long_sent: bool,
    repeat_at: u32,
}

impl KeyState {
    const fn new() -> Self {
        Self { stable: false, raw: false, changed_at: 0, pressed_at: 0, long_sent: false, repeat_at: 0 }
    }
}

/// Debouncing key decoder.
///
/// Feed it raw levels at any rate; it emits events once a level has been
/// stable for `debounce_ms`, plus a long press after `long_press_ms` and
/// repeats every `repeat_ms` while held.
pub struct KeyDecoder {
    debounce_ms: u32,
    long_press_ms: u32,
    repeat_ms: u32,
    states: [KeyState; 3],
}

impl KeyDecoder {
    pub const fn new(debounce_ms: u32, long_press_ms: u32, repeat_ms: u32) -> Self {
        Self { debounce_ms, long_press_ms, repeat_ms, states: [KeyState::new(); 3] }
    }

    /// Sensible defaults for a phone: 15 ms debounce, 500 ms long press,
    /// 100 ms key repeat.
    pub const fn default_policy() -> Self {
        Self::new(15, 500, 100)
    }

    pub fn is_pressed(&self, key: Key) -> bool {
        self.states[key.index()].stable
    }

    /// Feed one raw sample.  `pressed` is the logical level (true = held).
    pub fn feed(&mut self, key: Key, pressed: bool, now_ms: u32) -> Option<KeyEvent> {
        let st = &mut self.states[key.index()];
        if pressed != st.raw {
            st.raw = pressed;
            st.changed_at = now_ms;
        }
        // Debounce: only accept a level that survived the window.
        if st.raw != st.stable && now_ms.wrapping_sub(st.changed_at) >= self.debounce_ms {
            st.stable = st.raw;
            if st.stable {
                st.pressed_at = now_ms;
                st.long_sent = false;
                st.repeat_at = now_ms.wrapping_add(self.long_press_ms);
                return Some(KeyEvent { key, action: KeyAction::Pressed, timestamp_ms: now_ms });
            }
            return Some(KeyEvent { key, action: KeyAction::Released, timestamp_ms: now_ms });
        }
        // Long press / repeat while held.
        if st.stable && now_ms >= st.repeat_at {
            st.repeat_at = now_ms.wrapping_add(self.repeat_ms);
            let action = if st.long_sent { KeyAction::Repeat } else { KeyAction::LongPress };
            st.long_sent = true;
            return Some(KeyEvent { key, action, timestamp_ms: now_ms });
        }
        None
    }

    /// Force a level (used when an IRQ reports a key edge).
    pub fn force(&mut self, key: Key, pressed: bool, now_ms: u32) -> Option<KeyEvent> {
        self.feed(key, pressed, now_ms)
    }
}

/// PON is on PM6150 slave 0.
pub const PON_SLAVE: u8 = pmic::slave::PM6150;
pub const PON_ADDRESS: u16 = pmic::pm6150::PON;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn imem_reasons_decode() {
        assert_eq!(RestartReason::from_imem(0), RestartReason::Normal);
        assert_eq!(RestartReason::from_imem(0x7766_5503), RestartReason::PowerKey);
        assert_eq!(RestartReason::from_imem(0x7766_5502), RestartReason::Recovery);
        assert_eq!(RestartReason::from_imem(0x7766_550c), RestartReason::Watchdog);
        assert_eq!(RestartReason::from_imem(0xdead), RestartReason::Unknown(0xdead));
    }

    #[test]
    fn pon_reasons_decode() {
        assert_eq!(RestartReason::from_pon(PON_KPDPWR_BIT), RestartReason::PowerKey);
        assert_eq!(RestartReason::from_pon(PON_RESIN_BIT), RestartReason::VolumeDownKey);
        assert_eq!(RestartReason::from_pon(PON_CHARGER_BIT), RestartReason::Charger);
        assert_eq!(RestartReason::from_pon(0), RestartReason::Normal);
    }

    #[test]
    fn keys_map_to_their_hardware_sources() {
        assert_eq!(Key::Power.source(), KeySource::PonKpdpwr);
        assert_eq!(Key::VolumeDown.source(), KeySource::PonResin);
        assert_eq!(Key::VolumeUp.source(), KeySource::Pm6150lGpio(2));
        let mut seen = [false; 3];
        for k in Key::ALL {
            assert!(!seen[k.index()]);
            seen[k.index()] = true;
        }
    }

    #[test]
    fn debounces_bounces() {
        let mut d = KeyDecoder::new(15, 500, 100);
        // A 5 ms bounce is ignored.
        assert_eq!(d.feed(Key::Power, true, 0), None);
        assert_eq!(d.feed(Key::Power, false, 5), None);
        assert!(!d.is_pressed(Key::Power));
        // A stable press is accepted after the window.
        assert_eq!(d.feed(Key::Power, true, 10), None);
        let ev = d.feed(Key::Power, true, 30).unwrap();
        assert_eq!(ev.action, KeyAction::Pressed);
        assert!(d.is_pressed(Key::Power));
        // Release.
        d.feed(Key::Power, false, 40);
        let ev = d.feed(Key::Power, false, 60).unwrap();
        assert_eq!(ev.action, KeyAction::Released);
        assert!(!d.is_pressed(Key::Power));
    }

    #[test]
    fn long_press_then_repeat() {
        let mut d = KeyDecoder::new(10, 100, 50);
        d.feed(Key::VolumeUp, true, 0);
        assert_eq!(d.feed(Key::VolumeUp, true, 10).unwrap().action, KeyAction::Pressed);
        assert_eq!(d.feed(Key::VolumeUp, true, 109), None);
        assert_eq!(d.feed(Key::VolumeUp, true, 110).unwrap().action, KeyAction::LongPress);
        assert_eq!(d.feed(Key::VolumeUp, true, 160).unwrap().action, KeyAction::Repeat);
        assert_eq!(d.feed(Key::VolumeUp, true, 170), None);
    }

    #[test]
    fn keys_are_independent() {
        let mut d = KeyDecoder::default_policy();
        d.feed(Key::Power, true, 0);
        d.feed(Key::VolumeDown, true, 0);
        assert_eq!(d.feed(Key::Power, true, 20).unwrap().key, Key::Power);
        assert_eq!(d.feed(Key::VolumeDown, true, 20).unwrap().key, Key::VolumeDown);
        assert!(d.is_pressed(Key::Power));
        assert!(d.is_pressed(Key::VolumeDown));
        assert!(!d.is_pressed(Key::VolumeUp));
    }
}
