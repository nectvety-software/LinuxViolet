//! Fastboot protocol state machine for QEAF (zero allocation, `no_std`).
//!
//! Design invariants:
//! * Protocol parsing, `download:` buffering and `flash`/`erase` policy are
//!   decoupled from the transport (USB bulk, UART, or unit-test harness).
//! * Reboot / `boot` / `continue` never execute inside `handle_packet`: they
//!   return a deferred [`Action`] so the caller can transmit the `OKAY`
//!   response **before** resetting or jumping.
//! * Partition writes pass BOTH the static QEAF allowlist (never `xbl`, `abl`,
//!   `modem`, `persist`, `userdata`, `misc`, `vbmeta`, etc.) AND the backend's
//!   own `can_flash` capability check. Without a block driver `can_flash`
//!   returns `false` and `flash` answers `FAIL` honestly.

#![cfg_attr(not(test), no_std)]

pub const RESPONSE_SIZE: usize = 64;
pub const MAX_RESPONSES: usize = 32;
pub const COMMAND_MAX: usize = 64;

pub const DEFAULT_ALLOWLIST: &[&str] = &["boot", "recovery", "dtbo", "vendor_boot"];

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FlashError {
    NotSupported,
    OutOfRange,
    InvalidImage,
    VerifyFailed,
    Io,
    PolicyDenied,
}

