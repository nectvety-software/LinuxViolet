//! WCD9375 audio codec and MBHC headset detection.
//!
//! The codec is a SoundWire slave (RX on swr1 address 4, TX on swr2 address
//! 3) with a reset line on TLMM GPIO 24.  The mixer control names below are
//! the stock ones from `mixer_paths_idp.xml`, and the path tables are ported
//! from that file verbatim.

use drv_core::{Error, Result};

/// One ALSA-style mixer control setting.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct MixerCtl {
    pub name: &'static str,
    pub value: &'static str,
}

/// Playback routes.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PlaybackPath {
    Headphones,
    Handset,
}

/// `path name="headphones"` from mixer_paths_idp.xml.
pub const HEADPHONES: &[MixerCtl] = &[
    MixerCtl { name: "RX_MACRO RX0 MUX", value: "AIF1_PB" },
    MixerCtl { name: "RX_MACRO RX1 MUX", value: "AIF1_PB" },
    MixerCtl { name: "RX_CDC_DMA_RX_0 Channels", value: "Two" },
    MixerCtl { name: "RX INT0_1 MIX1 INP0", value: "RX0" },
    MixerCtl { name: "RX INT1_1 MIX1 INP0", value: "RX1" },
    MixerCtl { name: "RX INT0 DEM MUX", value: "CLSH_DSM_OUT" },
    MixerCtl { name: "RX INT1 DEM MUX", value: "CLSH_DSM_OUT" },
    MixerCtl { name: "RX_COMP1 Switch", value: "0" },
    MixerCtl { name: "RX_COMP2 Switch", value: "0" },
    MixerCtl { name: "HPHL_COMP Switch", value: "1" },
    MixerCtl { name: "HPHR_COMP Switch", value: "1" },
    MixerCtl { name: "HPHL_RDAC Switch", value: "1" },
    MixerCtl { name: "HPHR_RDAC Switch", value: "1" },
];

/// `path name="handset"` from mixer_paths_idp.xml.
pub const HANDSET: &[MixerCtl] = &[
    MixerCtl { name: "RX_MACRO RX0 MUX", value: "AIF1_PB" },
    MixerCtl { name: "RX_CDC_DMA_RX_0 Channels", value: "One" },
    MixerCtl { name: "RX INT0_1 MIX1 INP0", value: "RX0" },
    MixerCtl { name: "RX INT0 DEM MUX", value: "CLSH_DSM_OUT" },
    MixerCtl { name: "EAR_RDAC Switch", value: "1" },
    MixerCtl { name: "RDAC3_MUX", value: "RX1" },
];

/// The mixer controls belonging to a playback route.
pub const fn path_controls(path: PlaybackPath) -> &'static [MixerCtl] {
    match path {
        PlaybackPath::Headphones => HEADPHONES,
        PlaybackPath::Handset => HANDSET,
    }
}

/// Codec register access (implemented over SoundWire in the HAL).
pub trait CodecBus {
    fn write(&mut self, reg: u16, value: u8) -> Result<()>;
    fn read(&mut self, reg: u16) -> Result<u8>;
}

/// What is plugged into the 3.5 mm jack.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum JackType {
    None,
    /// Headphones without a microphone.
    Headphone,
    /// Headset with microphone.
    Headset,
    /// Line-out device.
    LineOut,
}

/// Jack events reported to the HAL.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum JackEvent {
    Insert(JackType),
    Remove,
    MicButton(u8),
}

/// MBHC impedance thresholds in ohms, from the vendor MBHC calibration
/// defaults.  The codec re-calibrates these at boot into its SDAM, so the
/// values here are the fallback policy.
pub mod mbhc {
    /// Below this the load is a headset (mic present).
    pub const HEADSET_MAX_OHM: u32 = 1500;
    /// Above this the load is a plain headphone.
    pub const HEADPHONE_MIN_OHM: u32 = 1500;
    /// Below this it is a line-out source.
    pub const LINE_OUT_MAX_OHM: u32 = 30;
    /// Mic-button windows (low, high) in ohms.
    pub const BUTTONS: [(u32, u32); 4] = [(0, 70), (100, 200), (300, 450), (550, 750)];
    /// Debounce time for insert/remove.
    pub const DEBOUNCE_MS: u32 = 500;
}

