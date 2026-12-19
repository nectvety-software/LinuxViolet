//! Permission bits used by the native package manager and service manager.
//!
//! These mirror the QEAF manifest permission names (`qeaf_native_abi.h` in
//! VQEAFEngine) without depending on the C header. Keep the names in sync;
//! `ui.overlay` is the ABI v10 addition.

pub const UI_DISPLAY: u32 = 1 << 0;
pub const STORAGE_READ: u32 = 1 << 1;
pub const STORAGE_WRITE_APP: u32 = 1 << 2;
pub const INPUT_RECEIVE: u32 = 1 << 3;
pub const MEDIA_READ: u32 = 1 << 4;
pub const NET_INTERNET: u32 = 1 << 5;
pub const UI_OVERLAY: u32 = 1 << 6;

pub const KNOWN: &[(&str, u32)] = &[
    ("ui.display", UI_DISPLAY),
    ("storage.read", STORAGE_READ),
    ("storage.write.app", STORAGE_WRITE_APP),
    ("input.receive", INPUT_RECEIVE),
    ("media.read", MEDIA_READ),
    ("net.internet", NET_INTERNET),
    ("ui.overlay", UI_OVERLAY),
];

pub fn bit_for(name: &str) -> Option<u32> {
    KNOWN.iter().find(|(n, _)| *n == name).map(|(_, b)| *b)
}

/// Turns manifest permission names into a mask, rejecting unknown names
/// instead of silently dropping them.
pub fn parse_mask(names: &[&str]) -> Result<u32, String> {
    let mut mask = 0;
    for name in names {
        match bit_for(name) {
            Some(bit) => mask |= bit,
            None => return Err(format!("unknown permission: {name}")),
        }
    }
    Ok(mask)
}

pub fn describe(mask: u32) -> Vec<&'static str> {
    KNOWN
        .iter()
        .filter(|(_, b)| mask & *b != 0)
        .map(|(n, _)| *n)
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bits_are_stable_and_unique() {
        let mut seen = Vec::new();
        for (name, bit) in KNOWN {
            assert!(*bit != 0, "{name}");
            assert!(!seen.contains(bit), "{name} reuses a bit");
            seen.push(*bit);
        }
        assert_eq!(bit_for("ui.overlay"), Some(UI_OVERLAY));
    }

    #[test]
    fn masks_roundtrip() {
        let m = parse_mask(&["ui.display", "ui.overlay"]).unwrap();
        assert_eq!(m, UI_DISPLAY | UI_OVERLAY);
        assert_eq!(describe(m), vec!["ui.display", "ui.overlay"]);
        assert!(parse_mask(&["not.a.permission"]).is_err());
    }
}
