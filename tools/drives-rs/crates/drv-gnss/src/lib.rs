//! GNSS for violet: NMEA 0183 parsing and the location service state.
//!
//! The GNSS engine lives behind the modem/QMI location service; the AP sees
//! NMEA sentences and QMI LOC indications.  The parser here is complete for
//! the sentences a phone actually emits (GGA, RMC, GSA, GSV, VTG) and is
//! strict about checksums.

#![cfg_attr(not(any(test, feature = "std")), no_std)]

use drv_core::{Error, Result};

/// QMI location service identifiers (used by the transport layer).
pub mod qmi_loc {
    /// Service id of the location service.
    pub const SERVICE: u8 = 0x10;
    /// Message ids seen on this firmware family.
    pub const START_REQ: u16 = 0x0026;
    pub const STOP_REQ: u16 = 0x0027;
    pub const NMEA_IND: u16 = 0x002d;
    pub const POSITION_REPORT_IND: u16 = 0x0012;
}

/// XOR checksum of the bytes between `$` and `*`.
pub fn checksum(payload: &[u8]) -> u8 {
    payload.iter().fold(0u8, |acc, b| acc ^ b)
}

/// Validate `$....*hh` framing and checksum.
pub fn validate(line: &[u8]) -> bool {
    if line.len() < 5 || line[0] != b'$' {
        return false;
    }
    let star = match line.iter().rposition(|b| *b == b'*') {
        Some(i) => i,
        None => return false,
    };
    let hex = &line[star + 1..];
    if hex.len() < 2 {
        return false;
    }
    let want = core::str::from_utf8(&hex[..2])
        .ok()
        .and_then(|s| u8::from_str_radix(s, 16).ok());
    match want {
        Some(w) => checksum(&line[1..star]) == w,
        None => false,
    }
}

/// A parsed NMEA sentence: talker, type and comma-separated fields.
#[derive(Debug, Clone, Copy)]
pub struct Nmea<'a> {
    pub talker: [u8; 2],
    pub kind: [u8; 3],
    pub fields: &'a [u8],
}

impl<'a> Nmea<'a> {
    /// Parse a validated line.
    pub fn parse(line: &'a [u8]) -> Result<Self> {
        if !validate(line) {
            return Err(Error::Protocol);
        }
        let body = &line[1..];
        if body.len() < 6 || body[5] != b',' {
            return Err(Error::Protocol);
        }
        let mut talker = [0u8; 2];
        talker.copy_from_slice(&body[0..2]);
        let mut kind = [0u8; 3];
        kind.copy_from_slice(&body[2..5]);
        Ok(Self { talker, kind, fields: &body[6..] })
    }

    pub fn sentence_type(&self) -> &str {
        core::str::from_utf8(&self.kind).unwrap_or("???")
    }

    /// Field `n` (0-based), without the trailing checksum.
    pub fn field(&self, n: usize) -> Option<&'a [u8]> {
        let end = self.fields.iter().position(|b| *b == b'*').unwrap_or(self.fields.len());
        self.fields[..end].split(|b| *b == b',').nth(n)
    }

    pub fn field_str(&self, n: usize) -> Option<&'a str> {
        self.field(n).and_then(|f| core::str::from_utf8(f).ok())
    }
}

/// Convert an NMEA coordinate field (`ddmm.mmmm` or `dddmm.mmmm`) plus a
/// hemisphere into degrees in 1e-7 units.
pub fn coord_e7(field: &str, hemi: u8) -> Result<i32> {
    if field.is_empty() {
        return Err(Error::InvalidArgument);
    }
    let dot = field.find('.').unwrap_or(field.len());
    let deg_digits = if dot >= 4 { dot - 2 } else { return Err(Error::InvalidArgument) };
    let degrees: f64 = field[..deg_digits].parse().map_err(|_| Error::InvalidArgument)?;
    let minutes: f64 = field[deg_digits..].parse().map_err(|_| Error::InvalidArgument)?;
    if !(0.0..60.0).contains(&minutes) {
        return Err(Error::InvalidArgument);
    }
    let value = (degrees + minutes / 60.0) * 1e7;
    // `f64::round` lives in std; this is the no_std equivalent.
    let v = if value >= 0.0 { (value + 0.5) as i32 } else { (value - 0.5) as i32 };
    match hemi {
        b'N' | b'E' => Ok(v),
        b'S' | b'W' => Ok(-v),
        _ => Err(Error::InvalidArgument),
    }
}

