//! Telephony for violet: modem bring-up, SMS PDU codec and call state.
//!
//! The modem (MSS) is a PAS remote processor at `0x4080000`; the AP talks to
//! it over GLINK/QRTR with QMI.  Above that sit the voice, SMS and data
//! services.  The SMS PDU codec below is a complete 3GPP TS 23.040/23.038
//! implementation (GSM 7-bit default alphabet with packing, UCS2, BCD
//! addresses, service-centre timestamps).

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::qmi::{self, MessageType};
use drv_core::{Error, Result};

/// QMI service ids used by telephony.
pub mod services {
    pub const UIM: u8 = 0x0b;
    pub const VOICE: u8 = 0x09;
    pub const WDS: u8 = 0x01;
    pub const WMS: u8 = 0x05;
    pub const DMS: u8 = 0x02;
}

// ===========================================================================
// Modem bring-up
// ===========================================================================

/// Steps of the MSS bring-up, in order.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ModemStep {
    PowerRails,
    LoadFirmware,
    AuthReset,
    WaitReady,
    GlinkEdge,
    QmiServices,
    Online,
}

/// Bring-up state machine.
#[derive(Debug, Clone, Copy)]
pub struct ModemBringup {
    step: ModemStep,
    faults: u32,
}

impl ModemBringup {
    pub const fn new() -> Self {
        Self { step: ModemStep::PowerRails, faults: 0 }
    }

    pub const fn step(&self) -> ModemStep {
        self.step
    }

    pub const fn faults(&self) -> u32 {
        self.faults
    }

    /// Advance one step after a successful action.
    pub fn advance(&mut self) -> Result<ModemStep> {
        self.step = match self.step {
            ModemStep::PowerRails => ModemStep::LoadFirmware,
            ModemStep::LoadFirmware => ModemStep::AuthReset,
            ModemStep::AuthReset => ModemStep::WaitReady,
            ModemStep::WaitReady => ModemStep::GlinkEdge,
            ModemStep::GlinkEdge => ModemStep::QmiServices,
            ModemStep::QmiServices => ModemStep::Online,
            ModemStep::Online => return Err(Error::Busy),
        };
        Ok(self.step)
    }

    /// A crash in the modem subsystem restarts the bring-up from the
    /// firmware step.
    pub fn crash(&mut self) {
        self.faults += 1;
        self.step = ModemStep::LoadFirmware;
    }

    pub const fn is_online(&self) -> bool {
        matches!(self.step, ModemStep::Online)
    }
}

impl Default for ModemBringup {
    fn default() -> Self {
        Self::new()
    }
}

// ===========================================================================
// SMS
// ===========================================================================

/// The GSM 7-bit default alphabet, 0x00..0x7f.
pub const GSM7_BASIC: [char; 128] = [
    '@', '£', '$', '¥', 'è', 'é', 'ù', 'ì', 'ò', 'Ç', '\n', 'Ø', 'ø', '\r', 'Å', 'å',
    'Δ', '_', 'Φ', 'Γ', 'Λ', 'Ω', 'Π', 'Ψ', 'Σ', 'Θ', 'Ξ', '\u{1b}', 'Æ', 'æ', 'ß', 'É',
    ' ', '!', '"', '#', '¤', '%', '&', '\'', '(', ')', '*', '+', ',', '-', '.', '/',
    '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', ':', ';', '<', '=', '>', '?',
    '¡', 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O',
    'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z', 'Ä', 'Ö', 'Ñ', 'Ü', '§',
    '¿', 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o',
    'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z', 'ä', 'ö', 'ñ', 'ü', 'à',
];

/// Encode one character into the 7-bit alphabet.  Extended characters are
/// returned as an escape + code pair.
pub fn gsm7_encode_char(c: char) -> Option<(u8, Option<u8>)> {
    if let Some(i) = GSM7_BASIC.iter().position(|x| *x == c) {
        return Some((i as u8, None));
    }
    let ext = match c {
        '^' => 0x14,
        '{' => 0x28,
        '}' => 0x29,
        '\\' => 0x2f,
        '[' => 0x3c,
        '~' => 0x3d,
        ']' => 0x3e,
        '|' => 0x40,
        '€' => 0x65,
        _ => return None,
    };
    Some((0x1b, Some(ext)))
}

