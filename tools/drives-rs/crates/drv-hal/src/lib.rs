//! Board integration for the Redmi Note 7 Pro: every driver of the stack
//! assembled behind one HAL surface.
//!
//! The HAL is a static registry (no allocator): each feature is registered
//! once with the driver that serves it, and the boot sequence asks the
//! registry what exists instead of probing blindly.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::{Error, Result};
use drv_soc::Platform;

/// Everything the user can interact with, one entry per ported subsystem.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Feature {
    Screen,
    Touch,
    Gpu,
    Charger,
    Battery,
    Usb,
    Storage,
    Sensors,
    Rotation,
    Flashlight,
    PowerKey,
    VolumeKey,
    Bluetooth,
    Wifi,
    Haptics,
    Audio,
    Camera,
    DeepSleep,
    Gps,
    Infrared,
    Headset,
    Calls,
    Sms,
    MobileData,
    CpuFrequency,
    Fingerprint,
    FmRadio,
}

impl Feature {
    pub const COUNT: usize = 27;

    pub const ALL: [Feature; Self::COUNT] = [
        Feature::Screen,
        Feature::Touch,
        Feature::Gpu,
        Feature::Charger,
        Feature::Battery,
        Feature::Usb,
        Feature::Storage,
        Feature::Sensors,
        Feature::Rotation,
        Feature::Flashlight,
        Feature::PowerKey,
        Feature::VolumeKey,
        Feature::Bluetooth,
        Feature::Wifi,
        Feature::Haptics,
        Feature::Audio,
        Feature::Camera,
        Feature::DeepSleep,
        Feature::Gps,
        Feature::Infrared,
        Feature::Headset,
        Feature::Calls,
        Feature::Sms,
        Feature::MobileData,
        Feature::CpuFrequency,
        Feature::Fingerprint,
        Feature::FmRadio,
    ];

    pub const fn index(self) -> usize {
        self as usize
    }

    pub const fn name(self) -> &'static str {
        match self {
            Feature::Screen => "screen",
            Feature::Touch => "touch",
            Feature::Gpu => "gpu",
            Feature::Charger => "charger",
            Feature::Battery => "battery",
            Feature::Usb => "usb",
            Feature::Storage => "storage",
            Feature::Sensors => "sensors",
            Feature::Rotation => "rotation",
            Feature::Flashlight => "flashlight",
            Feature::PowerKey => "power-key",
            Feature::VolumeKey => "volume-keys",
            Feature::Bluetooth => "bluetooth",
            Feature::Wifi => "wifi",
            Feature::Haptics => "haptics",
            Feature::Audio => "audio",
            Feature::Camera => "camera",
            Feature::DeepSleep => "deep-sleep",
            Feature::Gps => "gps",
            Feature::Infrared => "infrared",
            Feature::Headset => "headset",
            Feature::Calls => "calls",
            Feature::Sms => "sms",
            Feature::MobileData => "mobile-data",
            Feature::CpuFrequency => "cpu-frequency",
            Feature::Fingerprint => "fingerprint",
            Feature::FmRadio => "fm-radio",
        }
    }
}

/// Boot stages in dependency order.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum InitStage {
    EarlyClock,
    Storage,
    Display,
    Touch,
    Input,
    Power,
    Usb,
    Connectivity,
    Audio,
    Camera,
    Location,
    Telephony,
    Biometrics,
    Infrared,
    Late,
}

/// The stages the board runs, in order.
pub const INIT_ORDER: [InitStage; 15] = [
    InitStage::EarlyClock,
    InitStage::Storage,
    InitStage::Display,
    InitStage::Touch,
    InitStage::Input,
    InitStage::Power,
    InitStage::Usb,
    InitStage::Connectivity,
    InitStage::Audio,
    InitStage::Camera,
    InitStage::Location,
    InitStage::Telephony,
    InitStage::Biometrics,
    InitStage::Infrared,
    InitStage::Late,
];