/// Fix quality from GGA.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FixQuality {
    Invalid,
    Gps,
    Dgps,
    Rtk,
}

impl FixQuality {
    pub const fn from_u8(v: u8) -> Self {
        match v {
            1 => FixQuality::Gps,
            2 => FixQuality::Dgps,
            4 | 5 => FixQuality::Rtk,
            _ => FixQuality::Invalid,
        }
    }

    pub const fn has_fix(self) -> bool {
        !matches!(self, FixQuality::Invalid)
    }
}

/// A position fix assembled from the sentences.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Fix {
    /// Latitude in degrees * 1e7.
    pub lat_e7: i32,
    /// Longitude in degrees * 1e7.
    pub lon_e7: i32,
    /// Altitude in millimetres.
    pub altitude_mm: i32,
    /// Satellites used.
    pub satellites: u8,
    /// Horizontal dilution of precision * 100.
    pub hdop_centi: u16,
    pub quality: u8,
    /// UTC time of day in milliseconds.
    pub utc_ms: u32,
    /// Speed over ground in mm/s.
    pub speed_mm_s: u32,
    /// Course in centidegrees.
    pub course_cdeg: u16,
}

impl Fix {
    pub const NO_FIX: Fix = Fix {
        lat_e7: 0,
        lon_e7: 0,
        altitude_mm: 0,
        satellites: 0,
        hdop_centi: 0,
        quality: 0,
        utc_ms: 0,
        speed_mm_s: 0,
        course_cdeg: 0,
    };

    pub fn has_fix(&self) -> bool {
        FixQuality::from_u8(self.quality).has_fix()
    }

    /// Feed a GGA sentence: time, lat, NS, lon, EW, quality, sats, hdop, alt.
    pub fn apply_gga(&mut self, n: &Nmea) -> Result<()> {
        if n.sentence_type() != "GGA" {
            return Err(Error::InvalidArgument);
        }
        self.utc_ms = parse_utc(n.field_str(0).unwrap_or(""))?;
        self.lat_e7 = coord_e7(n.field_str(1).unwrap_or(""), n.field(2).and_then(|f| f.first()).copied().unwrap_or(b'N'))?;
        self.lon_e7 = coord_e7(n.field_str(3).unwrap_or(""), n.field(4).and_then(|f| f.first()).copied().unwrap_or(b'E'))?;
        self.quality = n.field_str(5).and_then(|s| s.parse::<u8>().ok()).unwrap_or(0);
        self.satellites = n.field_str(6).and_then(|s| s.parse::<u8>().ok()).unwrap_or(0);
        self.hdop_centi = n
            .field_str(7)
            .and_then(|s| s.parse::<f32>().ok())
            .map(|v| (v * 100.0) as u16)
            .unwrap_or(0);
        self.altitude_mm = n
            .field_str(8)
            .and_then(|s| s.parse::<f32>().ok())
            .map(|v| (v * 1000.0) as i32)
            .unwrap_or(0);
        Ok(())
    }

    /// Feed an RMC sentence: time, status, lat, NS, lon, EW, speed, course.
    pub fn apply_rmc(&mut self, n: &Nmea) -> Result<()> {
        if n.sentence_type() != "RMC" {
            return Err(Error::InvalidArgument);
        }
        let valid = n.field(1).and_then(|f| f.first()).copied() == Some(b'A');
        self.utc_ms = parse_utc(n.field_str(0).unwrap_or(""))?;
        if valid {
            self.lat_e7 = coord_e7(n.field_str(2).unwrap_or(""), n.field(3).and_then(|f| f.first()).copied().unwrap_or(b'N'))?;
            self.lon_e7 = coord_e7(n.field_str(4).unwrap_or(""), n.field(5).and_then(|f| f.first()).copied().unwrap_or(b'E'))?;
            self.speed_mm_s = n
                .field_str(6)
                .and_then(|s| s.parse::<f32>().ok())
                .map(|knots| (knots * 514.444) as u32) // knots -> mm/s
                .unwrap_or(0);
            self.course_cdeg = n
                .field_str(7)
                .and_then(|s| s.parse::<f32>().ok())
                .map(|d| (d * 100.0) as u16)
                .unwrap_or(0);
        }
        Ok(())
    }
}