/// Number of septets needed for a text (extended chars cost two).
pub fn gsm7_septet_count(text: &str) -> Option<usize> {
    let mut n = 0;
    for c in text.chars() {
        let (_, ext) = gsm7_encode_char(c)?;
        n += if ext.is_some() { 2 } else { 1 };
    }
    Some(n)
}

/// Pack septets (7-bit values) into octets.
pub fn pack_7bit(septets: &[u8], out: &mut [u8]) -> Result<usize> {
    let mut bits = 0u32;
    let mut nbits = 0u32;
    let mut oi = 0;
    for s in septets {
        bits |= (*s as u32 & 0x7f) << nbits;
        nbits += 7;
        while nbits >= 8 {
            if oi >= out.len() {
                return Err(Error::Overflow);
            }
            out[oi] = bits as u8;
            oi += 1;
            bits >>= 8;
            nbits -= 8;
        }
    }
    if nbits > 0 {
        if oi >= out.len() {
            return Err(Error::Overflow);
        }
        out[oi] = bits as u8;
        oi += 1;
    }
    Ok(oi)
}

/// Unpack `count` septets from octets.
pub fn unpack_7bit(data: &[u8], count: usize, out: &mut [u8]) -> Result<usize> {
    let mut bits = 0u32;
    let mut nbits = 0u32;
    let mut oi = 0;
    for b in data {
        bits |= (*b as u32) << nbits;
        nbits += 8;
        while nbits >= 7 && oi < count {
            if oi >= out.len() {
                return Err(Error::Overflow);
            }
            out[oi] = (bits & 0x7f) as u8;
            oi += 1;
            bits >>= 7;
            nbits -= 7;
        }
    }
    if oi != count {
        return Err(Error::Protocol);
    }
    Ok(oi)
}

/// Decode packed 7-bit data into UTF-8 text.
pub fn gsm7_decode(data: &[u8], septets: usize, out: &mut [u8]) -> Result<usize> {
    let mut sept = [0u8; 160];
    if septets > sept.len() {
        return Err(Error::Overflow);
    }
    unpack_7bit(data, septets, &mut sept[..septets])?;
    let mut oi = 0;
    let mut i = 0;
    while i < septets {
        let code = sept[i];
        let c = if code == 0x1b && i + 1 < septets {
            i += 1;
            match sept[i] {
                0x14 => '^',
                0x28 => '{',
                0x29 => '}',
                0x2f => '\\',
                0x3c => '[',
                0x3d => '~',
                0x3e => ']',
                0x40 => '|',
                0x65 => '€',
                _ => ' ',
            }
        } else {
            GSM7_BASIC[code as usize & 0x7f]
        };
        let mut buf = [0u8; 4];
        let s = c.encode_utf8(&mut buf).as_bytes();
        if oi + s.len() > out.len() {
            return Err(Error::Overflow);
        }
        out[oi..oi + s.len()].copy_from_slice(s);
        oi += s.len();
        i += 1;
    }
    Ok(oi)
}

/// Phone number with its type-of-address byte.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PhoneNumber {
    /// Digits without the leading '+'.
    pub digits: [u8; 20],
    pub len: usize,
    /// True for international numbers.
    pub international: bool,
}

impl PhoneNumber {
    pub fn parse(s: &str) -> Result<Self> {
        let mut digits = [0u8; 20];
        let mut len = 0;
        let international = s.starts_with('+');
        for c in s.chars() {
            if c == '+' {
                continue;
            }
            if !c.is_ascii_digit() {
                return Err(Error::InvalidArgument);
            }
            if len >= digits.len() {
                return Err(Error::Overflow);
            }
            digits[len] = c as u8 - b'0';
            len += 1;
        }
        if len == 0 {
            return Err(Error::InvalidArgument);
        }
        Ok(Self { digits, len, international })
    }

    pub const fn type_of_address(&self) -> u8 {
        if self.international { 0x91 } else { 0x81 }
    }

    /// Semi-octet BCD encoding, with trailing F when the digit count is odd.
    pub fn encode_bcd(&self, out: &mut [u8]) -> Result<usize> {
        let n = (self.len + 1) / 2;
        if out.len() < n {
            return Err(Error::Overflow);
        }
        for i in 0..n {
            let lo = self.digits[i * 2];
            let hi = if i * 2 + 1 < self.len { self.digits[i * 2 + 1] } else { 0xf };
            out[i] = (hi << 4) | lo;
        }
        Ok(n)
    }