/// Which boot stage a feature is brought up in.
pub const fn stage_of(feature: Feature) -> InitStage {
    match feature {
        Feature::Gpu | Feature::CpuFrequency => InitStage::EarlyClock,
        Feature::Storage => InitStage::Storage,
        Feature::Screen => InitStage::Display,
        Feature::Touch => InitStage::Touch,
        Feature::PowerKey | Feature::VolumeKey => InitStage::Input,
        Feature::Charger | Feature::Battery | Feature::DeepSleep | Feature::Flashlight
        | Feature::Haptics => InitStage::Power,
        Feature::Usb => InitStage::Usb,
        Feature::Bluetooth | Feature::Wifi | Feature::FmRadio => InitStage::Connectivity,
        Feature::Audio | Feature::Headset => InitStage::Audio,
        Feature::Camera => InitStage::Camera,
        Feature::Gps => InitStage::Location,
        Feature::Calls | Feature::Sms | Feature::MobileData => InitStage::Telephony,
        Feature::Fingerprint => InitStage::Biometrics,
        Feature::Infrared => InitStage::Infrared,
        Feature::Sensors | Feature::Rotation => InitStage::Late,
    }
}

/// Status of one feature.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FeatureStatus {
    /// The driver is present and initialised.
    Ready(&'static str),
    /// The driver exists but the hardware was not found.
    Absent(&'static str),
    /// Not yet registered.
    Unknown,
}

/// A fixed-size registry mapping features to drivers.
#[derive(Debug, Clone)]
pub struct Registry {
    entries: [Option<&'static str>; Feature::COUNT],
}

impl Registry {
    pub const fn new() -> Self {
        Self { entries: [None; Feature::COUNT] }
    }

    /// Register the driver that serves a feature.
    pub fn register(&mut self, feature: Feature, driver: &'static str) -> Result<()> {
        if driver.is_empty() {
            return Err(Error::InvalidArgument);
        }
        let slot = &mut self.entries[feature.index()];
        if slot.is_some() {
            return Err(Error::Busy);
        }
        *slot = Some(driver);
        Ok(())
    }

    pub fn status(&self, feature: Feature) -> FeatureStatus {
        match self.entries[feature.index()] {
            Some(d) => FeatureStatus::Ready(d),
            None => FeatureStatus::Unknown,
        }
    }

    pub fn is_ready(&self, feature: Feature) -> bool {
        matches!(self.status(feature), FeatureStatus::Ready(_))
    }

    pub fn count_ready(&self) -> usize {
        self.entries.iter().filter(|e| e.is_some()).count()
    }

    /// Write a `feature: driver` table into `out`, returning the byte count.
    pub fn describe(&self, out: &mut [u8]) -> Result<usize> {
        let mut n = 0;
        for feature in Feature::ALL {
            let driver = match self.entries[feature.index()] {
                Some(d) => d,
                None => "-",
            };
            for part in [feature.name(), ": ", driver, "\n"] {
                let bytes = part.as_bytes();
                if n + bytes.len() > out.len() {
                    return Err(Error::Overflow);
                }
                out[n..n + bytes.len()].copy_from_slice(bytes);
                n += bytes.len();
            }
        }
        Ok(n)
    }
}

impl Default for Registry {
    fn default() -> Self {
        Self::new()
    }
}

/// The board: platform identity plus the driver registry.
#[derive(Debug, Clone)]
pub struct Board {
    platform: Platform,
    registry: Registry,
}

impl Board {
    pub const fn new(platform: Platform) -> Self {
        Self { platform, registry: Registry::new() }
    }

    pub const fn platform(&self) -> Platform {
        self.platform
    }

    pub fn registry(&self) -> &Registry {
        &self.registry
    }

    pub fn registry_mut(&mut self) -> &mut Registry {
        &mut self.registry
    }
}

/// The complete violet registry: feature -> serving driver.
pub fn violet_registry() -> Result<Registry> {
    let mut r = Registry::new();
    for (feature, driver) in [
        (Feature::Screen, "drv-display::dsi+panel_nt36672a+wled"),
        (Feature::Touch, "drv-touch::nt36672a"),
        (Feature::Gpu, "drv-gpu::a612"),
        (Feature::Charger, "drv-power::smb5"),
        (Feature::Battery, "drv-power::battery"),
        (Feature::Usb, "drv-usb::dwc3+qusb2"),
        (Feature::Storage, "drv-storage::sdhci-emmc"),
        (Feature::Sensors, "drv-sensors::ssc"),
        (Feature::Rotation, "drv-sensors::rotation"),
        (Feature::Flashlight, "drv-power::flash-led"),
        (Feature::PowerKey, "drv-power::pon"),
        (Feature::VolumeKey, "drv-power::pon+pm6150l-gpio"),
        (Feature::Bluetooth, "drv-wireless::wcn3990-bt"),
        (Feature::Wifi, "drv-wireless::wcn3990-wifi"),
        (Feature::Haptics, "drv-power::qpnp-vibrator-ldo"),
        (Feature::Audio, "drv-audio::lpass+swr"),
        (Feature::Camera, "drv-camera::cci+csiphy"),
        (Feature::DeepSleep, "drv-power::rpmh+pdc"),
        (Feature::Gps, "drv-gnss::qmi-loc+nmea"),
        (Feature::Infrared, "drv-ir::lpg-carrier"),
        (Feature::Headset, "drv-audio::mbhc"),
        (Feature::Calls, "drv-telephony::voice"),
        (Feature::Sms, "drv-telephony::sms"),
        (Feature::MobileData, "drv-telephony::wds"),
        (Feature::CpuFrequency, "drv-cpufreq::osm"),
        (Feature::Fingerprint, "drv-fingerprint::tz-hal"),
        (Feature::FmRadio, "drv-wireless::fm"),
    ] {
        r.register(feature, driver)?;
    }
    Ok(r)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_feature_has_a_driver() {
        let r = violet_registry().unwrap();
        assert_eq!(r.count_ready(), Feature::COUNT);
        for f in Feature::ALL {
            assert!(r.is_ready(f), "{f:?} not registered");
        }
        assert_eq!(r.status(Feature::Wifi), FeatureStatus::Ready("drv-wireless::wcn3990-wifi"));
    }

    #[test]
    fn features_are_complete_and_unique() {
        assert_eq!(Feature::ALL.len(), Feature::COUNT);
        for (i, f) in Feature::ALL.iter().enumerate() {
            assert_eq!(f.index(), i);
            assert!(!f.name().is_empty());
            for g in &Feature::ALL[i + 1..] {
                assert_ne!(f, g);
                assert_ne!(f.name(), g.name());
            }
        }
    }

    #[test]
    fn double_registration_is_rejected() {
        let mut r = Registry::new();
        r.register(Feature::Screen, "a").unwrap();
        assert_eq!(r.register(Feature::Screen, "b"), Err(Error::Busy));
        assert_eq!(r.register(Feature::Touch, ""), Err(Error::InvalidArgument));
        assert_eq!(r.status(Feature::Touch), FeatureStatus::Unknown);
        assert_eq!(r.count_ready(), 1);
    }

    #[test]
    fn describe_fits_and_lists_everything() {
        let r = violet_registry().unwrap();
        let mut buf = [0u8; 2048];
        let n = r.describe(&mut buf).unwrap();
        let text = std::str::from_utf8(&buf[..n]).unwrap();
        for f in Feature::ALL {
            assert!(text.contains(f.name()), "missing {}", f.name());
        }
        assert_eq!(text.lines().count(), Feature::COUNT);
        // too small a buffer is an error, not a truncation
        let mut tiny = [0u8; 4];
        assert_eq!(r.describe(&mut tiny), Err(Error::Overflow));
    }

    #[test]
    fn init_order_covers_every_stage_in_dependency_order() {
        use InitStage::*;
        for pair in [EarlyClock, Storage, Display, Touch, Power, Usb, Connectivity, Audio, Camera, Location, Telephony, Biometrics, Infrared, Late].windows(2) {
            let a = INIT_ORDER.iter().position(|s| *s == pair[0]).unwrap();
            let b = INIT_ORDER.iter().position(|s| *s == pair[1]).unwrap();
            assert!(a < b, "{:?} must come before {:?}", pair[0], pair[1]);
        }
        for f in Feature::ALL {
            assert!(INIT_ORDER.contains(&stage_of(f)), "{f:?}");
        }
        // display before touch, storage before display
        assert!(INIT_ORDER.iter().position(|s| *s == Storage) < INIT_ORDER.iter().position(|s| *s == Display));
        assert!(INIT_ORDER.iter().position(|s| *s == Display) < INIT_ORDER.iter().position(|s| *s == Touch));
    }

    #[test]
    fn board_carries_the_platform() {
        let board = Board::new(drv_soc::VIOLET);
        assert_eq!(board.platform().board, "violet");
        assert_eq!(board.platform().soc, "SM6150");
        assert_eq!(board.registry().count_ready(), 0);
        let mut b = board;
        b.registry_mut().register(Feature::Wifi, "w").unwrap();
        assert!(b.registry().is_ready(Feature::Wifi));
    }
}