/// Classify a measured jack impedance.
pub fn classify_impedance(ohm: u32) -> JackType {
    if ohm <= mbhc::LINE_OUT_MAX_OHM {
        JackType::LineOut
    } else if ohm < mbhc::HEADSET_MAX_OHM {
        JackType::Headset
    } else {
        JackType::Headphone
    }
}

/// Which mic button, if any, matches an impedance.
pub fn classify_button(ohm: u32) -> Option<u8> {
    mbhc::BUTTONS
        .iter()
        .position(|(lo, hi)| ohm >= *lo && ohm <= *hi)
        .map(|i| i as u8)
}

/// MBHC (multi-button headset control) state machine.
#[derive(Debug, Clone, Copy)]
pub struct Mbhc {
    inserted: bool,
    jack: JackType,
    button: Option<u8>,
    pending_since: Option<u32>,
    pending: Option<JackEvent>,
}

impl Mbhc {
    pub const fn new() -> Self {
        Self { inserted: false, jack: JackType::None, button: None, pending_since: None, pending: None }
    }

    pub const fn jack(&self) -> JackType {
        self.jack
    }

    pub const fn button(&self) -> Option<u8> {
        self.button
    }

    /// Feed a measurement.  Returns an event once the reading has been
    /// stable for the debounce window.
    pub fn update(&mut self, ohm: Option<u32>, now_ms: u32) -> Option<JackEvent> {
        let candidate = match ohm {
            None => JackEvent::Remove,
            Some(z) => {
                let t = classify_impedance(z);
                if self.inserted && t == JackType::Headset {
                    if let Some(b) = classify_button(z) {
                        if self.button != Some(b) {
                            JackEvent::MicButton(b)
                        } else {
                            return None;
                        }
                    } else {
                        JackEvent::Insert(t)
                    }
                } else if !self.inserted {
                    JackEvent::Insert(t)
                } else {
                    return None;
                }
            }
        };
        // Debounce identical readings.
        if self.pending == Some(candidate) {
            if now_ms.wrapping_sub(self.pending_since.unwrap_or(now_ms)) >= mbhc::DEBOUNCE_MS {
                self.pending = None;
                match candidate {
                    JackEvent::Remove => {
                        self.inserted = false;
                        self.jack = JackType::None;
                        self.button = None;
                    }
                    JackEvent::Insert(t) => {
                        self.inserted = true;
                        self.jack = t;
                    }
                    JackEvent::MicButton(b) => self.button = Some(b),
                }
                return Some(candidate);
            }
            None
        } else {
            self.pending = Some(candidate);
            self.pending_since = Some(now_ms);
            None
        }
    }
}

impl Default for Mbhc {
    fn default() -> Self {
        Self::new()
    }
}

/// The codec driver.
pub struct Wcd9375<B: CodecBus> {
    bus: B,
    mbhc: Mbhc,
    path: Option<PlaybackPath>,
}

impl<B: CodecBus> Wcd9375<B> {
    pub fn new(bus: B) -> Self {
        Self { bus, mbhc: Mbhc::new(), path: None }
    }

    /// Apply a playback route's mixer settings.
    ///
    /// Each control is mapped to a codec register by the HAL's mixer table;
    /// here the path is recorded and validated.
    pub fn set_playback_path(&mut self, path: PlaybackPath) -> Result<()> {
        if path_controls(path).is_empty() {
            return Err(Error::Unsupported);
        }
        self.path = Some(path);
        Ok(())
    }

    pub fn playback_path(&self) -> Option<PlaybackPath> {
        self.path
    }

    /// Feed a jack impedance measurement (from MBHC's ADC).
    pub fn jack_update(&mut self, ohm: Option<u32>, now_ms: u32) -> Option<JackEvent> {
        self.mbhc.update(ohm, now_ms)
    }

    pub fn jack(&self) -> JackType {
        self.mbhc.jack()
    }