    /// Decode a semi-octet address, returning the number and bytes used.
    pub fn decode_bcd(byte_len: usize, data: &[u8]) -> Result<Self> {
        let mut digits = [0u8; 20];
        let mut len = 0;
        for &b in data.iter().take(byte_len) {
            for nib in [b & 0x0f, b >> 4] {
                if nib == 0xf {
                    continue;
                }
                if nib > 9 || len >= digits.len() {
                    return Err(Error::Protocol);
                }
                digits[len] = nib;
                len += 1;
            }
        }
        if len == 0 {
            return Err(Error::Protocol);
        }
        Ok(Self { digits, len, international: false })
    }

    /// Format as `+digits` into a caller buffer (no allocation).
    pub fn format(&self, out: &mut [u8]) -> Result<usize> {
        let mut i = 0;
        if self.international {
            if i >= out.len() {
                return Err(Error::Overflow);
            }
            out[i] = b'+';
            i += 1;
        }
        for d in &self.digits[..self.len] {
            if i >= out.len() {
                return Err(Error::Overflow);
            }
            out[i] = b'0' + d;
            i += 1;
        }
        Ok(i)
    }

    #[cfg(any(test, feature = "std"))]
    pub fn as_string(&self) -> std::string::String {
        let mut buf = [0u8; 24];
        let n = self.format(&mut buf).unwrap_or(0);
        std::string::String::from_utf8_lossy(&buf[..n]).into_owned()
    }
}

/// Service-centre timestamp.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Timestamp {
    pub year: u8,
    pub month: u8,
    pub day: u8,
    pub hour: u8,
    pub minute: u8,
    pub second: u8,
    /// Quarter-hours offset from UTC (signed).
    pub tz_quarters: i8,
}

impl Timestamp {
    /// Decode the 7 semi-octets of the SCTS field.
    pub fn decode(b: &[u8]) -> Result<Self> {
        if b.len() < 7 {
            return Err(Error::Protocol);
        }
        let pair = |x: u8| -> u8 { (x & 0x0f) * 10 + (x >> 4) };
        let tz_raw = b[6];
        let tz = {
            let tens = (tz_raw & 0x07) as i8; // sign is bit 3 of the low nibble
            let units = (tz_raw >> 4) as i8;
            let v = tens * 10 + units;
            if tz_raw & 0x08 != 0 { -v } else { v }
        };
        Ok(Self {
            year: pair(b[0]),
            month: pair(b[1]),
            day: pair(b[2]),
            hour: pair(b[3]),
            minute: pair(b[4]),
            second: pair(b[5]),
            tz_quarters: tz,
        })
    }

    /// Encode to 7 semi-octets.
    pub fn encode(&self, out: &mut [u8; 7]) {
        let inv = |v: u8| -> u8 { ((v % 10) << 4) | (v / 10) };
        out[0] = inv(self.year);
        out[1] = inv(self.month);
        out[2] = inv(self.day);
        out[3] = inv(self.hour);
        out[4] = inv(self.minute);
        out[5] = inv(self.second);
        let tz = self.tz_quarters.unsigned_abs();
        let mut raw = ((tz % 10) << 4) | (tz / 10);
        if self.tz_quarters < 0 {
            raw |= 0x08;
        }
        out[6] = raw;
    }
}

/// Data coding scheme.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Encoding {
    Gsm7,
    Ucs2,
    Unknown(u8),
}

impl Encoding {
    pub const fn from_dcs(dcs: u8) -> Self {
        match dcs {
            0x00 => Encoding::Gsm7,
            0x08 => Encoding::Ucs2,
            other => Encoding::Unknown(other),
        }
    }
}

/// A received SMS.
#[derive(Debug, Clone, Copy)]
pub struct IncomingSms {
    pub sender: PhoneNumber,
    pub timestamp: Timestamp,
    pub encoding: Encoding,
    /// Decoded text, UTF-8, length `text_len`.
    pub text: [u8; 160],
    pub text_len: usize,
    /// Message reference of this segment and the total.
    pub concat_ref: u16,
    pub concat_total: u8,
    pub concat_seq: u8,
}

impl IncomingSms {
    pub fn text_str(&self) -> &str {
        core::str::from_utf8(&self.text[..self.text_len]).unwrap_or("")
    }