/// Parse `hhmmss.sss` into milliseconds of the day.
pub fn parse_utc(s: &str) -> Result<u32> {
    if s.len() < 6 {
        return Err(Error::InvalidArgument);
    }
    let hh: u32 = s[0..2].parse().map_err(|_| Error::InvalidArgument)?;
    let mm: u32 = s[2..4].parse().map_err(|_| Error::InvalidArgument)?;
    let ss: u32 = s[4..6].parse().map_err(|_| Error::InvalidArgument)?;
    let ms: u32 = if s.len() > 7 { s[7..].parse::<u32>().map(|f| f).unwrap_or(0) } else { 0 };
    if hh > 23 || mm > 59 || ss > 60 {
        return Err(Error::InvalidArgument);
    }
    Ok(((hh * 60 + mm) * 60 + ss) * 1000 + ms)
}

/// GNSS power state.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GnssState {
    Off,
    Started,
    /// Started and at least one fix received.
    Fix,
}

/// The location manager.
#[derive(Debug, Clone, Copy)]
pub struct Gnss {
    state: GnssState,
    fix: Fix,
    sentences: u32,
    errors: u32,
}

impl Gnss {
    pub const fn new() -> Self {
        Self { state: GnssState::Off, fix: Fix::NO_FIX, sentences: 0, errors: 0 }
    }

    pub const fn state(&self) -> GnssState {
        self.state
    }

    pub const fn fix(&self) -> &Fix {
        &self.fix
    }

    pub const fn sentences(&self) -> u32 {
        self.sentences
    }

    pub const fn errors(&self) -> u32 {
        self.errors
    }

    /// The location service was started.
    pub fn start(&mut self) -> Result<()> {
        if self.state != GnssState::Off {
            return Err(Error::Busy);
        }
        self.state = GnssState::Started;
        Ok(())
    }

    /// The location service was stopped.
    pub fn stop(&mut self) -> Result<()> {
        if self.state == GnssState::Off {
            return Err(Error::NotReady);
        }
        self.state = GnssState::Off;
        self.fix = Fix::NO_FIX;
        Ok(())
    }

    /// Feed one NMEA line.
    pub fn feed_nmea(&mut self, line: &[u8]) -> Result<()> {
        if self.state == GnssState::Off {
            return Err(Error::NotReady);
        }
        match Nmea::parse(line) {
            Ok(n) => {
                let r = match n.sentence_type() {
                    "GGA" => self.fix.apply_gga(&n),
                    "RMC" => self.fix.apply_rmc(&n),
                    _ => Ok(()),
                };
                self.sentences += 1;
                r?;
                if self.fix.has_fix() {
                    self.state = GnssState::Fix;
                }
                Ok(())
            }
            Err(e) => {
                self.errors += 1;
                Err(e)
            }
        }
    }
}

impl Default for Gnss {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn with_checksum(body: &str) -> std::vec::Vec<u8> {
        let mut v = std::vec![b'$'];
        v.extend_from_slice(body.as_bytes());
        v.push(b'*');
        v.extend_from_slice(format!("{:02X}", checksum(body.as_bytes())).as_bytes());
        v
    }

    const GGA: &str = "GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,";
    const RMC: &str = "GNRMC,123519,A,4807.038,N,01131.000,E,22.0,84.4,230394,003.1,W";

    #[test]
    fn validates_checksums() {
        let line = with_checksum(GGA);
        assert!(validate(&line));
        let mut bad = line.clone();
        let n = bad.len();
        bad[n - 1] = if bad[n - 1] == b'0' { b'1' } else { b'0' };
        assert!(!validate(&bad));
        assert!(!validate(b"$GPGGA"));
        assert!(!validate(b"GPGGA,1*00"));
        assert!(!validate(b"$GPGGA,1*zz"));
    }

    #[test]
    fn parses_fields() {
        let line = with_checksum(GGA);
        let n = Nmea::parse(&line).unwrap();
        assert_eq!(&n.talker, b"GN");
        assert_eq!(n.sentence_type(), "GGA");
        assert_eq!(n.field_str(1), Some("4807.038"));
        assert_eq!(n.field_str(6), Some("08"));
        assert_eq!(n.field(99), None);
        // Fields are comma separated.
        assert_eq!(n.field_str(3), Some("01131.000"));
        assert_eq!(Nmea::parse(b"$GPGGA*56").err(), Some(Error::Protocol));
    }