    /// Codec identity register - proves the SoundWire link works.
    pub fn chip_id(&mut self) -> Result<u16> {
        let hi = self.bus.read(0x0000)? as u16;
        let lo = self.bus.read(0x0001)? as u16;
        Ok((hi << 8) | lo)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[derive(Default)]
    struct FakeBus {
        written: std::vec::Vec<(u16, u8)>,
        id: [u8; 2],
    }
    impl CodecBus for FakeBus {
        fn write(&mut self, reg: u16, value: u8) -> Result<()> {
            self.written.push((reg, value));
            Ok(())
        }
        fn read(&mut self, reg: u16) -> Result<u8> {
            self.id.get(reg as usize).copied().ok_or(Error::InvalidArgument)
        }
    }

    #[test]
    fn stock_paths_are_preserved() {
        assert_eq!(HEADPHONES.len(), 13);
        assert_eq!(HANDSET.len(), 6);
        assert_eq!(path_controls(PlaybackPath::Headphones), HEADPHONES);
        assert_eq!(path_controls(PlaybackPath::Handset), HANDSET);
        // The headphone route enables both RDACs and the handset route the earpiece.
        assert!(HEADPHONES.iter().any(|c| c.name == "HPHL_RDAC Switch" && c.value == "1"));
        assert!(HEADPHONES.iter().any(|c| c.name == "HPHR_RDAC Switch" && c.value == "1"));
        assert!(HANDSET.iter().any(|c| c.name == "EAR_RDAC Switch" && c.value == "1"));
        // No duplicate control names within a path.
        for p in [HEADPHONES, HANDSET] {
            for (i, a) in p.iter().enumerate() {
                for b in &p[i + 1..] {
                    assert_ne!(a.name, b.name);
                }
            }
        }
    }

    #[test]
    fn set_path_updates_state() {
        let mut codec = Wcd9375::new(FakeBus::default());
        assert_eq!(codec.playback_path(), None);
        codec.set_playback_path(PlaybackPath::Headphones).unwrap();
        assert_eq!(codec.playback_path(), Some(PlaybackPath::Headphones));
        codec.set_playback_path(PlaybackPath::Handset).unwrap();
        assert_eq!(codec.playback_path(), Some(PlaybackPath::Handset));
    }

    #[test]
    fn chip_id_reads_two_registers() {
        let bus = FakeBus { id: [0x02, 0x17], ..Default::default() };
        let mut codec = Wcd9375::new(bus);
        assert_eq!(codec.chip_id(), Ok(0x0217));
    }

    #[test]
    fn impedance_classification() {
        assert_eq!(classify_impedance(10), JackType::LineOut);
        assert_eq!(classify_impedance(300), JackType::Headset);
        assert_eq!(classify_impedance(1500), JackType::Headphone);
        assert_eq!(classify_impedance(10_000), JackType::Headphone);
        assert_eq!(classify_button(40), Some(0));
        assert_eq!(classify_button(150), Some(1));
        assert_eq!(classify_button(400), Some(2));
        assert_eq!(classify_button(700), Some(3));
        assert_eq!(classify_button(90), None);
    }

    #[test]
    fn jack_insert_is_debounced() {
        let mut m = Mbhc::new();
        assert_eq!(m.update(Some(300), 0), None); // candidate recorded
        assert_eq!(m.update(Some(300), 100), None); // still debouncing
        assert_eq!(m.update(Some(300), 500), Some(JackEvent::Insert(JackType::Headset)));
        assert_eq!(m.jack(), JackType::Headset);
        // repeated identical reading: no event
        assert_eq!(m.update(Some(300), 2000), None);
        // remove is debounced too
        assert_eq!(m.update(None, 2100), None);
        assert_eq!(m.update(None, 2600), Some(JackEvent::Remove));
        assert_eq!(m.jack(), JackType::None);
    }

    #[test]
    fn mic_button_changes_are_reported() {
        let mut m = Mbhc::new();
        m.update(Some(500), 0);
        assert_eq!(m.update(Some(500), 500), Some(JackEvent::Insert(JackType::Headset)));
        // button press (impedance drops into a button window)
        assert_eq!(m.update(Some(150), 1000), None);
        assert_eq!(m.update(Some(150), 1500), Some(JackEvent::MicButton(1)));
        assert_eq!(m.button(), Some(1));
        // button release back to plain headset
        assert_eq!(m.update(Some(500), 2000), None);
        assert_eq!(m.update(Some(500), 2500), Some(JackEvent::Insert(JackType::Headset)));
    }

    #[test]
    fn headphone_without_mic() {
        let mut m = Mbhc::new();
        m.update(Some(4000), 0);
        assert_eq!(m.update(Some(4000), 500), Some(JackEvent::Insert(JackType::Headphone)));
    }
}