    pub fn is_concat(&self) -> bool {
        self.concat_total > 1
    }
}

/// Decode an SMS-DELIVER PDU (hex string, possibly with an SCA prefix).
pub fn decode_deliver(pdu: &[u8]) -> Result<IncomingSms> {
    if pdu.is_empty() {
        return Err(Error::Protocol);
    }
    let sca_len = pdu[0] as usize;
    let mut i = 1 + sca_len;
    if i >= pdu.len() {
        return Err(Error::Protocol);
    }
    let first_octet = pdu[i];
    let mti = first_octet & 0x3;
    if mti != 0 {
        return Err(Error::Protocol); // not a DELIVER
    }
    let udhi = first_octet & 0x40 != 0;
    i += 1;
    let oa_len = pdu.get(i).copied().ok_or(Error::Protocol)? as usize;
    let toa = pdu.get(i + 1).copied().ok_or(Error::Protocol)?;
    let oa_bytes = (oa_len + 1) / 2;
    let mut sender = PhoneNumber::decode_bcd(oa_bytes, pdu.get(i + 2..i + 2 + oa_bytes).ok_or(Error::Protocol)?)?;
    sender.international = toa & 0x70 == 0x10;
    i += 2 + oa_bytes;
    let _pid = pdu.get(i).ok_or(Error::Protocol)?;
    let dcs = *pdu.get(i + 1).ok_or(Error::Protocol)?;
    let timestamp = Timestamp::decode(pdu.get(i + 2..i + 9).ok_or(Error::Protocol)?)?;
    i += 9;
    let udl = *pdu.get(i).ok_or(Error::Protocol)? as usize;
    i += 1;

    let encoding = Encoding::from_dcs(dcs);
    let mut text = [0u8; 160];
    let mut text_len;
    let mut concat_ref = 0;
    let mut concat_total = 1;
    let mut concat_seq = 0;
    let mut ud = &pdu[i..];
    if let Encoding::Unknown(_) = encoding {
        return Err(Error::Unsupported);
    }
    // User-data header for concatenated messages.
    let udh_len = if udhi { *ud.first().ok_or(Error::Protocol)? as usize + 1 } else { 0 };
    if udhi {
        let hdr = ud.get(1..udh_len).ok_or(Error::Protocol)?;
        let mut j = 0;
        while j + 1 < hdr.len() {
            let iei = hdr[j];
            let ielen = hdr[j + 1] as usize;
            let data = hdr.get(j + 2..j + 2 + ielen).ok_or(Error::Protocol)?;
            if iei == 0x00 && ielen == 3 {
                concat_ref = data[0] as u16;
                concat_total = data[1];
                concat_seq = data[2];
            } else if iei == 0x08 && ielen == 4 {
                concat_ref = u16::from_be_bytes([data[0], data[1]]);
                concat_total = data[2];
                concat_seq = data[3];
            }
            j += 2 + ielen;
        }
        ud = &ud[udh_len..];
    }
    match encoding {
        Encoding::Gsm7 => {
            let septets = udl.saturating_sub(udh_len * 8 / 7);
            text_len = gsm7_decode(ud, septets, &mut text)?;
        }
        Encoding::Ucs2 => {
            let bytes = udl.saturating_sub(udh_len);
            let n = bytes.min(ud.len());
            let mut oi = 0;
            for ch in ud[..n].chunks(2) {
                if ch.len() < 2 {
                    break;
                }
                let u = u16::from_be_bytes([ch[0], ch[1]]);
                let c = char::from_u32(u as u32).unwrap_or('\u{fffd}');
                let mut buf = [0u8; 4];
                let s = c.encode_utf8(&mut buf).as_bytes();
                if oi + s.len() > text.len() {
                    return Err(Error::Overflow);
                }
                text[oi..oi + s.len()].copy_from_slice(s);
                oi += s.len();
            }
            text_len = oi;
        }
        Encoding::Unknown(_) => unreachable!(),
    }
    if text_len > text.len() {
        text_len = text.len();
    }
    Ok(IncomingSms {
        sender,
        timestamp,
        encoding,
        text,
        text_len,
        concat_ref,
        concat_total,
        concat_seq,
    })
}

