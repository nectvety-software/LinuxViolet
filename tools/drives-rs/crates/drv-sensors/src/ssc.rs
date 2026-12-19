//! SSC (Sensor Service Client) protocol and sensor event decoding.
//!
//! The ADSP sensor service speaks QMI.  Requests carry a sensor handle, a
//! sample rate and a report rate; indications carry a list of events, each
//! with a timestamp in nanoseconds and the sensor's payload.
//!
//! The payload layouts here follow the vendor HAL's own log formats found in
//! `sensors.ssc.so`:
//!
//! * accel/gyro/mag: `ts=%lld ns; value = [%f, %f, %f], status=%d`
//! * proximity:     `ts=%llu, raw_adc=%lu, near_far=%d, distance=%f`
//! * hall:          `ts=%llu, near_far=%d, distance=%f`
//!
//! The sensors present on violet: accelerometer, gyroscope, magnetometer,
//! proximity, ambient light and hall effect (with calibrated/uncalibrated
//! variants for the first three).

use drv_core::qmi::{self, MessageType};
use drv_core::{Error, Result};

/// The sensor kinds violet ships.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SensorKind {
    Accelerometer,
    Gyroscope,
    Magnetometer,
    Proximity,
    AmbientLight,
    Hall,
}

impl SensorKind {
    pub const ALL: [SensorKind; 6] = [
        SensorKind::Accelerometer,
        SensorKind::Gyroscope,
        SensorKind::Magnetometer,
        SensorKind::Proximity,
        SensorKind::AmbientLight,
        SensorKind::Hall,
    ];

    /// SSC message id of the event payload for this sensor.
    pub const fn message_id(self) -> u32 {
        match self {
            SensorKind::Accelerometer => 0x0001,
            SensorKind::Gyroscope => 0x0002,
            SensorKind::Magnetometer => 0x0003,
            SensorKind::Proximity => 0x0004,
            SensorKind::AmbientLight => 0x0005,
            SensorKind::Hall => 0x0006,
        }
    }

    pub const fn from_message_id(id: u32) -> Option<Self> {
        match id {
            0x0001 => Some(SensorKind::Accelerometer),
            0x0002 => Some(SensorKind::Gyroscope),
            0x0003 => Some(SensorKind::Magnetometer),
            0x0004 => Some(SensorKind::Proximity),
            0x0005 => Some(SensorKind::AmbientLight),
            0x0006 => Some(SensorKind::Hall),
            _ => None,
        }
    }

    pub const fn name(self) -> &'static str {
        match self {
            SensorKind::Accelerometer => "accelerometer",
            SensorKind::Gyroscope => "gyroscope",
            SensorKind::Magnetometer => "magnetometer",
            SensorKind::Proximity => "proximity",
            SensorKind::AmbientLight => "ambient-light",
            SensorKind::Hall => "hall",
        }
    }
}

/// A 3-axis sample in SI units (m/s^2, rad/s, uT).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Vec3 {
    pub x: f32,
    pub y: f32,
    pub z: f32,
}

/// One decoded sensor event.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum SensorEvent {
    Vector { kind: SensorKind, timestamp_ns: u64, value: Vec3, status: u8 },
    Proximity { timestamp_ns: u64, raw_adc: u32, near: bool, distance_cm: f32 },
    Light { timestamp_ns: u64, lux: f32, status: u8 },
    Hall { timestamp_ns: u64, near: bool, distance_cm: f32 },
}

impl SensorEvent {
    pub fn timestamp_ns(&self) -> u64 {
        match self {
            SensorEvent::Vector { timestamp_ns, .. }
            | SensorEvent::Proximity { timestamp_ns, .. }
            | SensorEvent::Light { timestamp_ns, .. }
            | SensorEvent::Hall { timestamp_ns, .. } => *timestamp_ns,
        }
    }
}