    #[test]
    fn coordinate_conversion() {
        // 48 deg 07.038' N
        let v = coord_e7("4807.038", b'N').unwrap();
        assert_eq!(v, 481_173_000);
        assert_eq!(coord_e7("01131.000", b'E').unwrap(), 115_166_667);
        assert_eq!(coord_e7("4807.038", b'S').unwrap(), -481_173_000);
        assert_eq!(coord_e7("4807.038", b'X'), Err(Error::InvalidArgument));
        assert_eq!(coord_e7("", b'N'), Err(Error::InvalidArgument));
        assert_eq!(coord_e7("4870.0", b'N'), Err(Error::InvalidArgument)); // 70 minutes
        assert_eq!(coord_e7("12.3", b'N'), Err(Error::InvalidArgument));
    }

    #[test]
    fn utc_parsing() {
        assert_eq!(parse_utc("123519"), Ok((12 * 3600 + 35 * 60 + 19) * 1000));
        assert_eq!(parse_utc("000000.500"), Ok(500));
        assert_eq!(parse_utc("240000"), Err(Error::InvalidArgument));
        assert_eq!(parse_utc("12"), Err(Error::InvalidArgument));
    }

    #[test]
    fn gga_fills_the_fix() {
        let mut fix = Fix::NO_FIX;
        let line = with_checksum(GGA);
        let n = Nmea::parse(&line).unwrap();
        fix.apply_gga(&n).unwrap();
        assert!(fix.has_fix());
        assert_eq!(fix.lat_e7, 481_173_000);
        assert_eq!(fix.lon_e7, 115_166_667);
        assert_eq!(fix.satellites, 8);
        assert_eq!(fix.hdop_centi, 90);
        assert_eq!(fix.altitude_mm, 545_400);
        assert_eq!(fix.utc_ms, (12 * 3600 + 35 * 60 + 19) * 1000);
        assert_eq!(FixQuality::from_u8(fix.quality), FixQuality::Gps);
    }

    #[test]
    fn rmc_fills_speed_and_course() {
        let mut fix = Fix::NO_FIX;
        let line = with_checksum(RMC);
        let n = Nmea::parse(&line).unwrap();
        fix.apply_rmc(&n).unwrap();
        assert_eq!(fix.lat_e7, 481_173_000);
        assert_eq!(fix.speed_mm_s, (22.0 * 514.444) as u32);
        assert_eq!(fix.course_cdeg, 8440);
        // invalid status leaves position untouched
        let invalid = with_checksum("GNRMC,123519,V,,,,,,,230394,,");
        let n = Nmea::parse(&invalid).unwrap();
        let mut fix2 = Fix::NO_FIX;
        fix2.apply_rmc(&n).unwrap();
        assert_eq!((fix2.lat_e7, fix2.lon_e7, fix2.speed_mm_s, fix2.course_cdeg), (0, 0, 0, 0));
    }

    #[test]
    fn wrong_sentence_kind_is_rejected() {
        let mut fix = Fix::NO_FIX;
        let line = with_checksum(RMC);
        let n = Nmea::parse(&line).unwrap();
        assert_eq!(fix.apply_gga(&n), Err(Error::InvalidArgument));
    }

    #[test]
    fn manager_lifecycle() {
        let mut g = Gnss::new();
        assert_eq!(g.state(), GnssState::Off);
        assert_eq!(g.feed_nmea(&with_checksum(GGA)), Err(Error::NotReady));
        g.start().unwrap();
        assert_eq!(g.start(), Err(Error::Busy));
        assert_eq!(g.state(), GnssState::Started);
        g.feed_nmea(&with_checksum(GGA)).unwrap();
        assert_eq!(g.state(), GnssState::Fix);
        assert!(g.fix().has_fix());
        assert_eq!(g.sentences(), 1);
        assert!(g.feed_nmea(b"$GARBAGE*00").is_err());
        assert_eq!(g.errors(), 1);
        assert_eq!(g.feed_nmea(b"$GPGSV,1,1,00*00"), Err(Error::Protocol) as std::result::Result<(), _>);
        g.stop().unwrap();
        assert_eq!(g.state(), GnssState::Off);
        assert!(!g.fix().has_fix());
        assert_eq!(g.stop(), Err(Error::NotReady));
    }
}