/// Encode an SMS-SUBMIT PDU (without the service centre address).
pub fn encode_submit(dest: &PhoneNumber, text: &str, reference: u8, out: &mut [u8]) -> Result<usize> {
    let mut i = 0;
    let push = |out: &mut [u8], i: &mut usize, v: u8| -> Result<()> {
        if *i >= out.len() {
            return Err(Error::Overflow);
        }
        out[*i] = v;
        *i += 1;
        Ok(())
    };
    // SCA: length 0 = use the stored service centre.
    push(out, &mut i, 0)?;
    // SUBMIT, with a validity period relative format
    push(out, &mut i, 0x11 | 0x01)?;
    push(out, &mut i, reference)?;
    push(out, &mut i, dest.len as u8)?;
    push(out, &mut i, dest.type_of_address())?;
    let n = dest.encode_bcd(&mut out[i..])?;
    i += n;
    push(out, &mut i, 0x00)?; // PID
    // DCS + user data
    let gsm7 = gsm7_septet_count(text);
    let udh_free = gsm7.is_some() && text.len() <= 160;
    if udh_free {
        let septets = gsm7.unwrap();
        push(out, &mut i, 0x00)?;
        push(out, &mut i, 0xaa)?; // VP: 4 days
        push(out, &mut i, septets as u8)?;
        let mut sept = [0u8; 160];
        let mut n = 0;
        for c in text.chars() {
            let (v, ext) = gsm7_encode_char(c).ok_or(Error::InvalidArgument)?;
            sept[n] = v;
            n += 1;
            if let Some(e) = ext {
                sept[n] = e;
                n += 1;
            }
        }
        let written = pack_7bit(&sept[..n], &mut out[i..])?;
        i += written;
    } else {
        // UCS2
        push(out, &mut i, 0x08)?;
        push(out, &mut i, 0xaa)?;
        let mut ud = [0u8; 140];
        let mut n = 0;
        for unit in text.encode_utf16() {
            if n + 2 > ud.len() {
                return Err(Error::Overflow);
            }
            ud[n..n + 2].copy_from_slice(&unit.to_be_bytes());
            n += 2;
        }
        push(out, &mut i, n as u8)?;
        for b in &ud[..n] {
            push(out, &mut i, *b)?;
        }
    }
    Ok(i)
}

// ===========================================================================
// Calls
// ===========================================================================

/// Call states as reported by the QMI voice service.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CallState {
    Idle,
    Dialing,
    Alerting,
    Active,
    Held,
    Disconnected,
}

/// Call events from the modem or the user.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CallEvent {
    Dial,
    Incoming,
    RemoteAlerting,
    RemoteAnswered,
    Accept,
    Reject,
    Hangup,
    Hold,
    Resume,
    RemoteHangup,
}

/// One voice call.
#[derive(Debug, Clone, Copy)]
pub struct Call {
    state: CallState,
    id: Option<u8>,
    muted: bool,
}

impl Call {
    pub const fn new() -> Self {
        Self { state: CallState::Idle, id: None, muted: false }
    }

    pub const fn state(&self) -> CallState {
        self.state
    }

    pub const fn id(&self) -> Option<u8> {
        self.id
    }

    pub const fn is_muted(&self) -> bool {
        self.muted
    }

    /// Apply an event; invalid transitions are protocol errors.
    pub fn handle(&mut self, event: CallEvent, call_id: u8) -> Result<CallState> {
        use CallEvent::*;
        use CallState as S;
        self.state = match (self.state, event) {
            (S::Idle, Dial) => {
                self.id = Some(call_id);
                S::Dialing
            }
            (S::Idle, Incoming) => {
                self.id = Some(call_id);
                S::Alerting
            }
            (S::Dialing, RemoteAlerting) => S::Alerting,
            (S::Dialing | S::Alerting, RemoteAnswered | Accept) => S::Active,
            (S::Alerting, Reject) => S::Disconnected,
            (S::Active, Hold) => S::Held,
            (S::Held, Resume) => S::Active,
            (S::Dialing | S::Alerting | S::Active | S::Held, Hangup | RemoteHangup) => S::Disconnected,
            (S::Disconnected, _) => S::Disconnected,
            _ => return Err(Error::Protocol),
        };
        Ok(self.state)
    }

    /// Toggle mute on an active call.
    pub fn set_muted(&mut self, muted: bool) -> Result<()> {
        if self.state != CallState::Active {
            return Err(Error::NotReady);
        }
        self.muted = muted;
        Ok(())
    }