impl FlashError {
    pub const fn as_str(&self) -> &'static str {
        match self {
            FlashError::NotSupported => "storage driver not implemented",
            FlashError::OutOfRange => "image exceeds partition size",
            FlashError::InvalidImage => "invalid image format",
            FlashError::VerifyFailed => "readback verification failed",
            FlashError::Io => "block I/O error",
            FlashError::PolicyDenied => "partition denied by policy",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RebootTarget {
    Normal,
    Bootloader,
    Recovery,
    Fastboot,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Action {
    None,
    Reboot(RebootTarget),
    BootRam(usize),
    ContinueBoot,
}

pub trait FlashBackend {
    /// Fill `out` with the value for `name`; return value length.
    fn getvar(&self, name: &str, out: &mut [u8]) -> Option<usize>;
    /// Backend capability + partition existence check.
    fn can_flash(&self, part: &str) -> bool;
    fn flash(&mut self, part: &str, data: &[u8]) -> Result<(), FlashError>;
    fn erase(&mut self, part: &str) -> Result<(), FlashError>;
}

pub struct ResponseBuf {
    items: [[u8; RESPONSE_SIZE]; MAX_RESPONSES],
    lens: [u8; MAX_RESPONSES],
    count: usize,
}

impl Default for ResponseBuf {
    fn default() -> Self {
        Self::new()
    }
}

impl ResponseBuf {
    pub const fn new() -> Self {
        Self { items: [[0u8; RESPONSE_SIZE]; MAX_RESPONSES], lens: [0u8; MAX_RESPONSES], count: 0 }
    }

    pub fn clear(&mut self) {
        self.count = 0;
    }

    pub fn len(&self) -> usize {
        self.count
    }

    pub fn is_empty(&self) -> bool {
        self.count == 0
    }

    pub fn get(&self, index: usize) -> Option<&[u8]> {
        if index >= self.count { return None; }
        Some(&self.items[index][..self.lens[index] as usize])
    }

    pub fn push_prefixed(&mut self, prefix: &[u8; 4], body: &[u8]) {
        if self.count >= MAX_RESPONSES {
            return;
        }
        let n = body.len().min(RESPONSE_SIZE - 4);
        self.items[self.count] = [0u8; RESPONSE_SIZE];
        self.items[self.count][..4].copy_from_slice(prefix);
        self.items[self.count][4..4 + n].copy_from_slice(&body[..n]);
        self.lens[self.count] = (4 + n) as u8;
        self.count += 1;
    }

    pub fn okay(&mut self) {
        self.push_prefixed(b"OKAY", b"");
    }

    pub fn okay_msg(&mut self, msg: &str) {
        self.push_prefixed(b"OKAY", msg.as_bytes());
    }

    pub fn fail(&mut self, msg: &str) {
        self.push_prefixed(b"FAIL", msg.as_bytes());
    }

    pub fn info(&mut self, msg: &str) {
        self.push_prefixed(b"INFO", msg.as_bytes());
    }

    pub fn data(&mut self, size: usize) {
        let mut hdr = [0u8; 12];
        hdr[..4].copy_from_slice(b"DATA");
        const HEX: &[u8; 16] = b"0123456789abcdef";
        for i in 0..8 {
            let nib = ((size as u32) >> (28 - i * 4)) & 0xf;
            hdr[4 + i] = HEX[nib as usize];
        }
        self.push_prefixed(b"DATA", &hdr[4..]);
    }

    #[cfg(test)]
    fn last_is_okay(&self) -> bool {
        self.count > 0 && &self.items[self.count - 1][..4] == b"OKAY"
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum State {
    Ready,
    Downloading { expected: usize, received: usize },
}

pub struct Fastboot {
    state: State,
    downloaded_len: usize,
    allowlist: &'static [&'static str],
}

impl Default for Fastboot {
    fn default() -> Self {
        Self::new()
    }
}

impl Fastboot {
    pub const fn new() -> Self {
        Self { state: State::Ready, downloaded_len: 0, allowlist: DEFAULT_ALLOWLIST }
    }

    pub fn is_downloading(&self) -> bool {
        matches!(self.state, State::Downloading { .. })
    }

    pub fn downloaded(&self) -> usize {
        self.downloaded_len
    }

    pub fn is_partition_allowed(&self, part: &str) -> bool {
        if part.is_empty() || !part.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_' || c == b'-') {
            return false;
        }
        self.allowlist.iter().any(|p| *p == part)
    }

    /// Feed one USB bulk / transport packet. Returns deferred action (if any).
    pub fn handle_packet(
        &mut self,
        packet: &[u8],
        dl_buf: &mut [u8],
        backend: &mut dyn FlashBackend,
        resp: &mut ResponseBuf,
    ) -> Action {
        resp.clear();
        if let State::Downloading { expected, received } = self.state {
            let remaining = expected.saturating_sub(received);
            if packet.len() > remaining {
                self.state = State::Ready;
                self.downloaded_len = 0;
                resp.fail("download packet exceeds DATA size");
                return Action::None;
            }
            dl_buf[received..received + packet.len()].copy_from_slice(packet);
            let next = received + packet.len();
            if next == expected {
                self.state = State::Ready;
                self.downloaded_len = expected;
                resp.okay();
            } else {
                self.state = State::Downloading { expected, received: next };
            }
            return Action::None;
        }

        if packet.is_empty() || packet.len() > COMMAND_MAX || packet.contains(&0) {
            resp.fail("invalid command");
            return Action::None;
        }
        let cmd = match core::str::from_utf8(packet) {
            Ok(c) => c,
            Err(_) => {
                resp.fail("command is not UTF-8");
                return Action::None;
            }
        };

        if let Some(var) = cmd.strip_prefix("getvar:") {
            self.cmd_getvar(var, dl_buf, backend, resp);
            return Action::None;
        }
        if let Some(hex) = cmd.strip_prefix("download:") {
            self.cmd_download(hex, dl_buf.len(), resp);
            return Action::None;
        }
        if let Some(part) = cmd.strip_prefix("flash:") {
            self.cmd_flash_or_erase(part, dl_buf, backend, resp, false);
            return Action::None;
        }
        if let Some(part) = cmd.strip_prefix("erase:") {
            self.cmd_flash_or_erase(part, dl_buf, backend, resp, true);
            return Action::None;
        }

        match cmd {
            "boot" => {
                if self.downloaded_len == 0 {
                    resp.fail("no image downloaded");
                    Action::None
                } else {
                    resp.okay();
                    Action::BootRam(self.downloaded_len)
                }
            }
            "continue" => {
                resp.okay();
                Action::ContinueBoot
            }
            "reboot" => {
                resp.okay();
                Action::Reboot(RebootTarget::Normal)
            }
            "reboot-bootloader" => {
                resp.okay();
                Action::Reboot(RebootTarget::Bootloader)
            }
            "reboot-recovery" => {
                resp.okay();
                Action::Reboot(RebootTarget::Recovery)
            }
            "reboot-fastboot" => {
                resp.okay();
                Action::Reboot(RebootTarget::Fastboot)
            }
            "oem device-info" => {
                resp.info("Device tampered: false");
                resp.info("Device unlocked: false");
                resp.info("Secure boot: Qualcomm Secure Boot enforces signed XBL/ABL");
                resp.info("QEAF flash policy: allowlist boot/recovery/dtbo/vendor_boot only");
                resp.okay();
                Action::None
            }
            "flashing get_unlock_ability" => {
                resp.okay_msg("0");
                Action::None
            }
            "flashing unlock" | "flashing unlock_critical" | "flashing lock" => {
                resp.fail("flashing lock/unlock refused by QEAF fastboot");
                Action::None
            }
            _ => {
                resp.fail("unknown command");
                Action::None
            }
        }
    }

    fn cmd_getvar(
        &mut self,
        var: &str,
        dl_buf: &[u8],
        backend: &dyn FlashBackend,
        resp: &mut ResponseBuf,
    ) {
        if var == "all" {
            const VARS: [&str; 8] = [
                "version", "version-bootloader", "product", "serialno",
                "max-download-size", "slot-count", "unlocked", "is-userspace",
            ];
            for name in VARS {
                let mut val = [0u8; RESPONSE_SIZE - 4];
                if let Some(n) = self.lookup_var(name, dl_buf, backend, &mut val) {
                    let lname = name.as_bytes();
                    let ln = lname.len().min(20);
                    let mut body = [0u8; RESPONSE_SIZE - 4];
                    body[..ln].copy_from_slice(&lname[..ln]);
                    body[ln] = b':';
                    body[ln + 1] = b' ';
                    let vn = n.min(body.len() - (ln + 2));
                    body[ln + 2..ln + 2 + vn].copy_from_slice(&val[..vn]);
                    resp.push_prefixed(b"INFO", &body[..ln + 2 + vn]);
                }
            }
            resp.okay();
            return;
        }
        let mut val = [0u8; RESPONSE_SIZE - 4];
        if let Some(n) = self.lookup_var(var, dl_buf, backend, &mut val) {
            let n = n.min(RESPONSE_SIZE - 4);
            // Non-UTF8 backend bytes are filtered to printable ASCII.
            if val[..n].iter().any(|&b| b < 0x20 || b > 0x7e) {
                resp.fail("variable value is not printable");
            } else {
                resp.okay_msg(core::str::from_utf8(&val[..n]).unwrap_or(""));
            }
        } else {
            resp.fail("unknown variable");
        }
    }

    fn lookup_var(
        &self,
        name: &str,
        dl_buf: &[u8],
        backend: &dyn FlashBackend,
        out: &mut [u8],
    ) -> Option<usize> {
        let put = |s: &[u8], out: &mut [u8]| -> usize {
            let n = s.len().min(out.len());
            out[..n].copy_from_slice(&s[..n]);
            n
        };
        match name {
            "version" => return Some(put(b"0.4", out)),
            "version-bootloader" => return Some(put(b"qeaf-fastboot-0.1", out)),
            "product" => return Some(put(b"violet", out)),
            "max-download-size" => {
                let size = dl_buf.len().min(0xffff_ffff) as u32;
                let mut tmp = [0u8; 16];
                let hex = b"0123456789abcdef";
                for i in 0..8 {
                    tmp[i] = hex[((size >> (28 - i * 4)) & 0xf) as usize];
                }
                return Some(put(&tmp[..8], out));
            }
            "unlocked" => return Some(put(b"no", out)),
            _ => {}
        }
        backend.getvar(name, out)
    }

    fn cmd_download(&mut self, hex: &str, capacity: usize, resp: &mut ResponseBuf) {
        if hex.is_empty() || hex.len() > 8 || !hex.bytes().all(|b| b.is_ascii_hexdigit()) {
            resp.fail("invalid download size");
            return;
        }
        let mut size: usize = 0;
        for b in hex.bytes() {
            let d = match b {
                b'0'..=b'9' => (b - b'0') as usize,
                b'a'..=b'f' => (b - b'a' + 10) as usize,
                _ => (b - b'A' + 10) as usize,
            };
            size = (size << 4) | d;
        }
        if size == 0 || size > capacity {
            resp.fail("download size exceeds buffer");
            return;
        }
        self.state = State::Downloading { expected: size, received: 0 };
        self.downloaded_len = 0;
        resp.data(size);
    }

    fn cmd_flash_or_erase(
        &mut self,
        part: &str,
        dl_buf: &mut [u8],
        backend: &mut dyn FlashBackend,
        resp: &mut ResponseBuf,
        erase: bool,
    ) {
        if !self.is_partition_allowed(part) {
            resp.fail("partition denied by QEAF allowlist");
            return;
        }
        if !backend.can_flash(part) {
            resp.fail("storage driver not available for partition");
            return;
        }
        let res = if erase {
            backend.erase(part)
        } else {
            if self.downloaded_len == 0 {
                resp.fail("no image downloaded");
                return;
            }
            backend.flash(part, &dl_buf[..self.downloaded_len])
        };
        match res {
            Ok(()) => resp.okay(),
            Err(e) => resp.fail(e.as_str()),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::vec::Vec;

    #[derive(Default)]
    struct MockBackend {
        flashed: Vec<(String, usize)>,
        erased: Vec<String>,
        allow_storage: bool,
    }

    impl FlashBackend for MockBackend {
        fn getvar(&self, name: &str, out: &mut [u8]) -> Option<usize> {
            match name {
                "serialno" => {
                    let s = b"QEAFTEST01";
                    out[..s.len()].copy_from_slice(s);
                    Some(s.len())
                }
                "slot-count" => {
                    out[..1].copy_from_slice(b"2");
                    Some(1)
                }
                _ => None,
            }
        }
        fn can_flash(&self, _part: &str) -> bool {
            self.allow_storage
        }
        fn flash(&mut self, part: &str, data: &[u8]) -> Result<(), FlashError> {
            self.flashed.push((part.into(), data.len()));
            Ok(())
        }
        fn erase(&mut self, part: &str) -> Result<(), FlashError> {
            self.erased.push(part.into());
            Ok(())
        }
    }

    fn collect<'a>(r: &'a ResponseBuf, n: usize) -> Vec<&'a [u8]> {
        (0..n).map(|i| r.get(i).unwrap()).collect()
    }

    #[test]
    fn download_and_flash_flow() {
        let mut fb = Fastboot::new();
        let mut buf = [0u8; 4096];
        let mut r = ResponseBuf::new();
        let mut b = MockBackend { allow_storage: true, ..Default::default() };

        // Cannot flash without download.
        let a = fb.handle_packet(b"flash:boot", &mut buf, &mut b, &mut r);
        assert_eq!(a, Action::None);
        assert_eq!(&r.get(0).unwrap()[..4], b"FAIL");

        // Start 10-byte download in two chunks.
        fb.handle_packet(b"download:0000000a", &mut buf, &mut b, &mut r);
        assert_eq!(r.get(0).unwrap(), b"DATA0000000a");
        assert!(fb.is_downloading());
        fb.handle_packet(b"12345", &mut buf, &mut b, &mut r);
        assert!(r.is_empty());
        assert!(fb.is_downloading());
        fb.handle_packet(b"67890", &mut buf, &mut b, &mut r);
        assert_eq!(r.get(0).unwrap(), b"OKAY");
        assert_eq!(fb.downloaded(), 10);

        fb.handle_packet(b"flash:boot", &mut buf, &mut b, &mut r);
        assert_eq!(r.get(0).unwrap(), b"OKAY");
        assert_eq!(b.flashed, vec![("boot".into(), 10)]);
    }

    #[test]
    fn secure_partitions_and_unverified_storage_are_blocked() {
        let mut fb = Fastboot::new();
        let mut buf = [0u8; 1024];
        let mut r = ResponseBuf::new();
        let mut b = MockBackend { allow_storage: true, ..Default::default() };
        fb.handle_packet(b"download:4", &mut buf, &mut b, &mut r);
        fb.handle_packet(b"abcd", &mut buf, &mut b, &mut r);
        for part in ["xbl", "abl", "xbl_ab", "modem", "persist", "userdata", "misc", "vbmeta"] {
            let cmd = std::format!("flash:{}", part);
            fb.handle_packet(cmd.as_bytes(), &mut buf, &mut b, &mut r);
            assert_eq!(&r.get(0).unwrap()[..4], b"FAIL", "{}", part);
            let ec = std::format!("erase:{}", part);
            fb.handle_packet(ec.as_bytes(), &mut buf, &mut b, &mut r);
            assert_eq!(&r.get(0).unwrap()[..4], b"FAIL", "erase {}", part);
        }
        assert!(b.flashed.is_empty() && b.erased.is_empty());

        // Even allowed partition fails honestly when block storage is missing.
        b.allow_storage = false;
        fb.handle_packet(b"flash:boot", &mut buf, &mut b, &mut r);
        assert_eq!(&r.get(0).unwrap()[..4], b"FAIL");
        assert!(r.get(0).unwrap().windows(18).any(|w| w == b"storage driver not"));
    }

    #[test]
    fn overflow_resets_download_state_and_reboot_is_deferred() {
        let mut fb = Fastboot::new();
        let mut buf = [0u8; 64];
        let mut r = ResponseBuf::new();
        let mut b = MockBackend::default();

        fb.handle_packet(b"download:00000004", &mut buf, &mut b, &mut r);
        fb.handle_packet(b"123456", &mut buf, &mut b, &mut r);
        assert_eq!(&r.get(0).unwrap()[..4], b"FAIL");
        assert!(!fb.is_downloading());

        let a = fb.handle_packet(b"reboot-bootloader", &mut buf, &mut b, &mut r);
        assert_eq!(r.get(0).unwrap(), b"OKAY");
        assert_eq!(a, Action::Reboot(RebootTarget::Bootloader));

        // Unlock must never succeed.
        fb.handle_packet(b"flashing unlock", &mut buf, &mut b, &mut r);
        assert_eq!(&r.get(0).unwrap()[..4], b"FAIL");
    }

    #[test]
    fn getvar_all_and_oem_device_info_terminate_with_okay() {
        let mut fb = Fastboot::new();
        let mut buf = [0u8; 512];
        let mut r = ResponseBuf::new();
        let mut b = MockBackend { allow_storage: false, ..Default::default() };
        fb.handle_packet(b"getvar:all", &mut buf, &mut b, &mut r);
        assert!(r.len() >= 3);
        assert!(r.last_is_okay());
        assert_eq!(collect(&r, r.len()).len(), r.len());

        fb.handle_packet(b"oem device-info", &mut buf, &mut b, &mut r);
        assert!(r.last_is_okay());
        fb.handle_packet(b"getvar:serialno", &mut buf, &mut b, &mut r);
        assert_eq!(r.get(0).unwrap(), b"OKAYQEAFTEST01");
        fb.handle_packet(b"getvar:max-download-size", &mut buf, &mut b, &mut r);
        assert_eq!(r.get(0).unwrap(), b"OKAY00000200");
    }
}
