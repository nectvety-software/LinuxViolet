//! Live Sensor Service (SSC) session over QRTR.
//!
//! `drv-sensors::ssc_proto` owns the wire format; this module owns the socket
//! and the request/indication rhythm of the Snapdragon Sensor Core service:
//! resolve the service on the QRTR fabric, ask the `suid` sensor for the UID of
//! a data type, then subscribe to that sensor and read its reports.

use std::time::{Duration, Instant};

use drv_core::Error;
use drv_sensors::ssc::SscTransport;
use drv_sensors::ssc_proto::{
    self, ClientResponse, Suid, MSG_REQUEST_ENABLE_CONTINUOUS, MSG_REQUEST_SUID, MSG_RESPONSE_SUID,
    SSC_SERVICE, SUID_LOOKUP_HIGH, SUID_LOOKUP_LOW,
};

use crate::qrtr::{Qrtr, Server};

/// One open conversation with the sensor service.
pub struct Session {
    qrtr: Qrtr,
    server: Server,
    alternates: Vec<Server>,
    txn: u16,
    client_id: Option<u64>,
}

impl Session {
    /// Open the service. The sensor core is announced with version 1.
    pub fn open(wait: Duration) -> Result<Self, Error> {
        let qrtr = Qrtr::open()?;
        let node = std::env::var("NOVA_QRTR_NODE")
            .ok()
            .and_then(|v| v.parse::<u32>().ok())
            .unwrap_or(crate::qrtr::QRTR_NODE_BCAST);
        let servers = qrtr.lookup_at(node, SSC_SERVICE, 1, wait)?;
        let mut server = servers.first().copied().ok_or(Error::NotFound)?;
        /* NOVA_SSC_PORT pins the QRTR port, which the name service does not
         * always report for every service instance. */
        if let Some(port) = std::env::var("NOVA_SSC_PORT").ok().and_then(|v| v.parse::<u32>().ok()) {
            server.port = port;
        }
        let alternates = servers.iter().skip(1).copied().collect();
        qrtr.connect(server)?;
        Ok(Self {
            qrtr,
            server,
            alternates,
            txn: 1,
            client_id: None,
        })
    }

    pub fn server(&self) -> Server {
        self.server
    }

    fn next_txn(&mut self) -> u16 {
        let txn = self.txn;
        self.txn = self.txn.wrapping_add(1).max(1);
        txn
    }

    /// Send one envelope and wait for the QMI response, returning the
    /// protobuf payload the service attached (may be empty).
    fn request(&mut self, uid: Suid, msg_id: u32, payload: Option<&[u8]>) -> Result<Vec<u8>, Error> {
        let envelope = ssc_proto::encode_client_request(uid, msg_id, payload);
        let txn = self.next_txn();
        let mut frame = [0u8; 512];
        let n = ssc_proto::encode_control_request(txn, &envelope, &mut frame)?;
        self.qrtr.send(&frame[..n])?;

        let deadline = Instant::now() + Duration::from_secs(2);
        let mut buf = [0u8; 4096];
        while Instant::now() < deadline {
            let n = match self.qrtr.recv(&mut buf) {
                Ok(n) => n,
                Err(Error::Timeout) => continue,
                Err(e) => return Err(e),
            };
            let msg = &buf[..n];
            if std::env::var_os("NOVA_SENSORS_DEBUG").is_some() {
                let mut hex = String::new();
                for b in &msg[..n.min(48)] {
                    hex.push_str(&format!("{b:02x} "));
                }
                eprintln!("rx {} bytes: {}", n, hex);
            }
            if msg.len() < 7 || msg[0] != 0x02 {
                continue;
            }
            let (ok, data) = ssc_proto::decode_control_response(msg)?;
            return if ok { Ok(data) } else { Err(Error::Protocol) };
        }
        /* The service advertises one port per instance; rotate to the next
         * one when this port stays silent. */
        if let Some(next) = self.alternates.first().copied() {
            self.alternates.remove(0);
            self.alternates.push(self.server);
            self.server = next;
            self.qrtr.connect(next)?;
        }
        Err(Error::Timeout)
    }

    /// Resolve the UID of a sensor data type ("accel", "gyro", "als", ...).
    pub fn lookup_suid(&mut self, data_type: &str) -> Result<Suid, Error> {
        let uids = self.lookup_suid_all(data_type)?;
        uids.first().copied().ok_or(Error::NotFound)
    }

    /// Ask the registry for every sensor of a data type ("" lists all).
    pub fn lookup_suid_all(&mut self, data_type: &str) -> Result<Vec<Suid>, Error> {
        let mut out: Vec<Suid> = Vec::new();
        let lookup = Suid {
            low: SUID_LOOKUP_LOW,
            high: SUID_LOOKUP_HIGH,
        };
        let payload = ssc_proto::encode_suid_request(data_type);
        self.request(lookup, MSG_REQUEST_SUID, Some(&payload))?;

        let deadline = Instant::now() + Duration::from_secs(3);
        while Instant::now() < deadline {
            if let Some(response) = self.next_report()? {
                for element in response.responses {
                    if element.msg_id != MSG_RESPONSE_SUID {
                        continue;
                    }
                    let suid = ssc_proto::decode_suid_response(&element.msg)?;
                    if std::env::var_os("NOVA_SENSORS_DEBUG").is_some() {
                        eprintln!(
                            "suid response data_type={:?} uids={}",
                            suid.data_type,
                            suid.uids.len()
                        );
                    }
                    out.extend(suid.uids);
                    if !out.is_empty() {
                        return Ok(out);
                    }
                }
            }
        }
        if out.is_empty() {
            Err(Error::Timeout)
        } else {
            Ok(out)
        }
    }

    /// Send the registry request without waiting for an answer, so the caller
    /// can stream every `SscSuidResponse` the service pushes.
    pub fn request_registry(&mut self, data_type: &str) -> Result<(), Error> {
        let lookup = Suid {
            low: SUID_LOOKUP_LOW,
            high: SUID_LOOKUP_HIGH,
        };
        let payload = ssc_proto::encode_suid_request(data_type);
        self.request(lookup, MSG_REQUEST_SUID, Some(&payload))?;
        Ok(())
    }

    /// Subscribe to a sensor at a sample rate (Hz).
    pub fn enable_continuous(&mut self, uid: Suid, rate_hz: f32) -> Result<(), Error> {
        let payload = ssc_proto::encode_enable_config(rate_hz);
        self.request(uid, MSG_REQUEST_ENABLE_CONTINUOUS, Some(&payload))?;
        Ok(())
    }

    /// Next report pushed by the sensor core, if one is pending.
    pub fn next_report(&mut self) -> Result<Option<ClientResponse>, Error> {
        let mut buf = [0u8; 4096];
        loop {
            let n = match self.qrtr.recv(&mut buf) {
                Ok(n) => n,
                Err(Error::Timeout) => return Ok(None),
                Err(e) => return Err(e),
            };
            let msg = &buf[..n];
            if std::env::var_os("NOVA_SENSORS_DEBUG").is_some() {
                let mut hex = String::new();
                for b in &msg[..n.min(64)] {
                    hex.push_str(&format!("{b:02x} "));
                }
                eprintln!("ind {} bytes: {}", n, hex);
            }
            if let Some((client_id, data)) = ssc_proto::decode_indication(msg)? {
                if let Some(known) = self.client_id {
                    if client_id != 0 && client_id != known {
                        continue;
                    }
                } else if client_id != 0 {
                    self.client_id = Some(client_id);
                }
                return Ok(Some(ssc_proto::decode_client_response(&data)?));
            }
        }
    }
}
