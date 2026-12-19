//! Firmware inventory for violet: what the device needs, where it lives on
//! the stock layout and which hardware block consumes it.
//!
//! Sources are the stock firmware partition dump and the LineageOS vendor
//! tree (`lineageos-src/vendor/xiaomi/violet`).

/// Where a firmware file comes from on the stock device.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FirmwareSource {
    /// `/vendor/firmware_mnt/image` - the "modem" partition, also carrying
    /// ADSP/CDSP/WLAN images.
    FirmwareImage,
    /// `/vendor/firmware` - files shipped in the system image.
    VendorFirmware,
}

/// One firmware file.
#[derive(Debug, Clone, Copy)]
pub struct FirmwareEntry {
    /// File name as referenced by the driver.
    pub name: &'static str,
    pub source: FirmwareSource,
    /// Whether the subsystem cannot work without it.
    pub required: bool,
    /// Hardware block it drives.
    pub purpose: &'static str,
}

const fn e(
    name: &'static str,
    source: FirmwareSource,
    required: bool,
    purpose: &'static str,
) -> FirmwareEntry {
    FirmwareEntry { name, source, required, purpose }
}

/// Every firmware file the violet drivers reference.
pub const VIOLET_FIRMWARE: &[FirmwareEntry] = &[
    e("adsp.mdt", FirmwareSource::FirmwareImage, true, "ADSP image (audio, sensors)"),
    e("cdsp.mdt", FirmwareSource::FirmwareImage, false, "CDSP image (compute DSP)"),
    e("modem.mdt", FirmwareSource::FirmwareImage, true, "Modem/baseband image"),
    e("wlanmdsp.mbn", FirmwareSource::FirmwareImage, true, "WCN3990 Wi-Fi firmware (ELF32)"),
    e("bdwlan.bin", FirmwareSource::FirmwareImage, true, "WCN3990 board data (calibration)"),
    e("a612_zap.mdt", FirmwareSource::VendorFirmware, true, "Adreno 612 zap shader (TZ-signed)"),
    e("a612_rgmu.bin", FirmwareSource::VendorFirmware, true, "Adreno 612 RGMU firmware"),
    e("a630_sqe.fw", FirmwareSource::VendorFirmware, true, "Adreno SQE microcode"),
    e("tas2563_uCDSP.bin", FirmwareSource::VendorFirmware, false, "TAS2563 speaker amp DSP"),
    e("ipa_fws.mdt", FirmwareSource::VendorFirmware, false, "IPA firmware"),
    e("CAMERA_ICP.elf", FirmwareSource::VendorFirmware, false, "Camera ICP firmware"),
];

/// Look up a firmware entry by exact name.
pub fn find(name: &str) -> Option<&'static FirmwareEntry> {
    VIOLET_FIRMWARE.iter().find(|e| e.name == name)
}

/// All entries that must be present for a functional device.
pub fn required() -> impl Iterator<Item = &'static FirmwareEntry> {
    VIOLET_FIRMWARE.iter().filter(|e| e.required)
}

/// Path prefix for a source, as the stock image mounts it.
pub const fn mount_point(source: FirmwareSource) -> &'static str {
    match source {
        FirmwareSource::FirmwareImage => "/vendor/firmware_mnt/image",
        FirmwareSource::VendorFirmware => "/vendor/firmware",
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_are_unique() {
        for (i, a) in VIOLET_FIRMWARE.iter().enumerate() {
            for b in &VIOLET_FIRMWARE[i + 1..] {
                assert_ne!(a.name, b.name);
            }
        }
    }

    #[test]
    fn lookup_works() {
        assert_eq!(find("adsp.mdt").map(|e| e.required), Some(true));
        assert_eq!(find("bdwlan.bin").map(|e| e.source), Some(FirmwareSource::FirmwareImage));
        assert!(find("nope.bin").is_none());
    }

    #[test]
    fn wifi_needs_its_firmware_and_board_data() {
        assert!(required().any(|e| e.name == "wlanmdsp.mbn"));
        assert!(required().any(|e| e.name == "bdwlan.bin"));
    }

    #[test]
    fn mount_points() {
        assert_eq!(mount_point(FirmwareSource::FirmwareImage), "/vendor/firmware_mnt/image");
        assert_eq!(mount_point(FirmwareSource::VendorFirmware), "/vendor/firmware");
    }
}