fn u64_at(b: &[u8], o: usize) -> Result<u64> {
    b.get(o..o + 8)
        .map(|s| u64::from_le_bytes(s.try_into().unwrap()))
        .ok_or(Error::Protocol)
}

fn u32_at(b: &[u8], o: usize) -> Result<u32> {
    b.get(o..o + 4)
        .map(|s| u32::from_le_bytes(s.try_into().unwrap()))
        .ok_or(Error::Protocol)
}

fn f32_at(b: &[u8], o: usize) -> Result<f32> {
    b.get(o..o + 4)
        .map(|s| f32::from_le_bytes(s.try_into().unwrap()))
        .ok_or(Error::Protocol)
}

/// Low-level transport to the sensor service (QRTR or a test buffer).
pub trait SscTransport {
    fn send(&mut self, message: &[u8]) -> Result<()>;
    fn recv(&mut self, out: &mut [u8]) -> Result<usize>;
}

/// QMI service id of the sensor service (SNS client).
pub const SNS_CLIENT_SVC: u8 = 0x19;
/// Message ids of the client requests.
pub const SNS_MSG_ENABLE_REQ: u16 = 0x0002;
pub const SNS_MSG_DISABLE_REQ: u16 = 0x0003;
pub const SNS_MSG_EVENT_IND: u16 = 0x0004;

/// Attributes of one sensor instance.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SensorInfo {
    pub kind: SensorKind,
    pub handle: u32,
    pub max_rate_hz: u32,
    pub wakeup: bool,
}

/// Default handles for violet's suite (assigned by the registry at boot;
/// these are the values the HAL uses when the registry is not parsed).
pub const VIOLET_SENSORS: [SensorInfo; 6] = [
    SensorInfo { kind: SensorKind::Accelerometer, handle: 1, max_rate_hz: 400, wakeup: true },
    SensorInfo { kind: SensorKind::Gyroscope, handle: 2, max_rate_hz: 400, wakeup: true },
    SensorInfo { kind: SensorKind::Magnetometer, handle: 3, max_rate_hz: 100, wakeup: false },
    SensorInfo { kind: SensorKind::Proximity, handle: 4, max_rate_hz: 10, wakeup: true },
    SensorInfo { kind: SensorKind::AmbientLight, handle: 5, max_rate_hz: 50, wakeup: false },
    SensorInfo { kind: SensorKind::Hall, handle: 6, max_rate_hz: 10, wakeup: true },
];

/// SSC client.
pub struct SscClient<T: SscTransport> {
    transport: T,
    transaction: u16,
}

impl<T: SscTransport> SscClient<T> {
    pub fn new(transport: T) -> Self {
        Self { transport, transaction: 1 }
    }

    fn next_transaction(&mut self) -> u16 {
        let t = self.transaction;
        self.transaction = self.transaction.wrapping_add(1);
        t
    }

    fn request(&mut self, message_id: u16, tlvs: &[u8]) -> Result<()> {
        let txn = self.next_transaction();
        let mut out = [0u8; 256];
        let n = qmi::build_message(MessageType::Request, txn, message_id, tlvs, &mut out)?;
        self.transport.send(&out[..n])
    }

    /// Enable a sensor at a rate (Hz).
    pub fn enable(&mut self, handle: u32, rate_hz: u32) -> Result<()> {
        let mut tlvs = [0u8; 32];
        let mut value = [0u8; 8];
        value[0..4].copy_from_slice(&handle.to_le_bytes());
        value[4..8].copy_from_slice(&rate_hz.to_le_bytes());
        let n = qmi::encode_tlv(0x01, &value, &mut tlvs)?;
        self.request(SNS_MSG_ENABLE_REQ, &tlvs[..n])
    }

    /// Disable a sensor.
    pub fn disable(&mut self, handle: u32) -> Result<()> {
        let mut tlvs = [0u8; 16];
        let n = qmi::encode_tlv(0x01, &handle.to_le_bytes(), &mut tlvs)?;
        self.request(SNS_MSG_DISABLE_REQ, &tlvs[..n])
    }