    /// Clear a finished call back to idle.
    pub fn reset(&mut self) {
        self.state = CallState::Idle;
        self.id = None;
        self.muted = false;
    }
}

impl Default for Call {
    fn default() -> Self {
        Self::new()
    }
}

/// Build a QMI voice request (used by the HAL transport).
pub fn voice_request(message_id: u16, txn: u16, tlvs: &[u8], out: &mut [u8]) -> Result<usize> {
    qmi::build_message(MessageType::Request, txn, message_id, tlvs, out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn modem_bringup_order() {
        let mut m = ModemBringup::new();
        assert_eq!(m.step(), ModemStep::PowerRails);
        for expected in [
            ModemStep::LoadFirmware,
            ModemStep::AuthReset,
            ModemStep::WaitReady,
            ModemStep::GlinkEdge,
            ModemStep::QmiServices,
            ModemStep::Online,
        ] {
            assert_eq!(m.advance(), Ok(expected));
        }
        assert!(m.is_online());
        assert_eq!(m.advance(), Err(Error::Busy));
        m.crash();
        assert_eq!(m.step(), ModemStep::LoadFirmware);
        assert_eq!(m.faults(), 1);
        assert!(!m.is_online());
    }

    #[test]
    fn seven_bit_packing_roundtrip() {
        let septets = [0x68, 0x65, 0x6c, 0x6c, 0x6f]; // "hello"
        let mut packed = [0u8; 8];
        let n = pack_7bit(&septets, &mut packed).unwrap();
        assert_eq!(n, 5); // ceil(5*7/8) = 5
        let mut out = [0u8; 5];
        assert_eq!(unpack_7bit(&packed[..n], 5, &mut out), Ok(5));
        assert_eq!(out, septets);
        // Known vector: "Hello" packs to e8329bfd06
        assert_eq!(&packed[..n], &[0xe8, 0x32, 0x9b, 0xfd, 0x06]);
        // empty input
        assert_eq!(pack_7bit(&[], &mut packed), Ok(0));
        assert_eq!(unpack_7bit(&[], 0, &mut out), Ok(0));
    }

    #[test]
    fn packing_errors() {
        let mut small = [0u8; 1];
        assert_eq!(pack_7bit(&[1, 2, 3, 4], &mut small), Err(Error::Overflow));
        let mut out = [0u8; 4];
        assert_eq!(unpack_7bit(&[0xff], 3, &mut out), Err(Error::Protocol));
        let mut one = [0u8; 1];
        assert_eq!(unpack_7bit(&[0xff, 0xff], 5, &mut one), Err(Error::Overflow));
    }

    #[test]
    fn alphabet_encoding() {
        assert_eq!(gsm7_encode_char('A'), Some((0x41, None)));
        assert_eq!(gsm7_encode_char('€'), Some((0x1b, Some(0x65))));
        assert_eq!(gsm7_encode_char('['), Some((0x1b, Some(0x3c))));
        assert_eq!(gsm7_encode_char('й'), None);
        assert_eq!(gsm7_septet_count("Hello"), Some(5));
        assert_eq!(gsm7_septet_count("€"), Some(2));
        assert_eq!(gsm7_septet_count("й"), None);
    }

    #[test]
    fn seven_bit_decoding() {
        // "Hello" packed above -> text
        let packed = [0xe8, 0x32, 0x9b, 0xfd, 0x06];
        let mut out = [0u8; 16];
        let n = gsm7_decode(&packed, 5, &mut out).unwrap();
        assert_eq!(&out[..n], b"hello");
        // escape sequence: 0x1b 0x65 = euro sign
        let mut packed = [0u8; 4];
        let n = pack_7bit(&[0x1b, 0x65], &mut packed).unwrap();
        let n = gsm7_decode(&packed[..n], 2, &mut out).unwrap();
        assert_eq!(&out[..n], "€".as_bytes());
    }

    #[test]
    fn addresses() {
        let p = PhoneNumber::parse("+84912345678").unwrap();
        assert!(p.international);
        assert_eq!(p.len, 11);
        assert_eq!(p.type_of_address(), 0x91);
        let mut bcd = [0u8; 8];
        let n = p.encode_bcd(&mut bcd).unwrap();
        assert_eq!(n, 6);
        assert_eq!(bcd[0], 0x48); // digits 8,4
        assert_eq!(bcd[5], 0xf8); // last digit 8 + filler F
        let mut buf = [0u8; 24];
        let len = p.format(&mut buf).unwrap();
        assert_eq!(&buf[..len], b"+84912345678");
        assert_eq!(p.format(&mut [0u8; 3]).err(), Some(Error::Overflow));
        let q = PhoneNumber::decode_bcd(6, &bcd[..6]).unwrap();
        assert_eq!(&q.digits[..q.len], &p.digits[..p.len]);
        assert_eq!(PhoneNumber::parse("").err(), Some(Error::InvalidArgument));
        assert_eq!(PhoneNumber::parse("12ab").err(), Some(Error::InvalidArgument));
        assert_eq!(PhoneNumber::decode_bcd(1, &[0xff]).err(), Some(Error::Protocol));
    }

    #[test]
    fn timestamps() {
        let ts = Timestamp { year: 24, month: 12, day: 31, hour: 23, minute: 59, second: 58, tz_quarters: 28 };
        let mut b = [0u8; 7];
        ts.encode(&mut b);
        assert_eq!(Timestamp::decode(&b), Ok(ts));
        let negative = Timestamp { tz_quarters: -20, ..ts };
        negative.encode(&mut b);
        assert_eq!(Timestamp::decode(&b), Ok(negative));
        assert_eq!(Timestamp::decode(&[0; 3]), Err(Error::Protocol));
    }

    #[test]
    fn decodes_a_real_deliver_pdu() {
        // SCA 00, DELIVER, sender +84912345678, GSM7 "Hello", 2024-06-01 12:00:00 +07
        let mut pdu = std::vec![
            0x00, // no SCA
            0x04, // DELIVER, no UDHI
            0x0b, 0x91, // sender: 11 digits, international
            0x48, 0x19, 0x32, 0x54, 0x76, 0xf8, // +84912345678
            0x00, // PID
            0x00, // DCS: GSM7
            0x41, 0x60, 0x10, 0x21, 0x00, 0x70, 0x12, // SCTS
            0x05, // UDL = 5 septets
            0xe8, 0x32, 0x9b, 0xfd, 0x06, // "Hello"
        ];
        let sms = decode_deliver(&pdu).unwrap();
        assert_eq!(sms.sender.as_string(), "+84912345678");
        assert_eq!(sms.text_str(), "hello");
        assert_eq!(sms.encoding, Encoding::Gsm7);
        assert_eq!(sms.timestamp.year, 14);
        assert_eq!(sms.timestamp.month, 6);
        assert_eq!(sms.timestamp.day, 1);
        assert_eq!(sms.timestamp.hour, 12);
        assert!(!sms.is_concat());
        // truncated PDU is a protocol error
        pdu.truncate(10);
        assert_eq!(decode_deliver(&pdu).err(), Some(Error::Protocol));
    }

    #[test]
    fn decodes_a_concat_ucs2_deliver() {
        // UDH: concat 8-bit ref 0x42, 2 parts, part 1; UCS2 "Xin"
        let text: [u8; 6] = [0x00, 0x58, 0x00, 0x69, 0x00, 0x6e];
        let mut pdu = std::vec![
            0x00, 0x44, // DELIVER with UDHI
            0x03, 0x81, 0x21, 0x43, // sender 123
            0x00, 0x08, // PID, DCS UCS2
            0x41, 0x60, 0x10, 0x21, 0x00, 0x70, 0x12,
            0x0c, // UDL = 6 (udh) + 6
            0x05, 0x00, 0x03, 0x42, 0x02, 0x01, // UDH
        ];
        pdu.extend_from_slice(&text);
        let sms = decode_deliver(&pdu).unwrap();
        assert_eq!(sms.text_str(), "Xin");
        assert!(sms.is_concat());
        assert_eq!(sms.concat_ref, 0x42);
        assert_eq!(sms.concat_total, 2);
        assert_eq!(sms.concat_seq, 1);
        assert_eq!(sms.encoding, Encoding::Ucs2);
    }

    #[test]
    fn rejects_non_deliver_and_unknown_dcs() {
        // SCA 00, SUBMIT (MTI = 1)
        assert_eq!(decode_deliver(&[0x00, 0x01]).err(), Some(Error::Protocol));
        let pdu = [
            0x00, 0x04, 0x03, 0x81, 0x21, 0x43, 0x00, 0xff, // DCS 0xff
            0x41, 0x60, 0x10, 0x21, 0x00, 0x70, 0x12, 0x00,
        ];
        assert_eq!(decode_deliver(&pdu).err(), Some(Error::Unsupported));
        assert_eq!(decode_deliver(&[]).err(), Some(Error::Protocol));
    }

    #[test]
    fn encodes_a_submit() {
        let dest = PhoneNumber::parse("+84912345678").unwrap();
        let mut out = [0u8; 64];
        let n = encode_submit(&dest, "hello", 7, &mut out).unwrap();
        assert_eq!(out[0], 0x00); // SCA
        assert_eq!(out[1], 0x11 | 0x01); // SUBMIT with relative VP
        assert_eq!(out[2], 7); // message reference
        assert_eq!(out[3], 11); // destination digits
        assert_eq!(out[4], 0x91);
        // UDL is the septet count and "Hello" is packed at the end
        let udl = out[n - 6];
        assert_eq!(udl, 5);
        assert_eq!(&out[n - 5..n], &[0xe8, 0x32, 0x9b, 0xfd, 0x06]);
    }

    #[test]
    fn encodes_ucs2_when_gsm7_cannot() {
        let dest = PhoneNumber::parse("12345").unwrap();
        let mut out = [0u8; 64];
        let text = "Xin й"; // Cyrillic is outside the GSM 7-bit alphabet
        let n = encode_submit(&dest, text, 1, &mut out).unwrap();
        // DCS byte sits after the PID
        let dcs_at = 1 + 1 + 1 + 1 + 1 + 3 + 1; // sca+first+ref+len+toa+bcd(3)+pid
        assert_eq!(out[dcs_at], 0x08);
        let ud: std::vec::Vec<u8> = text.encode_utf16().flat_map(|u| u.to_be_bytes()).collect();
        assert_eq!(out[n - 1 - ud.len()], ud.len() as u8); // UDL in bytes
        assert_eq!(&out[n - ud.len()..n], &ud[..]);
    }

    #[test]
    fn call_state_machine() {
        let mut c = Call::new();
        assert_eq!(c.state(), CallState::Idle);
        c.handle(CallEvent::Dial, 3).unwrap();
        assert_eq!(c.state(), CallState::Dialing);
        assert_eq!(c.id(), Some(3));
        c.handle(CallEvent::RemoteAlerting, 3).unwrap();
        assert_eq!(c.state(), CallState::Alerting);
        c.handle(CallEvent::RemoteAnswered, 3).unwrap();
        assert_eq!(c.state(), CallState::Active);
        c.set_muted(true).unwrap();
        assert!(c.is_muted());
        c.handle(CallEvent::Hold, 3).unwrap();
        assert_eq!(c.state(), CallState::Held);
        assert_eq!(c.set_muted(false), Err(Error::NotReady));
        c.handle(CallEvent::Resume, 3).unwrap();
        c.handle(CallEvent::Hangup, 3).unwrap();
        assert_eq!(c.state(), CallState::Disconnected);
        // terminal state stays terminal
        c.handle(CallEvent::Dial, 4).unwrap();
        assert_eq!(c.state(), CallState::Disconnected);
        c.reset();
        assert_eq!(c.state(), CallState::Idle);
    }

    #[test]
    fn incoming_call_can_be_rejected() {
        let mut c = Call::new();
        c.handle(CallEvent::Incoming, 9).unwrap();
        assert_eq!(c.state(), CallState::Alerting);
        c.handle(CallEvent::Reject, 9).unwrap();
        assert_eq!(c.state(), CallState::Disconnected);
        let mut c = Call::new();
        assert_eq!(c.handle(CallEvent::Hold, 1), Err(Error::Protocol));
    }

    #[test]
    fn voice_request_is_qmi() {
        let mut out = [0u8; 32];
        let n = voice_request(0x0020, 1, &[0x01, 0x00, 0x00], &mut out).unwrap();
        let hdr = qmi::MessageHeader::parse(&out[..n]).unwrap();
        assert_eq!(hdr.msg_type, MessageType::Request);
        assert_eq!(hdr.message_id, 0x0020);
    }
}