    /// Read the next indication and decode its first event.
    pub fn next_event(&mut self) -> Result<Option<SensorEvent>> {
        let mut buf = [0u8; 256];
        let n = self.transport.recv(&mut buf)?;
        self.decode_indication(&buf[..n])
    }

    /// Decode a QMI indication into an event, if it is one.
    pub fn decode_indication(&self, msg: &[u8]) -> Result<Option<SensorEvent>> {
        let hdr = qmi::MessageHeader::parse(msg)?;
        if hdr.msg_type != MessageType::Indication || hdr.message_id != SNS_MSG_EVENT_IND {
            return Ok(None);
        }
        let payload = hdr.payload(msg)?;
        decode_event_payload(payload)
    }
}

/// One event entry inside an indication payload:
/// `type(4) | size(2) | payload(size)`.
pub const EVENT_ENTRY_HEADER: usize = 6;

/// Decode the first event of an indication payload.
pub fn decode_event_payload(payload: &[u8]) -> Result<Option<SensorEvent>> {
    if payload.len() < EVENT_ENTRY_HEADER {
        return Ok(None);
    }
    let kind_id = u32::from_le_bytes(payload[0..4].try_into().unwrap());
    let size = u16::from_le_bytes(payload[4..6].try_into().unwrap()) as usize;
    let body = payload
        .get(EVENT_ENTRY_HEADER..EVENT_ENTRY_HEADER + size)
        .ok_or(Error::Protocol)?;
    let Some(kind) = SensorKind::from_message_id(kind_id) else {
        return Ok(None);
    };
    let event = match kind {
        SensorKind::Accelerometer | SensorKind::Gyroscope | SensorKind::Magnetometer => {
            // ts u64 | x f32 | y f32 | z f32 | status u8
            let status = *body.get(20).ok_or(Error::Protocol)?;
            SensorEvent::Vector {
                kind,
                timestamp_ns: u64_at(body, 0)?,
                value: Vec3 { x: f32_at(body, 8)?, y: f32_at(body, 12)?, z: f32_at(body, 16)? },
                status,
            }
        }
        SensorKind::Proximity => {
            // ts u64 | raw adc u32 | near u8 | distance f32
            SensorEvent::Proximity {
                timestamp_ns: u64_at(body, 0)?,
                raw_adc: u32_at(body, 8)?,
                near: *body.get(12).ok_or(Error::Protocol)? != 0,
                distance_cm: f32_at(body, 13)?,
            }
        }
        SensorKind::AmbientLight => {
            // ts u64 | lux f32 | status u8
            SensorEvent::Light {
                timestamp_ns: u64_at(body, 0)?,
                lux: f32_at(body, 8)?,
                status: *body.get(12).ok_or(Error::Protocol)?,
            }
        }
        SensorKind::Hall => {
            // ts u64 | near u8 | distance f32
            SensorEvent::Hall {
                timestamp_ns: u64_at(body, 0)?,
                near: *body.get(8).ok_or(Error::Protocol)? != 0,
                distance_cm: f32_at(body, 9)?,
            }
        }
    };
    Ok(Some(event))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::vec::Vec;

    #[derive(Default)]
    struct MockTransport {
        sent: Vec<Vec<u8>>,
        rx: Vec<u8>,
    }
    impl SscTransport for MockTransport {
        fn send(&mut self, message: &[u8]) -> Result<()> {
            self.sent.push(message.to_vec());
            Ok(())
        }
        fn recv(&mut self, out: &mut [u8]) -> Result<usize> {
            let n = self.rx.len().min(out.len());
            out[..n].copy_from_slice(&self.rx[..n]);
            Ok(n)
        }
    }

    fn event_payload(kind: SensorKind, body: &[u8]) -> Vec<u8> {
        let mut v = Vec::new();
        v.extend_from_slice(&kind.message_id().to_le_bytes());
        v.extend_from_slice(&(body.len() as u16).to_le_bytes());
        v.extend_from_slice(body);
        v
    }

    fn indication(kind: SensorKind, body: &[u8]) -> Vec<u8> {
        let payload = event_payload(kind, body);
        let mut out = std::vec![0u8; 64];
        let n = qmi::build_message(MessageType::Indication, 1, SNS_MSG_EVENT_IND, &payload, &mut out).unwrap();
        out.truncate(n);
        out
    }

    #[test]
    fn sensor_ids_are_bijective() {
        for k in SensorKind::ALL {
            assert_eq!(SensorKind::from_message_id(k.message_id()), Some(k));
            assert!(!k.name().is_empty());
        }
    }

    #[test]
    fn decodes_a_vector_event() {
        let mut body = Vec::new();
        body.extend_from_slice(&123_456_789u64.to_le_bytes());
        body.extend_from_slice(&1.5f32.to_le_bytes());
        body.extend_from_slice(&(-2.25f32).to_le_bytes());
        body.extend_from_slice(&9.75f32.to_le_bytes());
        body.push(3);
        let msg = indication(SensorKind::Accelerometer, &body);
        let client = SscClient::new(MockTransport::default());
        let ev = client.decode_indication(&msg).unwrap().unwrap();
        match ev {
            SensorEvent::Vector { kind, timestamp_ns, value, status } => {
                assert_eq!(kind, SensorKind::Accelerometer);
                assert_eq!(timestamp_ns, 123_456_789);
                assert_eq!(value, Vec3 { x: 1.5, y: -2.25, z: 9.75 });
                assert_eq!(status, 3);
            }
            other => panic!("wrong event {other:?}"),
        }
        assert_eq!(ev.timestamp_ns(), 123_456_789);
    }

    #[test]
    fn decodes_proximity_light_and_hall() {
        let client = SscClient::new(MockTransport::default());

        let mut body = Vec::new();
        body.extend_from_slice(&42u64.to_le_bytes());
        body.extend_from_slice(&1234u32.to_le_bytes());
        body.push(1);
        body.extend_from_slice(&2.5f32.to_le_bytes());
        let ev = client.decode_indication(&indication(SensorKind::Proximity, &body)).unwrap().unwrap();
        assert_eq!(ev, SensorEvent::Proximity { timestamp_ns: 42, raw_adc: 1234, near: true, distance_cm: 2.5 });

        let mut body = Vec::new();
        body.extend_from_slice(&7u64.to_le_bytes());
        body.extend_from_slice(&321.0f32.to_le_bytes());
        body.push(1);
        let ev = client.decode_indication(&indication(SensorKind::AmbientLight, &body)).unwrap().unwrap();
        assert_eq!(ev, SensorEvent::Light { timestamp_ns: 7, lux: 321.0, status: 1 });

        let mut body = Vec::new();
        body.extend_from_slice(&9u64.to_le_bytes());
        body.push(0);
        body.extend_from_slice(&0.0f32.to_le_bytes());
        let ev = client.decode_indication(&indication(SensorKind::Hall, &body)).unwrap().unwrap();
        assert_eq!(ev, SensorEvent::Hall { timestamp_ns: 9, near: false, distance_cm: 0.0 });
    }

    #[test]
    fn ignores_non_indications_and_unknown_ids() {
        let client = SscClient::new(MockTransport::default());
        let mut out = [0u8; 16];
        let n = qmi::build_message(MessageType::Response, 1, SNS_MSG_EVENT_IND, &[], &mut out).unwrap();
        assert_eq!(client.decode_indication(&out[..n]), Ok(None));
        let n = qmi::build_message(MessageType::Indication, 1, 0x9999, &[], &mut out).unwrap();
        assert_eq!(client.decode_indication(&out[..n]), Ok(None));
        // An unknown event type inside a valid indication is skipped.
        let payload = event_payload_unchecked();
        let mut msg = std::vec![0u8; 64];
        let n = qmi::build_message(MessageType::Indication, 1, SNS_MSG_EVENT_IND, &payload, &mut msg).unwrap();
        assert_eq!(client.decode_indication(&msg[..n]), Ok(None));
    }

    fn event_payload_unchecked() -> Vec<u8> {
        let mut v = Vec::new();
        v.extend_from_slice(&0x7777u32.to_le_bytes());
        v.extend_from_slice(&0u16.to_le_bytes());
        v
    }

    #[test]
    fn malformed_events_are_rejected() {
        let client = SscClient::new(MockTransport::default());
        // size larger than the payload
        let mut payload = Vec::new();
        payload.extend_from_slice(&1u32.to_le_bytes());
        payload.extend_from_slice(&200u16.to_le_bytes());
        let mut msg = std::vec![0u8; 64];
        let n = qmi::build_message(MessageType::Indication, 1, SNS_MSG_EVENT_IND, &payload, &mut msg).unwrap();
        assert_eq!(client.decode_indication(&msg[..n]), Err(Error::Protocol));
        // valid header but short sensor body
        let mut payload = Vec::new();
        payload.extend_from_slice(&1u32.to_le_bytes());
        payload.extend_from_slice(&3u16.to_le_bytes());
        payload.extend_from_slice(&[0, 0, 0]);
        let mut msg = std::vec![0u8; 64];
        let n = qmi::build_message(MessageType::Indication, 1, SNS_MSG_EVENT_IND, &payload, &mut msg).unwrap();
        assert_eq!(client.decode_indication(&msg[..n]), Err(Error::Protocol));
    }

    #[test]
    fn enable_and_disable_send_qmi_requests() {
        let mut client = SscClient::new(MockTransport::default());
        client.enable(4, 50).unwrap();
        client.disable(4).unwrap();
        let sent = &client.transport.sent;
        assert_eq!(sent.len(), 2);
        let hdr = qmi::MessageHeader::parse(&sent[0]).unwrap();
        assert_eq!(hdr.msg_type, MessageType::Request);
        assert_eq!(hdr.message_id, SNS_MSG_ENABLE_REQ);
        assert_eq!(hdr.transaction, 1);
        let payload = hdr.payload(&sent[0]).unwrap();
        assert_eq!(qmi::find_tlv(payload, 0x01), Some(&[4, 0, 0, 0, 50, 0, 0, 0][..]));
        let hdr = qmi::MessageHeader::parse(&sent[1]).unwrap();
        assert_eq!(hdr.message_id, SNS_MSG_DISABLE_REQ);
        assert_eq!(hdr.transaction, 2);
    }

    #[test]
    fn next_event_reads_the_transport() {
        let mut body = Vec::new();
        body.extend_from_slice(&1u64.to_le_bytes());
        body.extend_from_slice(&0.0f32.to_le_bytes());
        body.extend_from_slice(&0.0f32.to_le_bytes());
        body.extend_from_slice(&9.81f32.to_le_bytes());
        body.push(0);
        let msg = indication(SensorKind::Accelerometer, &body);
        let mut client = SscClient::new(MockTransport { rx: msg, ..Default::default() });
        let ev = client.next_event().unwrap().unwrap();
        assert!(matches!(ev, SensorEvent::Vector { kind: SensorKind::Accelerometer, .. }));
    }

    #[test]
    fn board_sensor_table_is_sane() {
        for (i, s) in VIOLET_SENSORS.iter().enumerate() {
            assert!(s.handle > 0 && s.max_rate_hz > 0);
            for t in &VIOLET_SENSORS[i + 1..] {
                assert_ne!(s.handle, t.handle);
                assert_ne!(s.kind, t.kind);
            }
        }
    }
}
